#include "base64.h"

#include <jni.h>

#include <atomic>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <cstdio>
#include <elf.h>
#include <fstream>
#include <iomanip>
#include <link.h>
#include <mqueue.h>
#include <mutex>
#include <limits>
#include <new>
#include <openssl/sha.h>
#include <pthread.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unordered_set>
#include <unistd.h>
#include <vector>

struct SecurityEventMessage {
	char eventName[256];
	char eventData[1024];
};

struct HeartbeatData {
	std::atomic<uint64_t> parentHeartbeat;
	std::atomic<uint64_t> watchdogHeartbeat;
};

struct ModuleInfo {
	std::string path;
	std::string hash;
	std::string signerName;
	std::string importedModules;
};

using PtrJNI_GetCreatedJavaVMs = jint(JNICALL*)(JavaVM**, jsize, jsize*);

#ifndef LIBLOGGER_VERSION_STR
#define LIBLOGGER_VERSION_STR "1.1.2"
#endif
static constexpr std::string_view kLibLoggerVersion = LIBLOGGER_VERSION_STR;
static constexpr uintmax_t kMaxAnalyzedModuleSize = 512ULL * 1024ULL * 1024ULL;

static std::atomic<bool> g_initializationStarted(false);
static std::atomic<bool> g_scannerThreadShouldRun(false);
static std::atomic<bool> g_shuttingDown(false);

// The LibLogger threads can still run while exit() destroys statics, so these are never destroyed.
static std::unordered_set<std::string>& g_knownModules = *new std::unordered_set<std::string>();
static std::mutex g_knownModulesMutex;
static std::unordered_set<std::string>& g_seenHashes = *new std::unordered_set<std::string>();
static std::mutex g_seenHashesMutex;

// Guards creation of the watchdog and its IPC objects against shutdown.
static std::mutex g_securityMonitoringMutex;
static HeartbeatData* g_heartbeatData = nullptr;
static mqd_t g_messageQueue = static_cast<mqd_t>(-1);
static pid_t g_watchdogPid = -1;

JavaVM* GetJavaVM() {
	auto getCreatedJavaVMs = reinterpret_cast<PtrJNI_GetCreatedJavaVMs>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
	if (!getCreatedJavaVMs) {
		return nullptr;
	}

	JavaVM* jvm = nullptr;
	jsize vmCount = 0;
	if (getCreatedJavaVMs(&jvm, 1, &vmCount) != JNI_OK || vmCount == 0) {
		return nullptr;
	}

	return jvm;
}

JavaVM* WaitForJavaVM() {
	while (g_scannerThreadShouldRun.load()) {
		if (JavaVM* jvm = GetJavaVM()) {
			return jvm;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}

	return nullptr;
}

void SetCurrentThreadName(const char* threadName) {
	if (!threadName) {
		return;
	}

	pthread_setname_np(pthread_self(), threadName);
}

JNIEnv* AttachThreadWithName(JavaVM* jvm, const char* threadName, bool* needsDetach = nullptr) {
	if (needsDetach) {
		*needsDetach = false;
	}

	if (jvm == nullptr || threadName == nullptr) {
		return nullptr;
	}

	JNIEnv* env = nullptr;
	const jint envStatus = jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
	if (envStatus == JNI_EDETACHED) {
		JavaVMAttachArgs args = {};
		args.version = JNI_VERSION_1_6;
		args.name = const_cast<char*>(threadName);
		args.group = nullptr;

		if (jvm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&env), &args) != JNI_OK || env == nullptr) {
			return nullptr;
		}

		if (needsDetach) {
			*needsDetach = true;
		}
		return env;
	}

	if (envStatus != JNI_OK || env == nullptr) {
		return nullptr;
	}

	jclass threadClass = env->FindClass("java/lang/Thread");
	if (!threadClass) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		return env;
	}

	jmethodID currentThreadMethod = env->GetStaticMethodID(threadClass, "currentThread", "()Ljava/lang/Thread;");
	jmethodID setNameMethod = env->GetMethodID(threadClass, "setName", "(Ljava/lang/String;)V");
	if (!currentThreadMethod || !setNameMethod) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		env->DeleteLocalRef(threadClass);
		return env;
	}

	jobject currentThread = env->CallStaticObjectMethod(threadClass, currentThreadMethod);
	if (env->ExceptionCheck()) {
		env->ExceptionClear();
	}

	if (currentThread) {
		jstring javaThreadName = env->NewStringUTF(threadName);
		if (javaThreadName) {
			env->CallVoidMethod(currentThread, setNameMethod, javaThreadName);
			if (env->ExceptionCheck()) {
				env->ExceptionClear();
			}
			env->DeleteLocalRef(javaThreadName);
		}
		env->DeleteLocalRef(currentThread);
	}

	env->DeleteLocalRef(threadClass);
	return env;
}

