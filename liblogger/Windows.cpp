#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MinHook.h"
#include "base64.h"
#include "../src/platform/windows/lwjgl_thread_guard.h"
#include <jni.h>
#include <Windows.h>
#include <winternl.h>
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <TlHelp32.h>
#include <WinTrust.h>
#include <SoftPub.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <thread>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <mscat.h>

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "Crypt32.lib")
#pragma comment(lib, "user32.lib")

void LogToMinecraft(const std::string& message);
void LogErrorToMinecraft(const std::string& eventName, const std::string& errorMessage);

// Global cache for seen module hashes to skip expensive detection
std::mutex g_seenHashesMutex;
std::unordered_set<std::string> g_seenHashes;
// Modules logged without a signature check. Kept apart so a later load that does check signatures still logs the signer.
std::unordered_set<std::string> g_seenUncheckedHashes;

// Size and times of a file. While they stay the same, results for the file are kept instead of reading it again.
struct FileStamp {
    ULONGLONG size = 0;
    ULONGLONG created = 0;
    ULONGLONG modified = 0;
    bool operator==(const FileStamp& other) const {
        return size == other.size && created == other.created && modified == other.modified;
    }
};

// Takes WIN32_FILE_ATTRIBUTE_DATA or BY_HANDLE_FILE_INFORMATION.
template <typename Data>
FileStamp MakeFileStamp(const Data& data) {
    const auto join = [](DWORD high, DWORD low) { return (static_cast<ULONGLONG>(high) << 32) | low; };
    FileStamp stamp;
    stamp.size = join(data.nFileSizeHigh, data.nFileSizeLow);
    stamp.created = join(data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime);
    stamp.modified = join(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime);
    return stamp;
}

bool ReadFileStamp(const std::wstring& path, FileStamp& stamp) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    stamp = MakeFileStamp(data);
    return true;
}

constexpr size_t kMaxCachedFiles = 8192;

// Files that have been hashed, by path. signerKnown: this content is logged with its signer. pathLogged: under this path.
struct AnalyzedFile {
    FileStamp stamp;
    bool signerKnown;
    bool pathLogged;
};
std::mutex g_analyzedFilesMutex;
std::unordered_map<std::wstring, AnalyzedFile> g_analyzedFiles;

// The loader can give the same file with other capital letters when it is loaded again.
std::wstring AnalyzedFileKey(std::wstring path) {
    CharLowerBuffW(path.data(), static_cast<DWORD>(path.size()));
    return path;
}

bool FindAnalyzedFile(const std::wstring& path, const FileStamp& stamp, AnalyzedFile& file) {
    std::lock_guard<std::mutex> lock(g_analyzedFilesMutex);
    const auto it = g_analyzedFiles.find(AnalyzedFileKey(path));
    if (it == g_analyzedFiles.end() || !(it->second.stamp == stamp)) {
        return false;
    }
    file = it->second;
    return true;
}

AnalyzedFile& AnalyzedFileEntry(const std::wstring& path, const FileStamp& stamp) {
    if (g_analyzedFiles.size() >= kMaxCachedFiles) {
        g_analyzedFiles.clear();
    }
    AnalyzedFile& entry = g_analyzedFiles[AnalyzedFileKey(path)];
    if (!(entry.stamp == stamp)) {
        entry = AnalyzedFile{ stamp };
    }
    return entry;
}

void RememberAnalyzedFile(const std::wstring& path, const FileStamp& stamp, bool signerKnown) {
    std::lock_guard<std::mutex> lock(g_analyzedFilesMutex);
    AnalyzedFile& entry = AnalyzedFileEntry(path, stamp);
    entry.signerKnown = entry.signerKnown || signerKnown;
}

// The initial scan and the analysis worker can reach the same file at once. The first one to claim it logs it.
bool ClaimFileForLogging(const std::wstring& path, const FileStamp& stamp) {
    std::lock_guard<std::mutex> lock(g_analyzedFilesMutex);
    AnalyzedFile& entry = AnalyzedFileEntry(path, stamp);
    if (entry.pathLogged) {
        return false;
    }
    entry.signerKnown = entry.pathLogged = true;
    return true;
}

#ifndef LIBLOGGER_VERSION_STR
#define LIBLOGGER_VERSION_STR "1.1.4"
#endif

// Version number
const std::string LIBLOGGER_VERSION = LIBLOGGER_VERSION_STR;

static constexpr const wchar_t* kBlockedSignerVendors[] = {
    L"Overwolf",
};

// JNI is not safe to enter merely because jvm.dll exports
// JNI_GetCreatedJavaVMs. During early VM bootstrap, attaching a native thread
// can crash inside the VM (notably with ZGC). All producers therefore enqueue
// their messages and a single worker begins using JNI only after the game has
// created a visible window.
std::mutex g_jniLogMutex;
std::condition_variable g_jniLogCondition;
std::deque<std::string> g_jniLogQueue;
std::atomic<bool> g_shuttingDown{false};

// Callback function for EnumWindows
BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    DWORD windowProcessId = 0;
    GetWindowThreadProcessId(hwnd, &windowProcessId);
    
    if (windowProcessId == GetCurrentProcessId() && IsWindowVisible(hwnd)) {
        *reinterpret_cast<bool*>(lParam) = true;
        return FALSE; // Stop enumeration
    }
    return TRUE; // Continue enumeration
}

// Helper function to wait for our process to have a visible window
bool WaitForProcessWindow() {
    const int retryDelayMs = 100;
    
    while (!g_shuttingDown.load(std::memory_order_acquire)) {
        bool hasWindow = false;
        EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&hasWindow));
        
        if (hasWindow) {
            return true;
        }
        
        Sleep(retryDelayMs);
    }
    
    return false;
}

// Helper to dynamically load JNI_GetCreatedJavaVMs to avoid linking jvm.lib
typedef jint (JNICALL *PtrJNI_GetCreatedJavaVMs)(JavaVM **, jsize, jsize *);

jint DynamicGetCreatedJavaVMs(JavaVM **vmBuf, jsize bufLen, jsize *nVMs) {
    HMODULE hJvm = GetModuleHandle(TEXT("jvm.dll"));
    if (hJvm == NULL) {
        // Fallback: try just "jvm" in case of different naming conventions
        hJvm = GetModuleHandle(TEXT("jvm"));
    }
    
    if (hJvm == NULL) {
        return JNI_ERR;
    }

    PtrJNI_GetCreatedJavaVMs ptr = (PtrJNI_GetCreatedJavaVMs)GetProcAddress(hJvm, "JNI_GetCreatedJavaVMs");
    if (ptr == NULL) {
        return JNI_ERR;
    }

    return ptr(vmBuf, bufLen, nVMs);
}

// Function to attach thread with custom name via JNI
// This must be called BEFORE any other JNI operations on the thread
// Returns the JNIEnv for the attached thread, or nullptr on failure
JNIEnv* AttachThreadWithName(const std::string& threadName) {
    try {
        JavaVM* jvm = nullptr;
        JNIEnv* env = nullptr;
        
        // Get JVM
        jsize vm_count = 0;
        if (DynamicGetCreatedJavaVMs(&jvm, 1, &vm_count) != JNI_OK || vm_count == 0) {
            return nullptr;
        }
        
        // Check if already attached
        jint getEnvResult = jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        
        if (getEnvResult == JNI_EDETACHED) {
            // Not attached yet, attach now with custom name
            JavaVMAttachArgs args;
            args.version = JNI_VERSION_1_6;
            args.name = const_cast<char*>(threadName.c_str());
            args.group = nullptr;
            
            if (jvm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&env), &args) != JNI_OK) {
                return nullptr;
            }

            return env;
        } else if (getEnvResult == JNI_OK) {
            // Already attached, try to rename
            jclass threadClass = env->FindClass("java/lang/Thread");
            if (threadClass) {
                jmethodID currentThreadMethod = env->GetStaticMethodID(threadClass, "currentThread", "()Ljava/lang/Thread;");
                if (currentThreadMethod) {
                    jobject currentThread = env->CallStaticObjectMethod(threadClass, currentThreadMethod);
                    if (currentThread) {
                        jmethodID setNameMethod = env->GetMethodID(threadClass, "setName", "(Ljava/lang/String;)V");
                        if (setNameMethod) {
                            jstring jThreadName = env->NewStringUTF(threadName.c_str());
                            if (jThreadName) {
                                env->CallVoidMethod(currentThread, setNameMethod, jThreadName);
                                env->DeleteLocalRef(jThreadName);
                            }
                        }
                        env->DeleteLocalRef(currentThread);
                    }
                }
                env->DeleteLocalRef(threadClass);
            }
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            return env;
        }
        
        return nullptr;
    } catch (...) {
        return nullptr;
    }
}

std::string Base64Encode(const std::string& input) {
    return macaron::Base64::Encode(input);
}

std::wstring ConvertCharToWchar(const char* str) {
    if (!str) return L"";
    
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, str, -1, nullptr, 0);
    if (size_needed <= 1) return L"";
    
    std::wstring wstrTo(static_cast<size_t>(size_needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, str, -1, wstrTo.data(), size_needed) == 0) {
        return L"";
    }
    wstrTo.resize(static_cast<size_t>(size_needed - 1));
    return wstrTo;
}

std::string ConvertWcharToChar(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size_needed <= 1) return "";
    
    std::string strTo(static_cast<size_t>(size_needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, strTo.data(), size_needed, nullptr, nullptr) == 0) {
        return "";
    }
    strTo.resize(static_cast<size_t>(size_needed - 1));
    return strTo;
}

// Global variables
typedef HMODULE(WINAPI* LoadLibraryW_t)(LPCWSTR lpLibFileName);
LoadLibraryW_t pOriginalLoadLibraryW = nullptr;

typedef HMODULE(WINAPI* LoadLibraryA_t)(LPCSTR lpLibFileName);
LoadLibraryA_t pOriginalLoadLibraryA = nullptr;

typedef HMODULE(WINAPI* LoadLibraryExW_t)(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags);
LoadLibraryExW_t pOriginalLoadLibraryExW = nullptr;

typedef HMODULE(WINAPI* LoadLibraryExA_t)(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags);
LoadLibraryExA_t pOriginalLoadLibraryExA = nullptr;
LoadLibraryExW_t pOriginalKernelBaseLoadLibraryExW = nullptr;

// Trust verification may load supporting Windows DLLs. Let those nested loads
// pass through so the LoadLibrary hooks do not recursively verify themselves.
thread_local bool g_isCheckingLoadSignature = false;

