#include "platform/windows/crash_handler.h"

#include "common/utils.h"
#include "platform/file_system.h"

#include <DbgHelp.h>
#include <eh.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <iostream>
#include <mutex>
#include <sstream>

#pragma comment(lib, "DbgHelp.lib")

static std::atomic<bool> g_symbolsInitialized{ false };
static std::atomic<bool> g_symbolInitAttempted{ false };
static std::mutex g_symbolMutex;

void EnsureSymbolsInitialized();

std::string ResolveStackFrame(void* address) {
    EnsureSymbolsInitialized();

    if (!g_symbolsInitialized.load()) {
        std::stringstream ss;
        ss << "0x" << std::hex << reinterpret_cast<uintptr_t>(address);
        return ss.str();
    }

    std::lock_guard<std::mutex> lock(g_symbolMutex);

    HANDLE process = GetCurrentProcess();
    DWORD64 addr64 = reinterpret_cast<DWORD64>(address);

    char buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME * sizeof(TCHAR)];
    PSYMBOL_INFO symbol = reinterpret_cast<PSYMBOL_INFO>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;

    std::stringstream result;
    result << "0x" << std::hex << addr64;

    DWORD64 displacement = 0;
    if (SymFromAddr(process, addr64, &displacement, symbol)) {
        result << " " << symbol->Name;
        if (displacement != 0) { result << "+0x" << std::hex << displacement; }

        IMAGEHLP_LINE64 line;
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD lineDisplacement = 0;
        if (SymGetLineFromAddr64(process, addr64, &lineDisplacement, &line)) {
            const char* filename = strrchr(line.FileName, '\\');
            if (!filename)
                filename = line.FileName;
            else
                filename++;

            result << " [" << filename << ":" << std::dec << line.LineNumber << "]";
        }
    }

    return result.str();
}

// Helper to format full stack trace with symbols
std::string FormatStackTraceWithSymbols(void** stack, USHORT frames, int skipFrames = 0) {
    std::stringstream ss;
    ss << "Stack trace (" << std::dec << (frames - skipFrames) << " frames):";
    for (USHORT i = skipFrames; i < frames; i++) { ss << "\n  [" << std::dec << (i - skipFrames) << "] " << ResolveStackFrame(stack[i]); }
    return ss.str();
}

void SignalHandler(int sig) {
    if (sig == SIGABRT) {
        Log("!!! SIGABRT SIGNAL RECEIVED - ABNORMAL TERMINATION !!!");
        FlushLogsBestEffort(500);

        // Capture stack trace
        void* stack[64];
        USHORT frames = CaptureStackBackTrace(1, 64, stack, NULL);
        Log(FormatStackTraceWithSymbols(stack, frames));
        FlushLogsBestEffort(500); // Force flush after stack trace
    }

    signal(sig, SIG_DFL);
    raise(sig);
}

extern "C" void abort() {
    static std::atomic<bool> abortInProgress{ false };
    if (abortInProgress.exchange(true)) {
        signal(SIGABRT, SIG_DFL);
        raise(SIGABRT);
        TerminateProcess(GetCurrentProcess(), 3);
    }

    DWORD lastError = GetLastError();
    DWORD threadId = GetCurrentThreadId();
    DWORD processId = GetCurrentProcessId();

    std::stringstream contextSs;
    contextSs << "=== ABORT() CALLED ===" << std::endl;
    contextSs << "Thread ID: " << threadId << std::endl;
    contextSs << "Process ID: " << processId << std::endl;
    if (lastError != 0) {
        contextSs << "GetLastError: " << lastError << " (0x" << std::hex << lastError << std::dec << ")";

        const std::string errorMsg = platform::GetSystemErrorText(static_cast<int>(lastError));
        if (!errorMsg.empty()) { contextSs << " - " << errorMsg; }
        contextSs << std::endl;
    }

    std::exception_ptr eptr = std::current_exception();
    if (eptr) {
        try {
            std::rethrow_exception(eptr);
        } catch (const std::exception& e) { contextSs << "Active C++ Exception: " << e.what() << std::endl; } catch (...) {
            contextSs << "Active C++ Exception: (unknown type)" << std::endl;
        }
    }

    Log(contextSs.str());
    FlushLogsBestEffort(500);

    // Capture stack trace at abort point
    void* stack[64];
    USHORT frames = CaptureStackBackTrace(1, 64, stack, NULL);
    Log(FormatStackTraceWithSymbols(stack, frames));
    FlushLogsBestEffort(500); // Force flush after stack trace

    signal(SIGABRT, SIG_DFL);
    raise(SIGABRT);

    TerminateProcess(GetCurrentProcess(), 3);
}