// Provide an external-visible wrapper around the header-only base64
// encoder so that LTO/link-time optimization cannot drop the symbol
// and we avoid undefined hidden symbol errors.
__attribute__((visibility("default")))
std::string macaron_base64_encode_visible(const std::string& input) {
    return macaron::Base64::Encode(input);
}

static std::string Base64Encode(const std::string& input) {
    return macaron_base64_encode_visible(input);
}

// During shutdown the JVM may already be gone, and any call into it would block forever.
static void DetachFromJavaVM(JavaVM* jvm) {
	if (!g_shuttingDown.load()) {
		jvm->DetachCurrentThread();
	}
}

void LogToMinecraft(const std::string& message) {
	if (g_shuttingDown.load()) {
		return;
	}

	JavaVM* jvm = GetJavaVM();
	if (jvm == nullptr) {
		return;
	}

	JNIEnv* env = nullptr;
	bool needsDetach = false;
	const jint envStatus = jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
	if (envStatus == JNI_EDETACHED) {
		JavaVMAttachArgs args = {};
		args.version = JNI_VERSION_1_6;
		args.name = const_cast<char*>("LibLogger");
		args.group = nullptr;
		if (jvm->AttachCurrentThread(reinterpret_cast<void**>(&env), &args) != JNI_OK || env == nullptr) {
			return;
		}
		needsDetach = true;
	} else if (envStatus != JNI_OK || env == nullptr) {
		return;
	}

	jclass systemClass = env->FindClass("java/lang/System");
	if (!systemClass) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		if (needsDetach) {
			jvm->DetachCurrentThread();
		}
		return;
	}

	jfieldID outFieldId = env->GetStaticFieldID(systemClass, "out", "Ljava/io/PrintStream;");
	if (!outFieldId) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		env->DeleteLocalRef(systemClass);
		if (needsDetach) {
			jvm->DetachCurrentThread();
		}
		return;
	}

	jobject printStream = env->GetStaticObjectField(systemClass, outFieldId);
	if (!printStream) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		env->DeleteLocalRef(systemClass);
		if (needsDetach) {
			jvm->DetachCurrentThread();
		}
		return;
	}

	jclass printStreamClass = env->GetObjectClass(printStream);
	if (!printStreamClass) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		env->DeleteLocalRef(printStream);
		env->DeleteLocalRef(systemClass);
		if (needsDetach) {
			jvm->DetachCurrentThread();
		}
		return;
	}

	jmethodID printlnMethod = env->GetMethodID(printStreamClass, "println", "(Ljava/lang/String;)V");
	if (!printlnMethod) {
		if (env->ExceptionCheck()) {
			env->ExceptionClear();
		}
		env->DeleteLocalRef(printStreamClass);
		env->DeleteLocalRef(printStream);
		env->DeleteLocalRef(systemClass);
		if (needsDetach) {
			jvm->DetachCurrentThread();
		}
		return;
	}

	jstring logMessage = env->NewStringUTF(message.c_str());
	if (logMessage) {
		env->CallVoidMethod(printStream, printlnMethod, logMessage);
		env->DeleteLocalRef(logMessage);
	}

	if (env->ExceptionCheck()) {
		env->ExceptionClear();
	}

	env->DeleteLocalRef(printStreamClass);
	env->DeleteLocalRef(printStream);
	env->DeleteLocalRef(systemClass);
	if (needsDetach) {
		jvm->DetachCurrentThread();
	}
}

void LogStatusToMinecraft(const std::string& message) {
	LogToMinecraft(std::string("[LibLogger] ") + message);
}