// Structure to hold module information
struct ModuleInfo {
    std::wstring path;
    std::wstring hash;
    std::wstring signerName;
    std::wstring creationTime;
    std::wstring modifiedTime;
    std::wstring importedModules;
};

// RAII Handle wrappers
struct HandleDeleter {
    void operator()(HANDLE h) const {
        if (h != NULL && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};
using ScopedHandle = std::unique_ptr<void, HandleDeleter>;

struct BcryptAlgDeleter {
    void operator()(BCRYPT_ALG_HANDLE h) const {
        if (h) {
            BCryptCloseAlgorithmProvider(h, 0);
        }
    }
};
using ScopedBcryptAlgHandle = std::unique_ptr<std::remove_pointer<BCRYPT_ALG_HANDLE>::type, BcryptAlgDeleter>;

struct BcryptHashDeleter {
    void operator()(BCRYPT_HASH_HANDLE h) const {
        if (h) {
            BCryptDestroyHash(h);
        }
    }
};
using ScopedBcryptHashHandle = std::unique_ptr<std::remove_pointer<BCRYPT_HASH_HANDLE>::type, BcryptHashDeleter>;

// Also keeps the file's contents, so the import table can be read without reading the file again. They stay empty when
// that is not possible.
std::wstring CalculateSHA512(LPCWSTR filePath, std::vector<char>& contents) {
    BCRYPT_ALG_HANDLE hAlgRaw = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlgRaw, BCRYPT_SHA512_ALGORITHM, nullptr, 0))) {
        return L"[Hash Failed: Algorithm Provider]";
    }
    ScopedBcryptAlgHandle hAlg(hAlgRaw);

    BCRYPT_HASH_HANDLE hHashRaw = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(hAlg.get(), &hHashRaw, nullptr, 0, nullptr, 0, 0))) {
        return L"[Hash Failed: Create Hash]";
    }
    ScopedBcryptHashHandle hHash(hHashRaw);

    ScopedHandle hFile(CreateFileW(filePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (hFile.get() == INVALID_HANDLE_VALUE) {
        return L"[Hash Failed: File Open]";
    }

    contents.clear();
    LARGE_INTEGER fileSize = {};
    if (GetFileSizeEx(hFile.get(), &fileSize) && fileSize.QuadPart <= std::numeric_limits<DWORD>::max()) {
        try {
            contents.resize(static_cast<size_t>(fileSize.QuadPart));
        } catch (const std::exception&) {
        }
    }

    BYTE buffer[8192]; // Used when the contents are not kept, and to find the end of the file.
    constexpr size_t kMaxReadSize = 1024 * 1024;
    size_t contentsRead = 0;
    DWORD bytesRead = 0;
    while (true) {
        const bool keep = contentsRead < contents.size();
        BYTE* target = keep ? reinterpret_cast<BYTE*>(contents.data()) + contentsRead : buffer;
        const size_t readSize = keep ? std::min(contents.size() - contentsRead, kMaxReadSize) : sizeof(buffer);
        if (!ReadFile(hFile.get(), target, static_cast<DWORD>(readSize), &bytesRead, nullptr)) {
            contents.clear();
            return L"[Hash Failed: File Read]";
        }
        if (bytesRead == 0) {
            break;
        }
        if (!BCRYPT_SUCCESS(BCryptHashData(hHash.get(), target, bytesRead, 0))) {
            contents.clear();
            return L"[Hash Failed: Hashing Data]";
        }
        if (keep) {
            contentsRead += bytesRead;
        } else {
            contents.clear();
            contentsRead = 0;
        }
    }
    contents.resize(contentsRead);

    DWORD hashSize = 0;
    DWORD cbData = 0;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(hAlg.get(), BCRYPT_HASH_LENGTH, reinterpret_cast<PBYTE>(&hashSize), sizeof(DWORD), &cbData, 0))) {
        return L"[Hash Failed: Get Property]";
    }

    std::vector<BYTE> hashBuffer(hashSize);
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hHash.get(), hashBuffer.data(), hashSize, 0))) {
        return L"[Hash Failed: Finish Hash]";
    }

    static constexpr wchar_t kHexDigits[] = L"0123456789abcdef";
    std::wstring result;
    result.reserve(hashBuffer.size() * 2);
    for (BYTE byte : hashBuffer) {
        result.push_back(kHexDigits[byte >> 4]);
        result.push_back(kHexDigits[byte & 0x0F]);
    }
    return result;
}

// Signature checks never go online for revocation lists or certificates.
constexpr DWORD kOfflineTrustFlags = WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL;