void LogException(const std::string& context, DWORD exceptionCode, EXCEPTION_POINTERS* exceptionInfo) {
    // If an exception occurs repeatedly (e.g. every frame inside SwapBuffers), logging + stack traces + FlushLogs()

    const uint64_t nowMs = GetTickCount64();
    const uintptr_t addr = (exceptionInfo && exceptionInfo->ExceptionRecord)
                               ? reinterpret_cast<uintptr_t>(exceptionInfo->ExceptionRecord->ExceptionAddress)
                               : 0;

    // Per-process spam guard for repeated identical SEH events.
    static std::atomic<uint64_t> s_lastSehLogMs{ 0 };
    static std::atomic<DWORD> s_lastSehCode{ 0 };
    static std::atomic<uintptr_t> s_lastSehAddr{ 0 };
    static std::atomic<uint32_t> s_suppressedSehCount{ 0 };

    const DWORD lastCode = s_lastSehCode.load(std::memory_order_relaxed);
    const uintptr_t lastAddr = s_lastSehAddr.load(std::memory_order_relaxed);
    const uint64_t lastMs = s_lastSehLogMs.load(std::memory_order_relaxed);

    constexpr uint64_t kRepeatSuppressWindowMs = 250;
    const bool isRepeatBurst = (exceptionCode == lastCode) && (addr == lastAddr) && (lastMs != 0) && ((nowMs - lastMs) < kRepeatSuppressWindowMs);
    if (isRepeatBurst) {
        s_suppressedSehCount.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    const uint32_t suppressed = s_suppressedSehCount.exchange(0, std::memory_order_relaxed);
    if (suppressed > 0) {
        Log("(Suppressed " + std::to_string(suppressed) + " repeat structured exceptions in last " +
            std::to_string(kRepeatSuppressWindowMs) + "ms)");
    }

    s_lastSehCode.store(exceptionCode, std::memory_order_relaxed);
    s_lastSehAddr.store(addr, std::memory_order_relaxed);
    s_lastSehLogMs.store(nowMs, std::memory_order_relaxed);

    std::stringstream ss;
    ss << "STRUCTURED EXCEPTION in " << context << ": Code=0x" << std::hex << exceptionCode;
    if (addr != 0) { ss << " Address=0x" << std::hex << addr; }
    Log(ss.str());

    // Try to get a simple stack trace, but do it at most once per second.
    static std::atomic<uint64_t> s_lastStackMs{ 0 };
    const uint64_t lastStack = s_lastStackMs.load(std::memory_order_relaxed);
    constexpr uint64_t kStackTraceMinIntervalMs = 1000;
    if (exceptionInfo && (lastStack == 0 || (nowMs - lastStack) >= kStackTraceMinIntervalMs)) {
        s_lastStackMs.store(nowMs, std::memory_order_relaxed);
        void* stack[32];
        USHORT frames = CaptureStackBackTrace(0, 32, stack, NULL);
        Log(FormatStackTraceWithSymbols(stack, frames));
    }

    static std::atomic<uint64_t> s_lastFlushMs{ 0 };
    constexpr uint64_t kFlushMinIntervalMs = 1000;
    const uint64_t lastFlush = s_lastFlushMs.load(std::memory_order_relaxed);
    if (lastFlush == 0 || (nowMs - lastFlush) >= kFlushMinIntervalMs) {
        s_lastFlushMs.store(nowMs, std::memory_order_relaxed);
        FlushLogsBestEffort(500);
    }
}

static std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_previousUnhandledExceptionFilter{ nullptr };

LONG WINAPI CustomUnhandledExceptionFilter(EXCEPTION_POINTERS* exceptionInfo) {
    FlushLogsBestEffort(500);

    std::cerr << "[Toolscreen] EXCEPTION FILTER TRIGGERED" << std::endl;
    std::cerr.flush();

    if (exceptionInfo && exceptionInfo->ExceptionRecord) {
        DWORD code = exceptionInfo->ExceptionRecord->ExceptionCode;
        std::stringstream ss;
        ss << "=== UNHANDLED EXCEPTION ===";
        ss << "\nException Code: 0x" << std::hex << code;
        ss << "\nException Address: 0x" << std::hex << reinterpret_cast<uintptr_t>(exceptionInfo->ExceptionRecord->ExceptionAddress);
        ss << "\nFlags: 0x" << std::hex << exceptionInfo->ExceptionRecord->ExceptionFlags;

        switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
            ss << "\nType: ACCESS_VIOLATION";
            if (exceptionInfo->ExceptionRecord->NumberParameters >= 2) {
                ss << "\nAccess Type: "
                   << (exceptionInfo->ExceptionRecord->ExceptionInformation[0] == 0   ? "Read"
                       : exceptionInfo->ExceptionRecord->ExceptionInformation[0] == 1 ? "Write"
                                                                                      : "Execute");
                ss << "\nAddress: 0x" << std::hex << exceptionInfo->ExceptionRecord->ExceptionInformation[1];
            }
            break;
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            ss << "\nType: ARRAY_BOUNDS_EXCEEDED";
            break;
        case EXCEPTION_BREAKPOINT:
            ss << "\nType: BREAKPOINT";
            break;
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            ss << "\nType: DATATYPE_MISALIGNMENT";
            break;
        case EXCEPTION_FLT_DENORMAL_OPERAND:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_FLT_INEXACT_RESULT:
        case EXCEPTION_FLT_INVALID_OPERATION:
        case EXCEPTION_FLT_OVERFLOW:
        case EXCEPTION_FLT_STACK_CHECK:
        case EXCEPTION_FLT_UNDERFLOW:
            ss << "\nType: FLOATING_POINT_EXCEPTION";
            break;
        case EXCEPTION_ILLEGAL_INSTRUCTION:
            ss << "\nType: ILLEGAL_INSTRUCTION";
            break;
        case EXCEPTION_IN_PAGE_ERROR:
            ss << "\nType: IN_PAGE_ERROR";
            break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
            ss << "\nType: INTEGER_DIVIDE_BY_ZERO";
            break;
        case EXCEPTION_INT_OVERFLOW:
            ss << "\nType: INTEGER_OVERFLOW";
            break;
        case EXCEPTION_INVALID_DISPOSITION:
            ss << "\nType: INVALID_DISPOSITION";
            break;
        case EXCEPTION_NONCONTINUABLE_EXCEPTION:
            ss << "\nType: NONCONTINUABLE_EXCEPTION";
            break;
        case EXCEPTION_PRIV_INSTRUCTION:
            ss << "\nType: PRIVILEGED_INSTRUCTION";
            break;
        case EXCEPTION_STACK_OVERFLOW:
            ss << "\nType: STACK_OVERFLOW";
            break;
        default:
            ss << "\nType: UNKNOWN";
            break;
        }

        Log(ss.str());

        // Capture stack trace
        void* stack[64];
        USHORT frames = CaptureStackBackTrace(0, 64, stack, NULL);
        Log(FormatStackTraceWithSymbols(stack, frames));
    }

    Log("=== END EXCEPTION DETAILS ===");

    FlushLogsBestEffort(500);

    std::cerr << "[Toolscreen] EXCEPTION LOGGED - Check log file" << std::endl;
    std::cerr.flush();

#if defined(_M_ARM64)
    // Java writes its crash report from this filter on ARM64. On x64 it does not need the filter.
    if (const auto previousFilter = g_previousUnhandledExceptionFilter.load()) { return previousFilter(exceptionInfo); }
#endif
    return EXCEPTION_CONTINUE_SEARCH;
}