static bool IsElfFile(const std::string& filePath) {
	std::ifstream file(filePath, std::ios::binary);
	if (!file.is_open()) {
		return false;
	}

	char header[SELFMAG];
	file.read(header, sizeof(header));
	return file.good() || file.gcount() == static_cast<std::streamsize>(sizeof(header))
		? std::memcmp(header, ELFMAG, SELFMAG) == 0
		: false;
}

static std::string CalculateSHA512(const std::string& filePath) {
	std::ifstream file(filePath, std::ios::binary);
	if (!file.is_open()) {
		return "[Hash Failed: File Open]";
	}

	SHA512_CTX sha512;
	if (SHA512_Init(&sha512) != 1) {
		return "[Hash Failed: Initialize]";
	}

	char buffer[4096];
	while (file.read(buffer, sizeof(buffer))) {
		if (SHA512_Update(&sha512, buffer, sizeof(buffer)) != 1) {
			return "[Hash Failed: Hashing Data]";
		}
	}
	if (file.gcount() > 0) {
		if (SHA512_Update(&sha512, buffer, static_cast<size_t>(file.gcount())) != 1) {
			return "[Hash Failed: Hashing Data]";
		}
	}
	if (!file.eof()) {
		return "[Hash Failed: File Read]";
	}

	unsigned char hash[SHA512_DIGEST_LENGTH];
	if (SHA512_Final(hash, &sha512) != 1) {
		return "[Hash Failed: Finish Hash]";
	}

	static constexpr char kHexDigits[] = "0123456789abcdef";
	std::string result;
	result.reserve(SHA512_DIGEST_LENGTH * 2);
	for (int index = 0; index < SHA512_DIGEST_LENGTH; ++index) {
		const unsigned char byte = hash[index];
		result.push_back(kHexDigits[byte >> 4]);
		result.push_back(kHexDigits[byte & 0x0F]);
	}

	return result;
}

static std::string GetSignerName() {
	return "[Unsigned, Linux]";
}