std::wstring GetSignerName(LPCWSTR filePath) {
    LONG lStatus;
    GUID policyGUID = WINTRUST_ACTION_GENERIC_VERIFY_V2;

    auto extractSignerName = [](WINTRUST_DATA& trustData, bool isCatalog) -> std::wstring {
        CRYPT_PROVIDER_DATA* pProvData = WTHelperProvDataFromStateData(trustData.hWVTStateData);
        if (!pProvData || pProvData->csSigners == 0) {
            return isCatalog ? L"[Signed via Catalog, No Signer Info]" : L"[Signed, No Signer Info]";
        }

        std::wstring signerNames;
        for (DWORD signerIndex = 0; signerIndex < pProvData->csSigners; ++signerIndex) {
            CRYPT_PROVIDER_SGNR* pSgnr = WTHelperGetProvSignerFromChain(pProvData, signerIndex, FALSE, 0);
            if (!pSgnr || !pSgnr->pChainContext || pSgnr->pChainContext->cChain == 0 ||
                !pSgnr->pChainContext->rgpChain || !pSgnr->pChainContext->rgpChain[0] ||
                pSgnr->pChainContext->rgpChain[0]->cElement == 0 ||
                !pSgnr->pChainContext->rgpChain[0]->rgpElement ||
                !pSgnr->pChainContext->rgpChain[0]->rgpElement[0]) {
                continue;
            }

            PCCERT_CONTEXT pCertContext = pSgnr->pChainContext->rgpChain[0]->rgpElement[0]->pCertContext;
            if (!pCertContext) {
                continue;
            }

            DWORD nameLength = CertGetNameStringW(
                pCertContext,
                CERT_NAME_SIMPLE_DISPLAY_TYPE,
                0,
                nullptr,
                nullptr,
                0);
            if (nameLength > 1) {
                std::vector<wchar_t> nameBuffer(nameLength);
                if (CertGetNameStringW(
                        pCertContext,
                        CERT_NAME_SIMPLE_DISPLAY_TYPE,
                        0,
                        nullptr,
                        nameBuffer.data(),
                        nameLength) <= 1) {
                    continue;
                }
                if (!signerNames.empty()) {
                    signerNames += L"; ";
                }
                signerNames += nameBuffer.data();
                if (isCatalog) {
                    signerNames += L" (Catalog)";
                }
            }
        }

        if (!signerNames.empty()) {
            return signerNames;
        }
        return isCatalog ? L"[Signed via Catalog, Signer Not Found]" : L"[Signed, Signer Not Found]";
    };

    auto cleanupWinTrust = [&policyGUID](WINTRUST_DATA& wtd) {
        wtd.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &policyGUID, &wtd);
    };

    auto isNoSignatureStatus = [](LONG status) {
        return status == TRUST_E_NOSIGNATURE ||
            status == TRUST_E_SUBJECT_FORM_UNKNOWN ||
            status == TRUST_E_PROVIDER_UNKNOWN;
    };

    auto initializeFileTrustData = [](WINTRUST_DATA& trustData, WINTRUST_FILE_INFO& trustFileInfo) {
        trustData = {};
        trustData.cbStruct = sizeof(WINTRUST_DATA);
        trustData.dwUIChoice = WTD_UI_NONE;
        trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
        trustData.dwUnionChoice = WTD_CHOICE_FILE;
        trustData.pFile = &trustFileInfo;
        trustData.dwStateAction = WTD_STATEACTION_VERIFY;
        trustData.dwProvFlags = kOfflineTrustFlags;
    };

    // Verify the primary embedded signature and discover any secondary
    // signatures. Each secondary signature is then verified independently so
    // vendor matching cannot be bypassed with a dual-signed file.
    WINTRUST_FILE_INFO fileInfo = { sizeof(WINTRUST_FILE_INFO), filePath };
    WINTRUST_SIGNATURE_SETTINGS signatureSettings = {};
    signatureSettings.cbStruct = sizeof(signatureSettings);
    signatureSettings.dwFlags = WSS_GET_SECONDARY_SIG_COUNT | WSS_VERIFY_SPECIFIC;
    signatureSettings.dwIndex = 0;

    WINTRUST_DATA winTrustData = {};
    initializeFileTrustData(winTrustData, fileInfo);
    winTrustData.pSignatureSettings = &signatureSettings;

    lStatus = WinVerifyTrust(nullptr, &policyGUID, &winTrustData);
    const DWORD secondarySignatureCount = signatureSettings.cSecondarySigs;
    bool foundEmbeddedSignature = !isNoSignatureStatus(lStatus);
    std::wstring embeddedSignerNames;

    if (lStatus == ERROR_SUCCESS) {
        embeddedSignerNames = extractSignerName(winTrustData, false);
    }
    cleanupWinTrust(winTrustData);

    for (DWORD signatureIndex = 1; signatureIndex <= secondarySignatureCount; ++signatureIndex) {
        WINTRUST_SIGNATURE_SETTINGS secondarySettings = {};
        secondarySettings.cbStruct = sizeof(secondarySettings);
        secondarySettings.dwIndex = signatureIndex;
        secondarySettings.dwFlags = WSS_VERIFY_SPECIFIC;

        WINTRUST_DATA secondaryTrustData = {};
        initializeFileTrustData(secondaryTrustData, fileInfo);
        secondaryTrustData.pSignatureSettings = &secondarySettings;

        LONG secondaryStatus = WinVerifyTrust(nullptr, &policyGUID, &secondaryTrustData);
        foundEmbeddedSignature = foundEmbeddedSignature || !isNoSignatureStatus(secondaryStatus);
        if (secondaryStatus == ERROR_SUCCESS) {
            std::wstring signerNames = extractSignerName(secondaryTrustData, false);
            if (!embeddedSignerNames.empty() && !signerNames.empty()) {
                embeddedSignerNames += L"; ";
            }
            embeddedSignerNames += signerNames;
        }
        cleanupWinTrust(secondaryTrustData);
    }

    if (!embeddedSignerNames.empty()) {
        return embeddedSignerNames;
    }
    if (foundEmbeddedSignature) {
        return L"[Invalid Signature]";
    }

    // Try catalog signature
    HCATADMIN hCatAdmin = nullptr;
    if (!CryptCATAdminAcquireContext2(&hCatAdmin, nullptr, nullptr, nullptr, 0)) {
        return L"[Unsigned]";
    }

    ScopedHandle hFile(CreateFileW(filePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    if (hFile.get() == INVALID_HANDLE_VALUE) {
        CryptCATAdminReleaseContext(hCatAdmin, 0);
        return L"[Unsigned]";
    }

    DWORD hashSize = 0;
    if (!CryptCATAdminCalcHashFromFileHandle2(hCatAdmin, hFile.get(), &hashSize, nullptr, 0) || hashSize == 0) {
        CryptCATAdminReleaseContext(hCatAdmin, 0);
        return L"[Unsigned]";
    }

    std::vector<BYTE> hash(hashSize);
    if (!CryptCATAdminCalcHashFromFileHandle2(hCatAdmin, hFile.get(), &hashSize, hash.data(), 0)) {
        CryptCATAdminReleaseContext(hCatAdmin, 0);
        return L"[Unsigned]";
    }
    hash.resize(hashSize);

    HCATINFO hCatInfo = CryptCATAdminEnumCatalogFromHash(hCatAdmin, hash.data(), hashSize, 0, nullptr);
    if (!hCatInfo) {
        CryptCATAdminReleaseContext(hCatAdmin, 0);
        return L"[Unsigned]";
    }

    CATALOG_INFO catInfo = { sizeof(CATALOG_INFO) };
    if (!CryptCATCatalogInfoFromContext(hCatInfo, &catInfo, 0)) {
        CryptCATAdminReleaseCatalogContext(hCatAdmin, hCatInfo, 0);
        CryptCATAdminReleaseContext(hCatAdmin, 0);
        return L"[Unsigned]";
    }

    static constexpr wchar_t kHexDigits[] = L"0123456789ABCDEF";
    std::wstring memberTag;
    memberTag.reserve(hash.size() * 2);
    for (BYTE byte : hash) {
        memberTag.push_back(kHexDigits[byte >> 4]);
        memberTag.push_back(kHexDigits[byte & 0x0F]);
    }

    // Verify the file's membership in the catalog as well as the catalog's
    // signature. Verifying the catalog file alone does not authenticate this
    // particular module.
    WINTRUST_CATALOG_INFO catalogTrustInfo = {};
    catalogTrustInfo.cbStruct = sizeof(catalogTrustInfo);
    catalogTrustInfo.pcwszCatalogFilePath = catInfo.wszCatalogFile;
    catalogTrustInfo.pcwszMemberTag = memberTag.c_str();
    catalogTrustInfo.pcwszMemberFilePath = filePath;
    catalogTrustInfo.hMemberFile = hFile.get();
    catalogTrustInfo.pbCalculatedFileHash = hash.data();
    catalogTrustInfo.cbCalculatedFileHash = hashSize;

    WINTRUST_DATA wtdCat = {};
    wtdCat.cbStruct = sizeof(wtdCat);
    wtdCat.dwUIChoice = WTD_UI_NONE;
    wtdCat.fdwRevocationChecks = WTD_REVOKE_NONE;
    wtdCat.dwUnionChoice = WTD_CHOICE_CATALOG;
    wtdCat.pCatalog = &catalogTrustInfo;
    wtdCat.dwStateAction = WTD_STATEACTION_VERIFY;
    wtdCat.dwProvFlags = kOfflineTrustFlags;

    lStatus = WinVerifyTrust(nullptr, &policyGUID, &wtdCat);

    std::wstring signerName = (lStatus == ERROR_SUCCESS) 
        ? extractSignerName(wtdCat, true) 
        : L"[Unsigned]";
    
    cleanupWinTrust(wtdCat);
    CryptCATAdminReleaseCatalogContext(hCatAdmin, hCatInfo, 0);
    CryptCATAdminReleaseContext(hCatAdmin, 0);

    return signerName;
}

bool ContainsOrdinalIgnoreCase(const std::wstring& value, const wchar_t* needle) {
    const size_t needleLength = wcslen(needle);
    if (needleLength == 0 || value.size() < needleLength ||
        needleLength > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    const int compareLength = static_cast<int>(needleLength);
    for (size_t offset = 0; offset <= value.size() - needleLength; ++offset) {
        if (CompareStringOrdinal(value.data() + offset, compareLength, needle, compareLength, TRUE) == CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

std::wstring ResolveLoadLibraryPath(LPCWSTR requestedPath) {
    if (!requestedPath || requestedPath[0] == L'\0') {
        return L"";
    }

    std::vector<wchar_t> resolvedPath(MAX_PATH);
    while (true) {
        DWORD length = SearchPathW(
            nullptr,
            requestedPath,
            L".dll",
            static_cast<DWORD>(resolvedPath.size()),
            resolvedPath.data(),
            nullptr);
        if (length == 0) {
            return L"";
        }
        if (length < resolvedPath.size()) {
            return std::wstring(resolvedPath.data(), length);
        }
        resolvedPath.resize(static_cast<size_t>(length) + 1);
    }
}

std::wstring GetLoadedModulePath(HMODULE hModule);

HMODULE PinModuleLoadedFromPath(const std::wstring& resolvedPath) noexcept {
    // Windows opens the file to find a module by its full path, and only compares names to find it by its name. Search by
    // path only when another module with the same name is loaded.
    const wchar_t* separator = wcsrchr(resolvedPath.c_str(), L'\\');
    for (const wchar_t* name : { separator ? separator + 1 : resolvedPath.c_str(), resolvedPath.c_str() }) {
        HMODULE loaded = nullptr;
        if (!GetModuleHandleExW(0, name, &loaded) || !loaded) {
            return nullptr;
        }
        try {
            const std::wstring loadedPath = GetLoadedModulePath(loaded);
            if (!loadedPath.empty() &&
                CompareStringOrdinal(loadedPath.c_str(), -1, resolvedPath.c_str(), -1, TRUE) == CSTR_EQUAL) {
                return loaded;
            }
        } catch (...) {
        }
        FreeLibrary(loaded);
    }
    return nullptr;
}

bool IsFullPath(LPCWSTR path) {
    return path && path[0] != L'\0' && (path[1] == L':' || (path[0] == L'\\' && path[1] == L'\\'));
}

// A full path that names one file as it is: nothing to search for, no extension to add.
bool IsPlainFullPath(LPCWSTR path) {
    if (!IsFullPath(path) || wcschr(path, L'/') || wcsstr(path, L"\\.")) {
        return false;
    }
    const wchar_t* name = wcsrchr(path, L'\\');
    return name && wcschr(name, L'.');
}

// Reads the signature embedded in a file, and nothing else but its headers. Empty for a file without one.
std::string ReadEmbeddedSignature(LPCWSTR filePath, FileStamp& stamp, bool& hasStamp) {
    hasStamp = false;
    ScopedHandle file(CreateFileW(filePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) {
        return {};
    }
    BY_HANDLE_FILE_INFORMATION information = {};
    if (GetFileInformationByHandle(file.get(), &information)) {
        stamp = MakeFileStamp(information);
        hasStamp = true;
    }
    const auto readAt = [&file](LONGLONG offset, void* data, DWORD size) {
        LARGE_INTEGER position;
        position.QuadPart = offset;
        DWORD bytesRead = 0;
        return SetFilePointerEx(file.get(), position, nullptr, FILE_BEGIN) &&
            ReadFile(file.get(), data, size, &bytesRead, nullptr) && bytesRead == size;
    };

    IMAGE_DOS_HEADER dosHeader = {};
    if (!readAt(0, &dosHeader, sizeof(dosHeader)) || dosHeader.e_magic != IMAGE_DOS_SIGNATURE || dosHeader.e_lfanew < 0) {
        return {};
    }
#ifdef _WIN64
    constexpr WORD kOptionalHeaderMagic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
#else
    constexpr WORD kOptionalHeaderMagic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
#endif
    // A DLL of another bitness fails to load anyway.
    IMAGE_NT_HEADERS ntHeaders = {};
    if (!readAt(dosHeader.e_lfanew, &ntHeaders, sizeof(ntHeaders)) || ntHeaders.Signature != IMAGE_NT_SIGNATURE ||
        ntHeaders.OptionalHeader.Magic != kOptionalHeaderMagic ||
        ntHeaders.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY) {
        return {};
    }

    // This directory holds a file offset instead of an RVA.
    const IMAGE_DATA_DIRECTORY& signature = ntHeaders.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    constexpr DWORD kMaxSignatureSize = 16 * 1024 * 1024;
    if (signature.VirtualAddress == 0 || signature.Size == 0 || signature.Size > kMaxSignatureSize) {
        return {};
    }
    std::string data(signature.Size, '\0');
    if (!readAt(signature.VirtualAddress, &data[0], signature.Size)) {
        return {};
    }
    return data;
}

// True when a blocked vendor's name occurs anywhere in the signature. Nearly every DLL is done after this.
bool SignatureMentionsBlockedVendor(std::string text) {
    // Certificates store names with one or two bytes per character. Without the zero bytes both look the same.
    const auto toLower = [](wchar_t c) { return static_cast<char>(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c); };
    text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
    std::transform(text.begin(), text.end(), text.begin(), [&](char c) { return toLower(static_cast<unsigned char>(c)); });
    for (const wchar_t* blockedVendor : kBlockedSignerVendors) {
        std::string name;
        for (const wchar_t* c = blockedVendor; *c != L'\0'; ++c) {
            name.push_back(toLower(*c));
        }
        if (text.find(name) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// Appends the signer names of a PKCS #7 signature and of the signatures nested in it. The names are not verified: that
// would need the whole file, and offline some valid signatures cannot be verified.
void AppendSignerNames(const BYTE* data, DWORD size, std::wstring& names, int depth = 0) {
    CRYPT_DATA_BLOB blob = { size, const_cast<BYTE*>(data) };
    HCERTSTORE store = nullptr;
    HCRYPTMSG message = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED, CERT_QUERY_FORMAT_FLAG_BINARY,
                          0, nullptr, nullptr, nullptr, &store, &message, nullptr)) {
        return;
    }
    const std::unique_ptr<void, void (*)(void*)> storeCloser(store, [](void* s) { CertCloseStore(s, 0); });
    const std::unique_ptr<void, void (*)(void*)> messageCloser(message, [](void* m) { CryptMsgClose(m); });
    const auto getParameter = [message](DWORD type, DWORD index) {
        DWORD length = 0;
        std::vector<BYTE> value;
        if (CryptMsgGetParam(message, type, index, nullptr, &length) && length > 0) {
            value.resize(length);
            if (!CryptMsgGetParam(message, type, index, value.data(), &length)) {
                value.clear();
            }
        }
        return value;
    };

    const std::vector<BYTE> count = getParameter(CMSG_SIGNER_COUNT_PARAM, 0);
    const DWORD signerCount = count.size() >= sizeof(DWORD) ? *reinterpret_cast<const DWORD*>(count.data()) : 0;
    for (DWORD index = 0; index < signerCount; ++index) {
        std::vector<BYTE> signer = getParameter(CMSG_SIGNER_CERT_INFO_PARAM, index);
        PCCERT_CONTEXT certificate = signer.empty() ? nullptr :
            CertGetSubjectCertificateFromStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                               reinterpret_cast<PCERT_INFO>(signer.data()));
        if (certificate) {
            wchar_t name[256] = {};
            CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, static_cast<DWORD>(std::size(name)));
            CertFreeCertificateContext(certificate);
            names += name;
            names += L"; ";
        }

        const std::vector<BYTE> attributeData = getParameter(CMSG_SIGNER_UNAUTH_ATTR_PARAM, index);
        if (attributeData.empty() || depth >= 4) {
            continue;
        }
        const auto* attributes = reinterpret_cast<const CRYPT_ATTRIBUTES*>(attributeData.data());
        for (DWORD i = 0; i < attributes->cAttr; ++i) {
            const CRYPT_ATTRIBUTE& attribute = attributes->rgAttr[i];
            if (std::strcmp(attribute.pszObjId, szOID_NESTED_SIGNATURE) != 0) {
                continue;
            }
            for (DWORD v = 0; v < attribute.cValue; ++v) {
                AppendSignerNames(attribute.rgValue[v].pbData, attribute.rgValue[v].cbData, names, depth + 1);
            }
        }
    }
}

// The signer names in an embedded signature, separated by "; ".
std::wstring GetClaimedSigners(const std::string& signature) {
    std::wstring names;
    constexpr size_t kHeaderSize = offsetof(WIN_CERTIFICATE, bCertificate);
    for (size_t offset = 0; offset <= signature.size() && signature.size() - offset > kHeaderSize;) {
        WIN_CERTIFICATE header = {};
        std::memcpy(&header, signature.data() + offset, kHeaderSize);
        if (header.dwLength <= kHeaderSize || header.dwLength > signature.size() - offset) {
            break;
        }
        if (header.wCertificateType == WIN_CERT_TYPE_PKCS_SIGNED_DATA) {
            AppendSignerNames(reinterpret_cast<const BYTE*>(signature.data()) + offset + kHeaderSize,
                              header.dwLength - static_cast<DWORD>(kHeaderSize), names);
        }
        offset += (static_cast<size_t>(header.dwLength) + 7) & ~static_cast<size_t>(7);
    }
    return names;
}

bool HasBlockedSigner(const std::string& signature) {
    if (signature.empty() || !SignatureMentionsBlockedVendor(signature)) {
        return false;
    }
    const std::wstring signerNames = GetClaimedSigners(signature);
    for (const wchar_t* blockedVendor : kBlockedSignerVendors) {
        if (ContainsOrdinalIgnoreCase(signerNames, blockedVendor)) {
            return true;
        }
    }
    return false;
}

// Full paths blocked so far. Windows tries to load a refused message hook DLL again and again, so repeats must be cheap
// and are logged only once.
std::mutex g_blockedPathsMutex;
std::unordered_set<std::wstring> g_blockedPaths;

bool WasPathBlocked(LPCWSTR requestedPath) {
    if (!IsFullPath(requestedPath)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_blockedPathsMutex);
    return !g_blockedPaths.empty() && g_blockedPaths.count(requestedPath) > 0;
}

// Files whose signer is not blocked, by full path.
struct AllowedFile {
    FileStamp stamp;
    ULONGLONG checkedAt = 0;
};
std::mutex g_allowedFilesMutex;
std::unordered_map<std::wstring, AllowedFile> g_allowedFiles;

bool IsFileAllowed(const std::wstring& resolvedPath) {
    // Even asking for the time of a file is slow compared with the rest, so do not repeat it in a burst of loads.
    constexpr ULONGLONG kTrustedForMs = 2000;
    const ULONGLONG now = GetTickCount64();
    AllowedFile known;
    bool isKnown = false;
    {
        std::lock_guard<std::mutex> lock(g_allowedFilesMutex);
        const auto it = g_allowedFiles.find(resolvedPath);
        if (it != g_allowedFiles.end()) {
            known = it->second;
            isKnown = true;
        }
    }
    if (isKnown && now - known.checkedAt < kTrustedForMs) {
        return true;
    }

    AllowedFile current;
    current.checkedAt = now;
    if (!isKnown || !ReadFileStamp(resolvedPath, current.stamp) || !(current.stamp == known.stamp)) {
        bool hasStamp = false;
        if (HasBlockedSigner(ReadEmbeddedSignature(resolvedPath.c_str(), current.stamp, hasStamp))) {
            return false;
        }
        if (!hasStamp) {
            return true;
        }
    }
    std::lock_guard<std::mutex> lock(g_allowedFilesMutex);
    if (g_allowedFiles.size() >= kMaxCachedFiles) {
        g_allowedFiles.clear();
    }
    g_allowedFiles[resolvedPath] = current;
    return true;
}

// Leaves blockedPath empty when the block has been logged before.
bool ShouldBlockLoadLibrary(LPCWSTR requestedPath, std::wstring& blockedPath, HMODULE& pinnedModule) {
    if (WasPathBlocked(requestedPath)) {
        return true;
    }
    // A name without a folder gets whatever is loaded under that name, as in LoadLibrary itself.
    if (requestedPath && requestedPath[0] != L'\0' && !wcspbrk(requestedPath, L"\\/:") &&
        GetModuleHandleExW(0, requestedPath, &pinnedModule)) {
        return false;
    }

    std::wstring resolvedPath = IsPlainFullPath(requestedPath) ? requestedPath : ResolveLoadLibraryPath(requestedPath);
    if (resolvedPath.empty()) {
        return false;
    }

    pinnedModule = PinModuleLoadedFromPath(resolvedPath);
    if (pinnedModule) {
        return false;
    }

    if (IsFileAllowed(resolvedPath)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_blockedPathsMutex);
    if (IsFullPath(requestedPath)) {
        g_blockedPaths.insert(requestedPath);
    }
    if (g_blockedPaths.insert(resolvedPath).second || resolvedPath == requestedPath) {
        blockedPath = std::move(resolvedPath);
    }
    return true;
}

std::wstring ConvertAnsiToWchar(LPCSTR value) {
    if (!value) {
        return L"";
    }

    int requiredLength = MultiByteToWideChar(CP_ACP, 0, value, -1, nullptr, 0);
    if (requiredLength <= 1) {
        return L"";
    }

    std::wstring converted(static_cast<size_t>(requiredLength), L'\0');
    if (MultiByteToWideChar(CP_ACP, 0, value, -1, converted.data(), requiredLength) == 0) {
        return L"";
    }
    converted.resize(static_cast<size_t>(requiredLength - 1));
    return converted;
}

// True once ExitProcess has started tearing the process down. Other threads are already terminated by then,
// and WinVerifyTrust can wait on a lock one of them held, which makes Windows end the process abruptly (the JVM
// reports it as a fatal error, and later DLLs never get DLL_PROCESS_DETACH). DLLs still load during shutdown,
// e.g. sapi.dll from its own detach, so skip signature work then; this matches the existing fail-open policy.
bool IsProcessShuttingDown() {
    using RtlDllShutdownInProgressFn = BOOLEAN(NTAPI*)();
    static const auto shutdownInProgress = reinterpret_cast<RtlDllShutdownInProgressFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
    return shutdownInProgress && shutdownInProgress() != FALSE;
}

// True while this thread holds the loader lock, e.g. a LoadLibrary call from inside another DLL's DllMain (glfw.dll
// and JNA's dispatch DLL both do this during game startup). Signature work can wait for another thread there, and that
// thread may need the loader lock, so the whole process deadlocks (WinVerifyTrust did this). Skip signature work then;
// this matches the existing fail-open policy.
bool CurrentThreadOwnsLoaderLock() {
    const auto* peb = reinterpret_cast<const BYTE*>(NtCurrentTeb()->ProcessEnvironmentBlock);
#ifdef _WIN64
    constexpr size_t kLoaderLockOffset = 0x110;
#else
    constexpr size_t kLoaderLockOffset = 0xA0;
#endif
    const auto* loaderLock = *reinterpret_cast<RTL_CRITICAL_SECTION* const*>(peb + kLoaderLockOffset);
    return loaderLock && HandleToULong(loaderLock->OwningThread) == GetCurrentThreadId();
}

bool IsBlockedLoadLibraryRequest(LPCWSTR requestedPath, std::wstring& blockedPath, HMODULE& pinnedModule) {
    pinnedModule = nullptr;
    if (g_isCheckingLoadSignature || IsProcessShuttingDown() || CurrentThreadOwnsLoaderLock()) {
        return false;
    }

    g_isCheckingLoadSignature = true;
    bool shouldBlock = false;
    try {
        shouldBlock = ShouldBlockLoadLibrary(requestedPath, blockedPath, pinnedModule);
    } catch (...) {
        // Signature inspection is fail-open so unrelated DLL loads are not
        // broken by path, trust-provider, or allocation failures.
    }
    g_isCheckingLoadSignature = false;
    return shouldBlock;
}

bool IsBlockedLoadLibraryRequest(LPCSTR requestedPath, std::wstring& blockedPath, HMODULE& pinnedModule) {
    pinnedModule = nullptr;
    if (g_isCheckingLoadSignature || IsProcessShuttingDown() || CurrentThreadOwnsLoaderLock()) {
        return false;
    }

    g_isCheckingLoadSignature = true;
    bool shouldBlock = false;
    try {
        std::wstring widePath = ConvertAnsiToWchar(requestedPath);
        shouldBlock = !widePath.empty() && ShouldBlockLoadLibrary(widePath.c_str(), blockedPath, pinnedModule);
    } catch (...) {
        // Keep the same fail-open behavior as the wide-character hook.
    }
    g_isCheckingLoadSignature = false;
    return shouldBlock;
}

std::vector<char> ReadPeFile(LPCWSTR filePath) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        throw std::runtime_error("PE Read Error: Could not open file");
    }

    std::streamsize fileSize = file.tellg();
    if (fileSize < 0) {
        throw std::runtime_error("PE Read Error: Failed to get file size");
    }
    file.seekg(0, std::ios::beg);
    if (fileSize == 0) {
        throw std::runtime_error("PE Read Error: File is empty");
    }
    if (static_cast<unsigned long long>(fileSize) > std::numeric_limits<DWORD>::max()) {
        throw std::runtime_error("PE Read Error: File is too large");
    }

    std::vector<char> buffer;
    try {
        buffer.resize(static_cast<size_t>(fileSize));
    } catch (const std::bad_alloc&) {
        throw std::runtime_error("PE Read Error: Not enough memory to allocate buffer for file");
    } catch (const std::length_error&) {
        throw std::runtime_error("PE Read Error: File size exceeds maximum allocation size");
    }

    if (!file.read(buffer.data(), fileSize)) {
        throw std::runtime_error("PE Read Error: Could not read file content");
    }
    return buffer;
}

void CheckPeHeaders(const std::vector<char>& buffer) {
    if (buffer.size() < sizeof(IMAGE_DOS_HEADER)) {
        throw std::runtime_error("PE Format Error: File too small for DOS header");
    }

    IMAGE_DOS_HEADER dosHeader = {};
    std::memcpy(&dosHeader, buffer.data(), sizeof(dosHeader));
    if (dosHeader.e_magic != IMAGE_DOS_SIGNATURE) {
        throw std::runtime_error("PE Format Error: DOS signature mismatch (not an 'MZ' file)");
    }

    if (dosHeader.e_lfanew < 0) {
        throw std::runtime_error("PE Format Error: Invalid NT header offset or file too small");
    }

    const size_t ntOffset = static_cast<size_t>(dosHeader.e_lfanew);
    if (ntOffset > buffer.size() ||
        sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > buffer.size() - ntOffset) {
        throw std::runtime_error("PE Format Error: Invalid NT header offset or file too small");
    }

    DWORD signature = 0;
    std::memcpy(&signature, buffer.data() + ntOffset, sizeof(signature));
    if (signature != IMAGE_NT_SIGNATURE) {
        throw std::runtime_error("PE Format Error: Invalid PE signature");
    }
}

bool HasBytes(const std::vector<char>& buffer, size_t offset, size_t byteCount) {
    return offset <= buffer.size() && byteCount <= buffer.size() - offset;
}

template <typename T>
bool ReadPeStructure(const std::vector<char>& buffer, size_t offset, T& value) {
    if (!HasBytes(buffer, offset, sizeof(T))) {
        return false;
    }
    std::memcpy(&value, buffer.data() + offset, sizeof(T));
    return true;
}

bool RvaToOffset(
    const std::vector<char>& buffer,
    size_t sectionTableOffset,
    WORD numberOfSections,
    DWORD sizeOfHeaders,
    DWORD rva,
    size_t requiredBytes,
    size_t& fileOffset,
    size_t& availableBytes) {
    if (rva < sizeOfHeaders) {
        const size_t headerOffset = static_cast<size_t>(rva);
        if (!HasBytes(buffer, headerOffset, requiredBytes)) {
            return false;
        }
        fileOffset = headerOffset;
        availableBytes = std::min(buffer.size() - headerOffset, static_cast<size_t>(sizeOfHeaders - rva));
        return requiredBytes <= availableBytes;
    }

    for (WORD sectionIndex = 0; sectionIndex < numberOfSections; ++sectionIndex) {
        IMAGE_SECTION_HEADER section = {};
        const size_t sectionOffset = sectionTableOffset + static_cast<size_t>(sectionIndex) * sizeof(section);
        if (!ReadPeStructure(buffer, sectionOffset, section)) {
            return false;
        }

        const uint64_t sectionStart = section.VirtualAddress;
        const uint64_t sectionSpan = std::max(section.Misc.VirtualSize, section.SizeOfRawData);
        const uint64_t sectionEnd = sectionStart + sectionSpan;
        if (rva < sectionStart || static_cast<uint64_t>(rva) >= sectionEnd) {
            continue;
        }

        const uint64_t sectionDelta = static_cast<uint64_t>(rva) - sectionStart;
        if (sectionDelta >= section.SizeOfRawData) {
            return false;
        }

        const uint64_t rawOffset = static_cast<uint64_t>(section.PointerToRawData) + sectionDelta;
        const uint64_t rawAvailable = static_cast<uint64_t>(section.SizeOfRawData) - sectionDelta;
        if (rawOffset > buffer.size()) {
            return false;
        }

        fileOffset = static_cast<size_t>(rawOffset);
        availableBytes = std::min(buffer.size() - fileOffset, static_cast<size_t>(rawAvailable));
        return requiredBytes <= availableBytes;
    }
    return false;
}

std::wstring GetImportedModules(const std::vector<char>& buffer) {
    try {
        IMAGE_DOS_HEADER dosHeader = {};
        if (!ReadPeStructure(buffer, 0, dosHeader) || dosHeader.e_lfanew < 0) {
            return L"[PE Error: Invalid DOS Header]";
        }

        const size_t ntOffset = static_cast<size_t>(dosHeader.e_lfanew);
        IMAGE_FILE_HEADER fileHeader = {};
        if (!ReadPeStructure(buffer, ntOffset + sizeof(DWORD), fileHeader)) {
            return L"[PE Error: Invalid File Header]";
        }

        const size_t optionalHeaderOffset = ntOffset + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
        if (!HasBytes(buffer, optionalHeaderOffset, fileHeader.SizeOfOptionalHeader)) {
            return L"[PE Error: Invalid Optional Header]";
        }

        WORD optionalMagic = 0;
        if (!ReadPeStructure(buffer, optionalHeaderOffset, optionalMagic)) {
            return L"[PE Error: Invalid Optional Header]";
        }

        IMAGE_DATA_DIRECTORY importDirectory = {};
        DWORD sizeOfHeaders = 0;
        DWORD numberOfRvaAndSizes = 0;
        size_t dataDirectoryOffset = 0;
        if (optionalMagic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            if (fileHeader.SizeOfOptionalHeader < offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) ||
                !ReadPeStructure(
                    buffer,
                    optionalHeaderOffset + offsetof(IMAGE_OPTIONAL_HEADER64, SizeOfHeaders),
                    sizeOfHeaders) ||
                !ReadPeStructure(
                    buffer,
                    optionalHeaderOffset + offsetof(IMAGE_OPTIONAL_HEADER64, NumberOfRvaAndSizes),
                    numberOfRvaAndSizes)) {
                return L"[PE Error: Invalid PE32+ Optional Header]";
            }
            dataDirectoryOffset = offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
        } else if (optionalMagic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
            if (fileHeader.SizeOfOptionalHeader < offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory) ||
                !ReadPeStructure(
                    buffer,
                    optionalHeaderOffset + offsetof(IMAGE_OPTIONAL_HEADER32, SizeOfHeaders),
                    sizeOfHeaders) ||
                !ReadPeStructure(
                    buffer,
                    optionalHeaderOffset + offsetof(IMAGE_OPTIONAL_HEADER32, NumberOfRvaAndSizes),
                    numberOfRvaAndSizes)) {
                return L"[PE Error: Invalid PE32 Optional Header]";
            }
            dataDirectoryOffset = offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
        } else {
            return L"[PE Error: Unsupported Optional Header]";
        }

        if (numberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) {
            return L"";
        }

        const size_t importDirectoryOffset =
            dataDirectoryOffset + IMAGE_DIRECTORY_ENTRY_IMPORT * sizeof(IMAGE_DATA_DIRECTORY);
        if (importDirectoryOffset + sizeof(importDirectory) > fileHeader.SizeOfOptionalHeader ||
            !ReadPeStructure(buffer, optionalHeaderOffset + importDirectoryOffset, importDirectory)) {
            return L"[PE Error: Invalid Import Data Directory]";
        }

        if (importDirectory.VirtualAddress == 0) {
            return L"";
        }

        const size_t sectionTableOffset = optionalHeaderOffset + fileHeader.SizeOfOptionalHeader;
        const size_t sectionTableSize = static_cast<size_t>(fileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER);
        if (!HasBytes(buffer, sectionTableOffset, sectionTableSize)) {
            return L"[PE Error: Invalid Section Table]";
        }

        size_t importOffset = 0;
        size_t importBytesAvailable = 0;
        if (!RvaToOffset(
                buffer,
                sectionTableOffset,
                fileHeader.NumberOfSections,
                sizeOfHeaders,
                importDirectory.VirtualAddress,
                sizeof(IMAGE_IMPORT_DESCRIPTOR),
                importOffset,
                importBytesAvailable)) {
            return L"[PE Error: Invalid Import Directory RVA]";
        }

        if (importDirectory.Size != 0) {
            importBytesAvailable = std::min(importBytesAvailable, static_cast<size_t>(importDirectory.Size));
        }

        std::wstringstream result;
        bool firstModule = true;
        for (size_t descriptorOffset = 0;
             descriptorOffset <= importBytesAvailable - sizeof(IMAGE_IMPORT_DESCRIPTOR);
             descriptorOffset += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
            IMAGE_IMPORT_DESCRIPTOR importDescriptor = {};
            if (!ReadPeStructure(buffer, importOffset + descriptorOffset, importDescriptor)) {
                return L"[PE Error: Truncated Import Directory]";
            }
            if (importDescriptor.Name == 0) {
                return result.str();
            }

            size_t nameOffset = 0;
            size_t nameBytesAvailable = 0;
            if (!RvaToOffset(
                    buffer,
                    sectionTableOffset,
                    fileHeader.NumberOfSections,
                    sizeOfHeaders,
                    importDescriptor.Name,
                    1,
                    nameOffset,
                    nameBytesAvailable)) {
                continue;
            }

            const void* terminator = std::memchr(buffer.data() + nameOffset, '\0', nameBytesAvailable);
            if (!terminator) {
                return L"[PE Error: Unterminated Import Name]";
            }

            const char* nameStart = buffer.data() + nameOffset;
            const size_t nameLength = static_cast<const char*>(terminator) - nameStart;
            if (!firstModule) {
                result << L", ";
            }
            result << ConvertCharToWchar(std::string(nameStart, nameLength).c_str());
            firstModule = false;
        }

        return L"[PE Error: Unterminated Import Directory]";
    } catch (const std::exception& e) {
        return ConvertCharToWchar(e.what());
    } catch (...) {
        return L"[Unknown Exception in GetImportedModules]";
    }
}

std::wstring GetFileTimestamp(LPCWSTR filePath, bool isCreationTime) {
    ScopedHandle hFile(CreateFileW(
        filePath,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr));
    if (hFile.get() == INVALID_HANDLE_VALUE) {
        return L"[Error Reading Time]";
    }

    FILETIME ft = {}, ftLocal = {};
    SYSTEMTIME st = {};
    if (!GetFileTime(hFile.get(), isCreationTime ? &ft : nullptr, nullptr, isCreationTime ? nullptr : &ft) ||
        !FileTimeToLocalFileTime(&ft, &ftLocal) ||
        !FileTimeToSystemTime(&ftLocal, &st)) {
        return L"[Error Reading Time]";
    }

    std::wstringstream ss;
    ss << st.wYear << L"-" << std::setfill(L'0') << std::setw(2) << st.wMonth << L"-" << std::setw(2) << st.wDay
        << L" " << std::setw(2) << st.wHour << L":" << std::setw(2) << st.wMinute << L":" << std::setw(2) << st.wSecond;
    return ss.str();
}

struct ModuleFile {
    std::wstring hash;
    std::wstring importedModules;
};

ModuleFile ReadModuleFile(const std::wstring& modulePath) {
    ModuleFile file;
    std::vector<char> buffer;
    file.hash = CalculateSHA512(modulePath.c_str(), buffer);
    try {
        if (buffer.empty()) {
            buffer = ReadPeFile(modulePath.c_str());
        }
        CheckPeHeaders(buffer);
        file.importedModules = GetImportedModules(buffer);
    } catch (const std::exception& e) {
        std::string err(e.what());
        file.importedModules = ConvertCharToWchar(err.c_str());
    } catch (...) {
        file.importedModules = L"[Unknown Exception in AnalyzeModule]";
    }
    return file;
}

ModuleInfo AnalyzeModule(const std::wstring& modulePath, ModuleFile file, bool checkSignature = true) {
    ModuleInfo info;
    info.path = modulePath;
    info.hash = std::move(file.hash);
    info.signerName = checkSignature ? GetSignerName(modulePath.c_str()) : L"[Not Checked]";
    info.creationTime = GetFileTimestamp(modulePath.c_str(), true);
    info.modifiedTime = GetFileTimestamp(modulePath.c_str(), false);
    info.importedModules = std::move(file.importedModules);
    return info;
}

void WriteToMinecraft(JNIEnv* env, const std::string& message) {
    try {
        jclass systemClass = env->FindClass("java/lang/System");
        if (!systemClass) {
            env->ExceptionClear();
            return;
        }

        jfieldID outFieldID = env->GetStaticFieldID(systemClass, "out", "Ljava/io/PrintStream;");
        if (!outFieldID) {
            env->ExceptionClear();
            env->DeleteLocalRef(systemClass);
            return;
        }

        jobject printStream = env->GetStaticObjectField(systemClass, outFieldID);
        if (!printStream) {
            env->ExceptionClear();
            env->DeleteLocalRef(systemClass);
            return;
        }

        jclass printStreamClass = env->GetObjectClass(printStream);
        if (!printStreamClass) {
            env->ExceptionClear();
            env->DeleteLocalRef(printStream);
            env->DeleteLocalRef(systemClass);
            return;
        }

        jmethodID printlnMethod = env->GetMethodID(printStreamClass, "println", "(Ljava/lang/String;)V");
        if (!printlnMethod) {
            env->ExceptionClear();
            env->DeleteLocalRef(printStreamClass);
            env->DeleteLocalRef(printStream);
            env->DeleteLocalRef(systemClass);
            return;
        }

        jstring logMessage = env->NewStringUTF(message.c_str());
        if (logMessage) {
            env->CallVoidMethod(printStream, printlnMethod, logMessage);
            env->ExceptionClear();
            env->DeleteLocalRef(logMessage);
        } else {
            env->ExceptionClear();
        }
        env->DeleteLocalRef(printStreamClass);
        env->DeleteLocalRef(printStream);
        env->DeleteLocalRef(systemClass);
    } catch (...) {
        // Silently fail to avoid infinite recursion
    }
}

void LogToMinecraft(const std::string& message) {
    {
        std::lock_guard<std::mutex> lock(g_jniLogMutex);
        if (g_shuttingDown.load(std::memory_order_relaxed)) {
            return;
        }
        g_jniLogQueue.push_back(message);
    }
    g_jniLogCondition.notify_one();
}

void RunJniLogWorker() {
    if (!WaitForProcessWindow()) {
        return;
    }
    LwjglThreadGuard::Restore();

    JNIEnv* env = nullptr;
    while (!g_shuttingDown.load(std::memory_order_acquire) && env == nullptr) {
        env = AttachThreadWithName("LibLogger");
        if (env == nullptr) {
            Sleep(100);
        }
    }

    while (env != nullptr) {
        // An lwjgl.dll can also load, or get ready, after the first window.
        LwjglThreadGuard::Restore();
        std::string message;
        {
            std::unique_lock<std::mutex> lock(g_jniLogMutex);
            if (!g_jniLogCondition.wait_for(lock, std::chrono::seconds(1), [] {
                    return g_shuttingDown.load(std::memory_order_acquire) || !g_jniLogQueue.empty();
                })) {
                continue;
            }
            if (g_shuttingDown.load(std::memory_order_relaxed) && g_jniLogQueue.empty()) {
                break;
            }
            message = std::move(g_jniLogQueue.front());
            g_jniLogQueue.pop_front();
        }
        WriteToMinecraft(env, message);
    }
}

// Log error to Minecraft console
// Format: securityEvent <eventName> <base64_eventData>
void LogErrorToMinecraft(const std::string& eventName, const std::string& errorMessage) {
    std::string encodedEventName = Base64Encode(eventName);
    std::string encodedEventData = Base64Encode(errorMessage);
    std::string formattedMessage = "securityEvent " + encodedEventName + " " + encodedEventData;
    LogToMinecraft(formattedMessage);
}

std::string EncodeImportsList(const std::string& imports) {
    if (imports.empty()) return "";
    
    std::string result;
    std::stringstream ss(imports);
    std::string item;
    
    while (std::getline(ss, item, ',')) {
        // Trim whitespace
        size_t start = item.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        
        size_t end = item.find_last_not_of(" \t");
        item = item.substr(start, end - start + 1);
        
        if (!result.empty()) result += ",";
        result += Base64Encode(item);
    }
    
    return result;
}

// Log module info to Minecraft console.
// Format: <eventName> <base64_dllPath> <fileHash> <base64_signerName> <base64_imports>
void LogModuleToMinecraft(const ModuleInfo& info, const std::string& eventName = "moduleLoaded") {
    try {
        // Convert to strings and encode
        std::string encodedPath = Base64Encode(ConvertWcharToChar(info.path));
        std::string hash = ConvertWcharToChar(info.hash);
        std::replace(hash.begin(), hash.end(), ' ', '_'); // Failure texts must stay one field.
        std::string encodedSigner = Base64Encode(ConvertWcharToChar(info.signerName));
        std::string encodedImports = EncodeImportsList(ConvertWcharToChar(info.importedModules));

        std::string formattedMessage = eventName + " " + encodedPath + " " + hash + " " + encodedSigner + " " + encodedImports;
        
        LogToMinecraft(formattedMessage);
    } catch (const std::exception& e) {
        LogErrorToMinecraft("ModuleLogError", std::string("LogModuleToMinecraft Error: ") + e.what());
    } catch (...) {
        LogErrorToMinecraft("ModuleLogError", "LogModuleToMinecraft Error: Unknown exception");
    }
}

bool IsValidSha512(const std::wstring& hash) {
    return hash.size() == 128 && std::all_of(hash.begin(), hash.end(), [](wchar_t character) {
        return (character >= L'0' && character <= L'9') ||
            (character >= L'a' && character <= L'f') ||
            (character >= L'A' && character <= L'F');
    });
}

std::wstring GetLoadedModulePath(HMODULE hModule);

// Returns what went wrong, or nothing. unreadable: the files that an earlier scan logged without a hash.
std::string ScanLoadedModules(std::unordered_set<std::wstring>& unreadable) {
    // Enumerate all modules
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 50; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
        // A DLL load or unload during the snapshot makes it fail with this error.
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
        Sleep(1);
    }
    ScopedHandle hModuleSnap(snapshot);
    if (hModuleSnap.get() == INVALID_HANDLE_VALUE) {
        return "Could not create module snapshot";
    }

    const ULONGLONG scanStart = GetTickCount64();

    MODULEENTRY32W me32 = { sizeof(MODULEENTRY32W) };
    
    if (Module32FirstW(hModuleSnap.get(), &me32)) {
        do {
            try {
                // Toolhelp replaces the characters that are not in the code page of Windows. The loader has the real path.
                std::wstring path = GetLoadedModulePath(me32.hModule);
                if (path.empty()) {
                    path = me32.szExePath;
                }
                FileStamp stamp;
                const bool hasStamp = ReadFileStamp(path, stamp);
                AnalyzedFile earlier = {};
                if (hasStamp && FindAnalyzedFile(path, stamp, earlier) && earlier.pathLogged) {
                    continue;
                }

                // The game does its heaviest loading now, so reading and hashing let it go first, but not for long:
                // the log should be complete soon. A signature check at low priority can take 30 s on a busy CPU.
                if (GetTickCount64() - scanStart < 10000) {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                }
                ModuleFile file = ReadModuleFile(path);
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
                const bool isNew = hasStamp && IsValidSha512(file.hash) ? ClaimFileForLogging(path, stamp) : unreadable.insert(path).second;
                if (!isNew) {
                    continue;
                }

                // Analyze module and log immediately using JNI references
                ModuleInfo info = AnalyzeModule(path, std::move(file));
                
                std::string hash = ConvertWcharToChar(info.hash);

                // Add to seen hashes cache
                if (IsValidSha512(info.hash)) {
                    std::lock_guard<std::mutex> lock(g_seenHashesMutex);
                    g_seenHashes.insert(hash);
                }

                LogModuleToMinecraft(info);
            } catch (const std::exception& e) {
                LogErrorToMinecraft("ModuleAnalysisError", std::string("Initial Scan Module Analysis Error: ") + e.what());
            } catch (...) {
                LogErrorToMinecraft("ModuleAnalysisError", "Initial Scan Module Analysis Error: Unknown exception");
            }
            
        } while (Module32NextW(hModuleSnap.get(), &me32));
    } else {
        return "Could not enumerate first module";
    }
    return "";
}