void SEHTranslator(unsigned int code, EXCEPTION_POINTERS* info) {
    LogException("SEH_Translator", code, info);
    throw SE_Exception(code, info);
}

void EnsureSymbolsInitialized() {
    std::lock_guard<std::mutex> lock(g_symbolMutex);

    if (g_symbolsInitialized.load()) { return; }

    /*// Check if PDB file exists before doing any symbol initialization work
    const char* pdbPath = "C:\\Toolscreen.pdb";
    if (GetFileAttributesA(pdbPath) == INVALID_FILE_ATTRIBUTES) {
        Log("WARNING: PDB file not found at C:\\Toolscreen.pdb - symbols will not be available");
        return;
    }*/

    HANDLE process = GetCurrentProcess();

    HMODULE hCurrentModule = NULL;
    if (!GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCTSTR)&EnsureSymbolsInitialized, &hCurrentModule)) {
        Log("FAILED: Could not determine current module handle.");
        return;
    }

    DWORD64 dllBaseAddr = (DWORD64)hCurrentModule;

    std::stringstream ssAddr;
    ssAddr << "Detected DLL loaded at address: 0x" << std::hex << dllBaseAddr;
    Log(ssAddr.str());
    g_symbolsInitialized.store(true);
    return;
    /*

    DWORD options = SymGetOptions();
    options |= SYMOPT_LOAD_LINES;
    options |= SYMOPT_UNDNAME;
    options |= SYMOPT_DEFERRED_LOADS;
    options |= SYMOPT_FAIL_CRITICAL_ERRORS;
    SymSetOptions(options);

    if (!SymInitialize(process, NULL, FALSE)) {
        DWORD error = GetLastError();
        std::stringstream ss;
        ss << "FAILED: SymInitialize error " << error;
        Log(ss.str());
        return;
    }

    Log(std::string("Force loading PDB: ") + pdbPath);

    DWORD pdbFileSize = 0;
    WIN32_FILE_ATTRIBUTE_DATA fileInfo;
    if (GetFileAttributesExA(pdbPath, GetFileExInfoStandard, &fileInfo)) { pdbFileSize = fileInfo.nFileSizeLow; }

    DWORD64 baseAddr = SymLoadModuleEx(process, NULL, pdbPath, NULL, dllBaseAddr, pdbFileSize, NULL, 0);

    if (baseAddr == 0) {
        DWORD error = GetLastError();
        std::stringstream ss;
        ss << "FAILED: SymLoadModuleEx error " << error << " (0x" << std::hex << error << ")";
        Log(ss.str());
    } else {
        g_symbolsInitialized.store(true);
        Log("SUCCESS: Symbols loaded manually from Toolscreen.pdb mapped to Toolscreen memory.");
    }*/
}