static std::string GetImportedModules(const std::string& filePath) {
#if defined(__x86_64__) || defined(__aarch64__)
	using Elf_Ehdr_Local = Elf64_Ehdr;
	using Elf_Phdr_Local = Elf64_Phdr;
	using Elf_Dyn_Local = Elf64_Dyn;
	using Elf_Addr_Local = Elf64_Addr;
	static constexpr unsigned char kExpectedElfClass = ELFCLASS64;
#elif defined(__i386__) || defined(__arm__)
	using Elf_Ehdr_Local = Elf32_Ehdr;
	using Elf_Phdr_Local = Elf32_Phdr;
	using Elf_Dyn_Local = Elf32_Dyn;
	using Elf_Addr_Local = Elf32_Addr;
	static constexpr unsigned char kExpectedElfClass = ELFCLASS32;
#else
#error "Unsupported architecture for ELF parsing"
#endif

	std::ifstream file(filePath, std::ios::binary);
	if (!file) {
		return "";
	}

	file.seekg(0, std::ios::end);
	const std::streamoff fileSize = file.tellg();
	if (fileSize < static_cast<std::streamoff>(sizeof(Elf_Ehdr_Local)) ||
		static_cast<uintmax_t>(fileSize) > kMaxAnalyzedModuleSize ||
		static_cast<uintmax_t>(fileSize) > std::numeric_limits<size_t>::max()) {
		return "";
	}

	file.seekg(0, std::ios::beg);
	std::vector<unsigned char> fileData(static_cast<size_t>(fileSize));
	if (!file.read(reinterpret_cast<char*>(fileData.data()), fileSize)) {
		return "";
	}

	Elf_Ehdr_Local elfHeader = {};
	std::memcpy(&elfHeader, fileData.data(), sizeof(elfHeader));
	if (std::memcmp(elfHeader.e_ident, ELFMAG, SELFMAG) != 0 ||
		elfHeader.e_ident[EI_CLASS] != kExpectedElfClass ||
		elfHeader.e_ident[EI_DATA] != ELFDATA2LSB ||
		elfHeader.e_phoff == 0 || elfHeader.e_phnum == 0 ||
		elfHeader.e_phentsize != sizeof(Elf_Phdr_Local)) {
		return "";
	}

	const uint64_t programHeaderOffset = elfHeader.e_phoff;
	const uint64_t programHeaderBytes =
		static_cast<uint64_t>(elfHeader.e_phnum) * sizeof(Elf_Phdr_Local);
	if (programHeaderOffset > fileData.size() ||
		programHeaderBytes > fileData.size() - static_cast<size_t>(programHeaderOffset)) {
		return "";
	}

	std::vector<Elf_Phdr_Local> programHeaders(elfHeader.e_phnum);
	std::memcpy(
		programHeaders.data(),
		fileData.data() + static_cast<size_t>(programHeaderOffset),
		static_cast<size_t>(programHeaderBytes));

	Elf_Phdr_Local dynamicHeader = {};
	bool foundDynamicHeader = false;
	for (const Elf_Phdr_Local& header : programHeaders) {
		if (header.p_type == PT_DYNAMIC) {
			dynamicHeader = header;
			foundDynamicHeader = true;
			break;
		}
	}
	if (!foundDynamicHeader || dynamicHeader.p_filesz < sizeof(Elf_Dyn_Local) ||
		dynamicHeader.p_offset > fileData.size() ||
		dynamicHeader.p_filesz > fileData.size() - static_cast<size_t>(dynamicHeader.p_offset)) {
		return "";
	}

	Elf_Addr_Local stringTableAddress = 0;
	size_t stringTableSize = 0;
	std::vector<size_t> neededNameOffsets;
	const size_t dynamicEntryCount = static_cast<size_t>(dynamicHeader.p_filesz / sizeof(Elf_Dyn_Local));
	for (size_t index = 0; index < dynamicEntryCount; ++index) {
		Elf_Dyn_Local entry = {};
		std::memcpy(
			&entry,
			fileData.data() + static_cast<size_t>(dynamicHeader.p_offset) + index * sizeof(entry),
			sizeof(entry));
		if (entry.d_tag == DT_NULL) {
			break;
		}
		if (entry.d_tag == DT_STRTAB) {
			stringTableAddress = entry.d_un.d_ptr;
		} else if (entry.d_tag == DT_STRSZ) {
			stringTableSize = static_cast<size_t>(entry.d_un.d_val);
		} else if (entry.d_tag == DT_NEEDED) {
			neededNameOffsets.push_back(static_cast<size_t>(entry.d_un.d_val));
		}
	}
	if (stringTableAddress == 0) {
		return "";
	}

	size_t stringTableOffset = 0;
	size_t stringBytesAvailable = 0;
	bool foundStringTable = false;
	for (const Elf_Phdr_Local& header : programHeaders) {
		if (header.p_type != PT_LOAD || stringTableAddress < header.p_vaddr) {
			continue;
		}

		const uint64_t tableDelta = static_cast<uint64_t>(stringTableAddress - header.p_vaddr);
		if (tableDelta >= header.p_filesz) {
			continue;
		}

		const uint64_t rawOffset = static_cast<uint64_t>(header.p_offset) + tableDelta;
		if (rawOffset > fileData.size()) {
			continue;
		}

		stringTableOffset = static_cast<size_t>(rawOffset);
		stringBytesAvailable = std::min(
			fileData.size() - stringTableOffset,
			static_cast<size_t>(static_cast<uint64_t>(header.p_filesz) - tableDelta));
		if (stringTableSize != 0) {
			stringBytesAvailable = std::min(stringBytesAvailable, stringTableSize);
		}
		foundStringTable = true;
		break;
	}
	if (!foundStringTable) {
		return "";
	}

	std::stringstream result;
	bool firstModule = true;
	for (size_t nameOffset : neededNameOffsets) {
		if (nameOffset >= stringBytesAvailable) {
			continue;
		}

		const char* nameStart = reinterpret_cast<const char*>(fileData.data() + stringTableOffset + nameOffset);
		const size_t maximumNameLength = stringBytesAvailable - nameOffset;
		const void* terminator = std::memchr(nameStart, '\0', maximumNameLength);
		if (!terminator || terminator == nameStart) {
			continue;
		}
		const std::string libraryName(
			nameStart,
			static_cast<const char*>(terminator) - nameStart);

		if (!firstModule) {
			result << ',';
		}
		result << libraryName;
		firstModule = false;
	}

	return result.str();
}