std::atomic<bool> g_initialScanEnded{false};

// The first scan is for DLLs that the game unloads before it has a window. The second one finds what the hooks and the
// first scan missed, or logged under another path. This thread stays until then, because the end of a thread can crash LWJGL.
void RunInitialScan() {
    try {
        std::unordered_set<std::wstring> unreadable;
        ScanLoadedModules(unreadable);
        if (WaitForProcessWindow()) {
            const std::string problem = ScanLoadedModules(unreadable);
            if (!problem.empty()) {
                LogErrorToMinecraft("InitialScanError", problem);
            }
        }
    } catch (const std::exception& e) {
        LogErrorToMinecraft("InitialScanFatalError", std::string("Initial Scan Fatal Error: ") + e.what());
    } catch (...) {
        LogErrorToMinecraft("InitialScanFatalError", "Initial Scan Fatal Error: Unknown exception");
    }
    g_initialScanEnded.store(true);
}

std::wstring GetLoadedModulePath(HMODULE hModule) {
    std::vector<wchar_t> pathBuffer(MAX_PATH);
    while (pathBuffer.size() <= 32768) {
        DWORD length = GetModuleFileNameW(hModule, pathBuffer.data(), static_cast<DWORD>(pathBuffer.size()));
        if (length == 0) {
            return L"";
        }
        if (length < pathBuffer.size()) {
            return std::wstring(pathBuffer.data(), length);
        }
        pathBuffer.resize(pathBuffer.size() * 2);
    }
    return L"";
}