namespace platform {

void InstallCrashHandlers() {
    EnsureSymbolsInitialized();

    signal(SIGABRT, SignalHandler);

    const LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = SetUnhandledExceptionFilter(CustomUnhandledExceptionFilter);
    if (previousFilter != CustomUnhandledExceptionFilter) { g_previousUnhandledExceptionFilter = previousFilter; }

    // Install SEH to C++ exception translator
    _set_se_translator(SEHTranslator);

    Log("Global exception handlers installed (SEH + SIGABRT + Symbols)");
}

void InstallThreadFaultHandler() { _set_se_translator(SEHTranslator); }

bool RunGuarded(const std::string& name, const std::function<void()>& body) {
    InstallThreadFaultHandler();
    try {
        body();
        return true;
    } catch (const SE_Exception& e) {
        // "ImageLoadThread (SEH) for 'x'"
        LogException(std::string(name).insert((std::min)(name.find(' '), name.size()), " (SEH)"), e.getCode(), e.getInfo());
    } catch (const std::exception& e) {
        LogException(name, e);
    } catch (...) {
        Log("EXCEPTION in " + name + ": Unknown exception");
    }
    return false;
}

bool RunFaultGuarded(void (*function)(void* context), void* context) noexcept {
    __try {
        function(context);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace platform