static bool IsValidSha512(const std::string& hash) {
	return hash.size() == SHA512_DIGEST_LENGTH * 2 &&
		std::all_of(hash.begin(), hash.end(), [](char character) {
			return (character >= '0' && character <= '9') ||
				(character >= 'a' && character <= 'f') ||
				(character >= 'A' && character <= 'F');
		});
}

static std::string EncodeImportsList(const std::string& imports) {
	if (imports.empty()) {
		return "";
	}

	std::stringstream input(imports);
	std::stringstream output;
	std::string item;
	bool firstItem = true;

	while (std::getline(input, item, ',')) {
		const size_t start = item.find_first_not_of(" \t");
		if (start == std::string::npos) {
			continue;
		}

		const size_t end = item.find_last_not_of(" \t");
		const std::string trimmed = item.substr(start, end - start + 1);
		if (!firstItem) {
			output << ',';
		}
		output << Base64Encode(trimmed);
		firstItem = false;
	}

	return output.str();
}

static void LogModuleToMinecraft(const ModuleInfo& info) {
	std::string hash = info.hash;
	std::replace(hash.begin(), hash.end(), ' ', '_'); // Failure texts must stay one field.
	const std::string formattedMessage =
		"moduleLoaded " + Base64Encode(info.path) + " " + hash + " " + Base64Encode(info.signerName) + " " + EncodeImportsList(info.importedModules);
	LogToMinecraft(formattedMessage);
}

static void ProcessModulePath(const std::string& modulePath) {
	if (modulePath.empty() || !IsElfFile(modulePath)) {
		return;
	}

	const std::string hash = CalculateSHA512(modulePath);
	if (IsValidSha512(hash)) {
		std::lock_guard<std::mutex> lock(g_seenHashesMutex);
		if (!g_seenHashes.insert(hash).second) {
			return;
		}
	}

	ModuleInfo info;
	info.path = modulePath;
	info.hash = hash;
	info.signerName = GetSignerName();
	info.importedModules = GetImportedModules(modulePath);
	LogModuleToMinecraft(info);
}

std::string GetProcessUID(pid_t pid) {
	std::ifstream statusFile("/proc/" + std::to_string(pid) + "/status");
	if (!statusFile) {
		return "[N/A]";
	}

	std::string line;
	while (std::getline(statusFile, line)) {
		if (line.rfind("Uid:", 0) == 0) {
			std::stringstream stream(line);
			std::string label;
			std::string uid;
			stream >> label >> uid;
			return uid;
		}
	}

	return "[N/A]";
}

std::string GetProcessCmdline(pid_t pid) {
	std::ifstream cmdlineFile("/proc/" + std::to_string(pid) + "/cmdline");
	if (!cmdlineFile) {
		return "[Error: Could not open cmdline]";
	}

	std::stringstream stream;
	char current = '\0';
	while (cmdlineFile.get(current)) {
		stream << (current == '\0' ? ' ' : current);
	}

	std::string result = stream.str();
	if (!result.empty() && result.back() == ' ') {
		result.pop_back();
	}

	return result;
}

void RecordModuleCallback(dl_phdr_info* info, size_t, void* data) {
	if (info && info->dlpi_name && info->dlpi_name[0] != '\0') {
		static_cast<std::vector<std::string>*>(data)->push_back(info->dlpi_name);
	}
}

void ProcessSecurityEventQueue() {
	if (g_messageQueue == static_cast<mqd_t>(-1)) {
		return;
	}

	while (true) {
		SecurityEventMessage message = {};
		if (mq_receive(g_messageQueue, reinterpret_cast<char*>(&message), sizeof(message), nullptr) == -1) {
			break;
		}
		message.eventName[sizeof(message.eventName) - 1] = '\0';
		message.eventData[sizeof(message.eventData) - 1] = '\0';
		LogToMinecraft("securityEvent " + Base64Encode(message.eventName) + " " + Base64Encode(message.eventData));
	}
}

static void RecordBaselineModules() {
	std::vector<std::string> baselineModules;
	dl_iterate_phdr([](dl_phdr_info* info, size_t size, void* data) -> int {
		(void)size;
		RecordModuleCallback(info, 0, data);
		return 0;
	}, &baselineModules);

	{
		std::lock_guard<std::mutex> lock(g_knownModulesMutex);
		for (const auto& modulePath : baselineModules) {
			g_knownModules.insert(modulePath);
		}
	}

	for (const auto& modulePath : baselineModules) {
		ProcessModulePath(modulePath);
	}
}