// Module analysis runs on one long-lived worker instead of a thread per module. Those threads exited moments after
// the load that queued them, and LWJGL 3.2's lwjgl.dll crashes the game on DLL_THREAD_DETACH when a thread exits
// between its load and its JNI_OnLoad: the handler calls GetEnv through a JavaVM pointer that JNI_OnLoad sets.
std::mutex g_moduleAnalysisMutex;
std::condition_variable g_moduleAnalysisCondition;
std::deque<std::function<void()>> g_moduleAnalysisQueue;

void QueueModuleAnalysis(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> lock(g_moduleAnalysisMutex);
        if (g_shuttingDown.load(std::memory_order_relaxed)) {
            return;
        }
        g_moduleAnalysisQueue.push_back(std::move(job));
    }
    g_moduleAnalysisCondition.notify_one();
}

void RunModuleAnalysisWorker() {
    while (true) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(g_moduleAnalysisMutex);
            g_moduleAnalysisCondition.wait(lock, [] {
                return g_shuttingDown.load(std::memory_order_acquire) || !g_moduleAnalysisQueue.empty();
            });
            if (g_shuttingDown.load(std::memory_order_relaxed)) {
                return;
            }
            job = std::move(g_moduleAnalysisQueue.front());
            g_moduleAnalysisQueue.pop_front();
        }
        job();
    }
}