void WatchdogMain(pid_t parentPid) {
	const std::string statusPath = "/proc/" + std::to_string(parentPid) + "/status";
	pid_t lastKnownTracerPid = 0;

	while (true) {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));

		if (g_heartbeatData && g_heartbeatData->watchdogHeartbeat.load() < g_heartbeatData->parentHeartbeat.load()) {
			g_heartbeatData->watchdogHeartbeat.store(g_heartbeatData->parentHeartbeat.load());
		}

		std::ifstream statusFile(statusPath);
		if (!statusFile) {
			break;
		}

		pid_t currentTracerPid = 0;
		std::string line;
		while (std::getline(statusFile, line)) {
			if (line.rfind("TracerPid:", 0) == 0) {
				std::stringstream tracerPidStream(line.substr(std::strlen("TracerPid:")));
				long parsedTracerPid = 0;
				if (tracerPidStream >> parsedTracerPid && parsedTracerPid > 0 &&
					parsedTracerPid <= std::numeric_limits<pid_t>::max()) {
					currentTracerPid = static_cast<pid_t>(parsedTracerPid);
				}
				break;
			}
		}

		if (currentTracerPid != 0 && currentTracerPid != lastKnownTracerPid) {
			lastKnownTracerPid = currentTracerPid;

			SecurityEventMessage message = {};
			std::strncpy(message.eventName, "traceDetected", sizeof(message.eventName) - 1);

			const std::string eventData =
				"pid=" + std::to_string(currentTracerPid) +
				", uid=" + GetProcessUID(currentTracerPid) +
				", cmd=" + GetProcessCmdline(currentTracerPid);
			std::strncpy(message.eventData, eventData.c_str(), sizeof(message.eventData) - 1);

			mq_send(g_messageQueue, reinterpret_cast<const char*>(&message), sizeof(message), 0);
		} else if (currentTracerPid == 0) {
			lastKnownTracerPid = 0;
		}
	}

	_exit(0);
}

void CleanupSecurityMonitoringIpc() {
	if (g_messageQueue != static_cast<mqd_t>(-1)) {
		mq_close(g_messageQueue);
		g_messageQueue = static_cast<mqd_t>(-1);
	}

	if (g_heartbeatData) {
		g_heartbeatData->~HeartbeatData();
		shmdt(g_heartbeatData);
		g_heartbeatData = nullptr;
	}
}

bool InitializeSecurityMonitoring() {
	std::lock_guard<std::mutex> lock(g_securityMonitoringMutex);
	if (g_shuttingDown.load()) {
		return false;
	}

	// The segment and the queue are removed by name at once, so nothing stays behind however the game ends. Both
	// processes keep using them: the watchdog inherits the mapping and the queue descriptor from fork().
	const int shmId = shmget(IPC_PRIVATE, sizeof(HeartbeatData), IPC_CREAT | 0600);
	if (shmId < 0) {
		return false;
	}

	g_heartbeatData = reinterpret_cast<HeartbeatData*>(shmat(shmId, nullptr, 0));
	shmctl(shmId, IPC_RMID, nullptr);
	if (g_heartbeatData == reinterpret_cast<void*>(-1)) {
		g_heartbeatData = nullptr;
		return false;
	}
	new (g_heartbeatData) HeartbeatData{};

	const std::string messageQueueName = "/mc_security_mq_" + std::to_string(getpid());
	mq_unlink(messageQueueName.c_str());

	mq_attr attributes = {};
	attributes.mq_flags = 0;
	attributes.mq_maxmsg = 10;
	attributes.mq_msgsize = sizeof(SecurityEventMessage);
	attributes.mq_curmsgs = 0;
	g_messageQueue = mq_open(messageQueueName.c_str(), O_CREAT | O_RDWR | O_NONBLOCK, 0600, &attributes);
	if (g_messageQueue == static_cast<mqd_t>(-1)) {
		CleanupSecurityMonitoringIpc();
		return false;
	}
	mq_unlink(messageQueueName.c_str());

	g_watchdogPid = fork();
	if (g_watchdogPid == 0) {
		WatchdogMain(getppid());
	}

	if (g_watchdogPid < 0) {
		g_watchdogPid = -1;
		CleanupSecurityMonitoringIpc();
		return false;
	}

	return true;
}

void ScannerThreadMain() {
	while (g_scannerThreadShouldRun.load()) {
		for (int step = 0; step < 50 && g_scannerThreadShouldRun.load(); ++step) {
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		if (!g_scannerThreadShouldRun.load()) {
			break;
		}

		ProcessSecurityEventQueue();

		if (g_heartbeatData) {
			const uint64_t lastWatchdogBeat = g_heartbeatData->watchdogHeartbeat.load();
			g_heartbeatData->parentHeartbeat.fetch_add(1);
			std::this_thread::sleep_for(std::chrono::seconds(1));
			if (g_heartbeatData->watchdogHeartbeat.load() == lastWatchdogBeat) {
				g_scannerThreadShouldRun.store(false);
				break;
			}
		}

		std::vector<std::string> currentModules;
		dl_iterate_phdr([](dl_phdr_info* info, size_t size, void* data) -> int {
			(void)size;
			RecordModuleCallback(info, 0, data);
			return 0;
		}, &currentModules);

		std::vector<std::string> newModules;
		{
			std::lock_guard<std::mutex> lock(g_knownModulesMutex);
			for (const auto& modulePath : currentModules) {
				if (g_knownModules.insert(modulePath).second) {
					newModules.push_back(modulePath);
				}
			}
		}

		for (const auto& modulePath : newModules) {
			ProcessModulePath(modulePath);
		}
	}
}

void InitialScanMain() {
	SetCurrentThreadName("LibLogger");

	JavaVM* jvm = WaitForJavaVM();
	if (!jvm) {
		LogStatusToMinecraft("JVM was not found before initialization stopped");
		return;
	}

	// The JVM can still be starting when it is first reported, and attaching a thread then can crash it.
	for (int step = 0; step < 50 && g_scannerThreadShouldRun.load(); ++step) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	if (!g_scannerThreadShouldRun.load()) {
		return;
	}

	bool needsDetach = false;
	AttachThreadWithName(jvm, "LibLogger", &needsDetach);

	LogToMinecraft(std::string("Running LibLogger v") + std::string(kLibLoggerVersion) + " for verification purposes");

	if (!InitializeSecurityMonitoring()) {
		g_scannerThreadShouldRun.store(false);
		LogStatusToMinecraft("Failed to initialize LibLogger");
		if (needsDetach) {
			DetachFromJavaVM(jvm);
		}
		return;
	}

	RecordBaselineModules();

	std::thread([]() {
		SetCurrentThreadName("LibLogger");
		JavaVM* scannerJvm = GetJavaVM();
		bool scannerNeedsDetach = false;
		AttachThreadWithName(scannerJvm, "LibLogger", &scannerNeedsDetach);
		ScannerThreadMain();
		if (scannerNeedsDetach && scannerJvm != nullptr) {
			DetachFromJavaVM(scannerJvm);
		}
	}).detach();

	if (needsDetach) {
		DetachFromJavaVM(jvm);
	}
}

void EnsureInitialized() {
	bool expected = false;
	if (!g_initializationStarted.compare_exchange_strong(expected, true)) {
		return;
	}

	g_scannerThreadShouldRun.store(true);
	std::thread(InitialScanMain).detach();
}

// Runs from exit(), after the JVM has stopped. A LibLogger thread that is inside the JVM then never returns, so do not
// wait for those threads or free what they use. Only remove what would outlive the process.
void Cleanup() {
	g_shuttingDown.store(true);
	g_scannerThreadShouldRun.store(false);

	std::lock_guard<std::mutex> lock(g_securityMonitoringMutex);
	if (g_watchdogPid > 0) {
		// SIGTERM would not end it: the child inherited the JVM's handler, which only wakes a JVM thread.
		kill(g_watchdogPid, SIGKILL);
		while (waitpid(g_watchdogPid, nullptr, 0) == -1 && errno == EINTR) {
		}
		g_watchdogPid = -1;
	}
}

__attribute__((constructor)) void LibLoggerInitialize() {
	EnsureInitialized();
}

__attribute__((destructor)) void LibLoggerShutdown() {
	Cleanup();
}