PVOID g_dllNotificationCookie = nullptr;

// Paths queued by HandleLoadedModule since a DLL was last mapped. Loading one of them again brings in nothing new.
std::mutex g_queuedModulePathsMutex;
std::unordered_set<std::wstring> g_queuedModulePaths;

void ForgetQueuedModulePaths() {
    std::lock_guard<std::mutex> lock(g_queuedModulePathsMutex);
    g_queuedModulePaths.clear();
}

void AnalyzeLoadedModule(const std::wstring& path) {
    try {
        FileStamp stamp;
        const bool hasStamp = ReadFileStamp(path, stamp);
        AnalyzedFile earlier = {};
        if (hasStamp && FindAnalyzedFile(path, stamp, earlier) && earlier.signerKnown) {
            return;
        }

        ModuleFile file = ReadModuleFile(path);
        std::string hash = ConvertWcharToChar(file.hash);

        // Hash failures must not deduplicate unrelated modules under a
        // shared error string.
        if (IsValidSha512(file.hash)) {
            bool isNew = false;
            {
                std::lock_guard<std::mutex> lock(g_seenHashesMutex);
                isNew = g_seenHashes.insert(hash).second;
            }
            if (!isNew) {
                if (hasStamp) {
                    RememberAnalyzedFile(path, stamp, true);
                }
                return;
            }
            if (hasStamp && !ClaimFileForLogging(path, stamp)) {
                return;
            }
        } else {
            // Let the next load try again.
            ForgetQueuedModulePaths();
        }

        ModuleInfo info = AnalyzeModule(path, std::move(file));
        LogModuleToMinecraft(info);
    } catch (const std::exception& e) {
        LogErrorToMinecraft("ModuleAnalysisError", std::string(e.what()));
    } catch (...) {
        LogErrorToMinecraft("ModuleAnalysisError", "Unknown exception");
    }
}

void HandleLoadedModule(HMODULE hModule) noexcept {
    if (!hModule || IsProcessShuttingDown()) return;

    // LOAD_LIBRARY_AS_DATAFILE and LOAD_LIBRARY_AS_IMAGE_RESOURCE loads return a
    // handle tagged in its low bits. The mapping holds resources only, never runs
    // code, and is not in the loader's module list, so it has no module file name.
    if (reinterpret_cast<uintptr_t>(hModule) & 0x3) return;

    try {
        std::wstring loadedPath = GetLoadedModulePath(hModule);
        if (loadedPath.empty()) {
            LogErrorToMinecraft("ModuleAnalysisError", "Could not get module file name");
            return;
        }

        // Without load notifications a replaced DLL could not be told apart from a repeated load.
        if (g_dllNotificationCookie) {
            std::lock_guard<std::mutex> lock(g_queuedModulePathsMutex);
            if (!g_queuedModulePaths.insert(loadedPath).second) {
                return;
            }
        }

        // Defer expensive module analysis to the analysis worker.
        QueueModuleAnalysis([path = std::move(loadedPath)]() { AnalyzeLoadedModule(path); });
    } catch (const std::exception& e) {
        try {
            LogErrorToMinecraft("ModuleAnalysisError", std::string(e.what()));
        } catch (...) {
        }
    } catch (...) {
        try {
            LogErrorToMinecraft("ModuleAnalysisError", "Unknown exception");
        } catch (...) {
        }
    }
}

// The LoadLibrary hooks miss DLLs that Windows components load through KernelBase and DLLs that come in as another
// DLL's imports. The loader reports those too, so they are logged as well. Once the game runs, without a signature check.
struct LdrDllLoadedData {
    ULONG flags;
    const UNICODE_STRING* fullDllName;
    const UNICODE_STRING* baseDllName;
    PVOID dllBase;
    ULONG sizeOfImage;
};
using LdrDllNotificationFn = VOID(CALLBACK*)(ULONG reason, const LdrDllLoadedData* data, PVOID context);
constexpr ULONG kLdrDllNotificationReasonLoaded = 1;

// Set while this thread is inside a hooked LoadLibrary call.
thread_local std::vector<std::wstring>* g_hookedLoadModules = nullptr;

void QueueUnhookedModule(std::wstring modulePath) {
    QueueModuleAnalysis([path = std::move(modulePath)]() {
        try {
            FileStamp stamp;
            const bool hasStamp = ReadFileStamp(path, stamp);
            AnalyzedFile earlier = {};
            if (hasStamp && FindAnalyzedFile(path, stamp, earlier)) {
                return;
            }

            ModuleFile file = ReadModuleFile(path);
            if (IsValidSha512(file.hash)) {
                if (hasStamp) {
                    RememberAnalyzedFile(path, stamp, false);
                }
                const std::string hash = ConvertWcharToChar(file.hash);
                std::lock_guard<std::mutex> lock(g_seenHashesMutex);
                if (g_seenHashes.count(hash) > 0 || !g_seenUncheckedHashes.insert(hash).second) {
                    return;
                }
            }
            LogModuleToMinecraft(AnalyzeModule(path, std::move(file), false));
        } catch (const std::exception& e) {
            LogErrorToMinecraft("ModuleAnalysisError", std::string(e.what()));
        } catch (...) {
            LogErrorToMinecraft("ModuleAnalysisError", "Unknown exception");
        }
    });
}

void HandleUnhookedModule(std::wstring modulePath) {
    if (g_initialScanEnded.load()) {
        QueueUnhookedModule(std::move(modulePath));
    } else {
        QueueModuleAnalysis([path = std::move(modulePath)]() { AnalyzeLoadedModule(path); });
    }
}

// Runs under the loader lock, so it only copies the path and forgets the queued ones.
VOID CALLBACK OnDllNotification(ULONG reason, const LdrDllLoadedData* data, PVOID) {
    if (reason != kLdrDllNotificationReasonLoaded || !data || !data->fullDllName || !data->fullDllName->Buffer ||
        IsProcessShuttingDown()) {
        return;
    }
    try {
        ForgetQueuedModulePaths();
        std::wstring modulePath(data->fullDllName->Buffer, data->fullDllName->Length / sizeof(wchar_t));
        if (g_hookedLoadModules) {
            g_hookedLoadModules->push_back(std::move(modulePath));
        } else {
            HandleUnhookedModule(std::move(modulePath));
        }
    } catch (...) {
    }
}

void StartDllNotifications() {
    // Resolve the shutdown check now. Its first call takes a lock that must not be waited for under the loader lock.
    IsProcessShuttingDown();
    using LdrRegisterDllNotificationFn = LONG(NTAPI*)(ULONG, LdrDllNotificationFn, PVOID, PVOID*);
    const auto registerNotification = reinterpret_cast<LdrRegisterDllNotificationFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
    if (!registerNotification || registerNotification(0, OnDllNotification, nullptr, &g_dllNotificationCookie) < 0) {
        g_dllNotificationCookie = nullptr;
        LogErrorToMinecraft("ModuleNotificationError", "Could not register for DLL load notifications");
    }
}

void StopDllNotifications() {
    using LdrUnregisterDllNotificationFn = LONG(NTAPI*)(PVOID);
    const auto unregisterNotification = reinterpret_cast<LdrUnregisterDllNotificationFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnregisterDllNotification"));
    if (g_dllNotificationCookie && unregisterNotification) {
        unregisterNotification(g_dllNotificationCookie);
        g_dllNotificationCookie = nullptr;
    }
}

// Collects the DLLs a hooked LoadLibrary call brings in, so the requested one is queued first with its signature check.
class HookedLoadScope {
public:
    HookedLoadScope() : previous_(g_hookedLoadModules) { g_hookedLoadModules = &modules_; }
    ~HookedLoadScope() {
        g_hookedLoadModules = previous_;
        if (modules_.empty() || IsProcessShuttingDown()) {
            return;
        }
        const DWORD lastError = GetLastError();
        try {
            for (std::wstring& modulePath : modules_) {
                HandleUnhookedModule(std::move(modulePath));
            }
        } catch (...) {
        }
        SetLastError(lastError);
    }
    HookedLoadScope(const HookedLoadScope&) = delete;
    HookedLoadScope& operator=(const HookedLoadScope&) = delete;

private:
    std::vector<std::wstring> modules_;
    std::vector<std::wstring>* previous_;
};

void HandleBlockedModule(const std::wstring& blockedPath) noexcept {
    if (blockedPath.empty()) {
        return;
    }
    try {
        QueueModuleAnalysis([path = blockedPath]() {
            try {
                ModuleInfo info = AnalyzeModule(path, ReadModuleFile(path));
                LogModuleToMinecraft(info, "moduleBlocked");
            } catch (const std::exception& e) {
                LogErrorToMinecraft("BlockedModuleAnalysisError", std::string(e.what()));
            } catch (...) {
                LogErrorToMinecraft("BlockedModuleAnalysisError", "Unknown exception");
            }
        });
    } catch (const std::exception& e) {
        try {
            LogErrorToMinecraft("BlockedModuleAnalysisError", std::string(e.what()));
        } catch (...) {
        }
    } catch (...) {
        try {
            LogErrorToMinecraft("BlockedModuleAnalysisError", "Unknown exception");
        } catch (...) {
        }
    }
}

HMODULE WINAPI DetourLoadLibraryW(LPCWSTR lpLibFileName) {
    std::wstring blockedPath;
    HMODULE pinnedModule = nullptr;
    if (IsBlockedLoadLibraryRequest(lpLibFileName, blockedPath, pinnedModule)) {
        HandleBlockedModule(blockedPath);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }

    HookedLoadScope hookedLoad;
    HMODULE hModule = pOriginalLoadLibraryW(lpLibFileName);
    DWORD loadError = GetLastError();
    if (pinnedModule) {
        FreeLibrary(pinnedModule);
    }
    HandleLoadedModule(hModule);
    SetLastError(loadError);
    return hModule;
}

HMODULE WINAPI DetourLoadLibraryA(LPCSTR lpLibFileName) {
    std::wstring blockedPath;
    HMODULE pinnedModule = nullptr;
    if (IsBlockedLoadLibraryRequest(lpLibFileName, blockedPath, pinnedModule)) {
        HandleBlockedModule(blockedPath);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }

    HookedLoadScope hookedLoad;
    HMODULE hModule = pOriginalLoadLibraryA(lpLibFileName);
    DWORD loadError = GetLastError();
    if (pinnedModule) {
        FreeLibrary(pinnedModule);
    }
    HandleLoadedModule(hModule);
    SetLastError(loadError);
    return hModule;
}

HMODULE WINAPI DetourLoadLibraryExW(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    std::wstring blockedPath;
    HMODULE pinnedModule = nullptr;
    if (IsBlockedLoadLibraryRequest(lpLibFileName, blockedPath, pinnedModule)) {
        HandleBlockedModule(blockedPath);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }

    HookedLoadScope hookedLoad;
    HMODULE hModule = pOriginalLoadLibraryExW(lpLibFileName, hFile, dwFlags);
    DWORD loadError = GetLastError();
    if (pinnedModule) {
        FreeLibrary(pinnedModule);
    }
    HandleLoadedModule(hModule);
    SetLastError(loadError);
    return hModule;
}

HMODULE WINAPI DetourLoadLibraryExA(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    std::wstring blockedPath;
    HMODULE pinnedModule = nullptr;
    if (IsBlockedLoadLibraryRequest(lpLibFileName, blockedPath, pinnedModule)) {
        HandleBlockedModule(blockedPath);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }

    HookedLoadScope hookedLoad;
    HMODULE hModule = pOriginalLoadLibraryExA(lpLibFileName, hFile, dwFlags);
    DWORD loadError = GetLastError();
    if (pinnedModule) {
        FreeLibrary(pinnedModule);
    }
    HandleLoadedModule(hModule);
    SetLastError(loadError);
    return hModule;
}

// Windows components and message hooks load DLLs through KernelBase, past the hooks above. Those DLLs are only blocked
// here; OnDllNotification logs them. Programs that get into the game this way pass a full path.
HMODULE WINAPI DetourKernelBaseLoadLibraryExW(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    constexpr DWORD kResourceOnlyFlags =
        LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE;
    // The hooks above end up here too, after their own check.
    if (g_hookedLoadModules || (dwFlags & kResourceOnlyFlags) != 0 || !IsFullPath(lpLibFileName)) {
        return pOriginalKernelBaseLoadLibraryExW(lpLibFileName, hFile, dwFlags);
    }

    const DWORD lastError = GetLastError();
    std::wstring blockedPath;
    HMODULE pinnedModule = nullptr;
    if (IsBlockedLoadLibraryRequest(lpLibFileName, blockedPath, pinnedModule)) {
        HandleBlockedModule(blockedPath);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }

    SetLastError(lastError);
    HMODULE hModule = pOriginalKernelBaseLoadLibraryExW(lpLibFileName, hFile, dwFlags);
    if (pinnedModule) {
        const DWORD loadError = GetLastError();
        FreeLibrary(pinnedModule);
        SetLastError(loadError);
    }
    return hModule;
}

using LoadLibraryCode = std::array<BYTE, 16>;

LoadLibraryCode ReadLoadLibraryCode(const void* function) {
    LoadLibraryCode code = {};
    if (function) {
        std::memcpy(code.data(), function, code.size());
    }
    return code;
}

void HookKernelBaseLoadLibrary(void* target) {
    if (!target || MH_CreateHook(target, &DetourKernelBaseLoadLibraryExW,
                                 reinterpret_cast<LPVOID*>(&pOriginalKernelBaseLoadLibraryExW)) != MH_OK) {
        LogErrorToMinecraft("HookError", "Could not hook LoadLibraryExW in KernelBase");
        return;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        LogErrorToMinecraft("HookError", "Could not enable the LoadLibraryExW hook in KernelBase");
    }
}

void RunBackgroundWorkers() {
    LogToMinecraft("Running LibLogger v" + LIBLOGGER_VERSION + " for verification purposes");
    try {
        std::thread(RunModuleAnalysisWorker).detach();
    } catch (const std::exception& e) {
        LogErrorToMinecraft("ModuleAnalysisFatalError", std::string("Failed to start module analysis: ") + e.what());
    } catch (...) {
        LogErrorToMinecraft("ModuleAnalysisFatalError", "Failed to start module analysis: Unknown exception");
    }
    try {
        std::thread(RunInitialScan).detach();
    } catch (const std::exception& e) {
        g_initialScanEnded.store(true);
        LogErrorToMinecraft("InitialScanFatalError", std::string("Failed to start initial scan: ") + e.what());
    } catch (...) {
        g_initialScanEnded.store(true);
        LogErrorToMinecraft("InitialScanFatalError", "Failed to start initial scan: Unknown exception");
    }
    RunJniLogWorker();
}

DWORD WINAPI BackgroundWorkerThreadProc(LPVOID) {
    RunBackgroundWorkers();
    return 0;
}

bool g_inactive = false;

// Toolscreen's wrapper only wants to know whether Java can load this file.
bool IsCheckOnly() {
    return GetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", nullptr, 0) != 0;
}

// For -agentpath. DllMain has done the work. Any other return value ends the game.
extern "C" JNIEXPORT jint JNICALL Agent_OnLoad(JavaVM*, char*, void*) {
    if (g_inactive && !IsCheckOnly()) fprintf(stderr, "[LibLogger] Could not start.\n");
    return JNI_OK;
}

// What DllMain returns when a step fails. FALSE lets an injector try again, but Java ends when it cannot load an agent.
BOOL FailedStart() {
    // A game that a mod started again gets the agent from this variable.
    static wchar_t options[32767];
    GetEnvironmentVariableW(L"JDK_JAVA_OPTIONS", options, 32767);
    for (const wchar_t* text : {static_cast<const wchar_t*>(GetCommandLineW()), static_cast<const wchar_t*>(options)}) {
        const wchar_t* const agent = wcsstr(text, L"-agentpath:");
        if (agent && wcsstr(agent, L"liblogger")) return TRUE;
    }
    return FALSE;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (g_inactive) return TRUE;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_inactive = true;
        if (IsCheckOnly()) return TRUE;

        // Initialize MinHook
        if (MH_Initialize() != MH_OK) return FailedStart();

        void* kernelBaseLoadLibrary =
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "LoadLibraryExW"));
        const LoadLibraryCode kernelBaseCode = ReadLoadLibraryCode(kernelBaseLoadLibrary);

        // Create hooks for every public LoadLibrary entry point.
        if (MH_CreateHook(&LoadLibraryW, &DetourLoadLibraryW, reinterpret_cast<LPVOID*>(&pOriginalLoadLibraryW)) != MH_OK ||
            MH_CreateHook(&LoadLibraryA, &DetourLoadLibraryA, reinterpret_cast<LPVOID*>(&pOriginalLoadLibraryA)) != MH_OK ||
            MH_CreateHook(&LoadLibraryExW, &DetourLoadLibraryExW, reinterpret_cast<LPVOID*>(&pOriginalLoadLibraryExW)) != MH_OK ||
            MH_CreateHook(&LoadLibraryExA, &DetourLoadLibraryExA, reinterpret_cast<LPVOID*>(&pOriginalLoadLibraryExA)) != MH_OK) {
            MH_Uninitialize();
            return FailedStart();
        }

        // Enable all hooks
        if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
            MH_Uninitialize();
            return FailedStart();
        }

        // On ARM64 the hooks above can follow kernel32's stubs into KernelBase. They cover every load then.
        if (kernelBaseCode == ReadLoadLibraryCode(kernelBaseLoadLibrary)) {
            HookKernelBaseLoadLibrary(kernelBaseLoadLibrary);
        }

        StartDllNotifications();
        LwjglThreadGuard::Start();

        // CreateThread returns without waiting for the new thread to run. Its
        // entry point starts after DllMain releases the loader lock.
        HANDLE backgroundThread = CreateThread(nullptr, 0, BackgroundWorkerThreadProc, nullptr, 0, nullptr);
        if (!backgroundThread) {
            LwjglThreadGuard::Stop();
            StopDllNotifications();
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
            return FailedStart();
        }
        CloseHandle(backgroundThread);
        g_inactive = false;

    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        g_shuttingDown.store(true, std::memory_order_release);
        g_jniLogCondition.notify_all();
        g_moduleAnalysisCondition.notify_all();
        // The OS is already tearing down the process when lpReserved is set;
        // avoid loader-lock work that cannot provide any useful cleanup.
        if (lpReserved == nullptr) {
            LwjglThreadGuard::Stop();
            StopDllNotifications();
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
        }
    }
    return TRUE;
}
