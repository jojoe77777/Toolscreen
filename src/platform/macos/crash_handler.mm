#import <Foundation/Foundation.h>

#include "platform/crash_handler.h"

#include <cstdint>
#include <cstdlib>
#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach/mach_init.h>
#include <mach/semaphore.h>
#include <mach/sync_policy.h>
#include <mach/task.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <format>
#include <memory>
#include <stdexcept>

void Log(const std::string& message);        // common/utils.h
void FlushLogsBestEffort(int lockTimeoutMs); // common/utils.h

namespace {

constexpr int kMaxFrames = 64;
constexpr int kFlushTimeoutMs = 500;
constexpr unsigned int kReportTimeoutSeconds = 3;

struct sigaction g_previousAction {};
semaphore_t g_reportRequest = MACH_PORT_NULL;
semaphore_t g_reportDone = MACH_PORT_NULL;
pthread_t g_reportThread{};
std::atomic<bool> g_aborting{ false };
void* g_frames[kMaxFrames];
int g_frameCount = 0;

std::string DescribeFrame(void* address) {
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    std::string text = std::format("0x{:x}", value);
    Dl_info info{};
    if (dladdr(address, &info) == 0 || info.dli_fname == nullptr) { return text; }

    const std::string image = info.dli_fname;
    text += " " + image.substr(image.rfind('/') + 1);
    // With this offset atos can name functions that have no symbol here.
    text += std::format("+0x{:x}", value - reinterpret_cast<std::uintptr_t>(info.dli_fbase));
    if (info.dli_sname != nullptr) {
        int status = -1;
        const std::unique_ptr<char, decltype(&std::free)> name(abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status), &std::free);
        text += std::format(" {}+0x{:x}", status == 0 && name ? name.get() : info.dli_sname,
                            value - reinterpret_cast<std::uintptr_t>(info.dli_saddr));
    }
    return text;
}

void* ReportThreadMain(void*) {
    pthread_setname_np("Toolscreen crash log");
    while (semaphore_wait(g_reportRequest) != KERN_SUCCESS) {}
    try {
        Log("!!! SIGABRT SIGNAL RECEIVED - ABNORMAL TERMINATION !!!");
        FlushLogsBestEffort(kFlushTimeoutMs);
        std::string trace = std::format("Stack trace ({} frames):", g_frameCount);
        for (int i = 0; i < g_frameCount; ++i) { trace += std::format("\n  [{}] {}", i, DescribeFrame(g_frames[i])); }
        Log(trace);
        FlushLogsBestEffort(kFlushTimeoutMs);
    } catch (...) {
    }
    semaphore_signal(g_reportDone);
    return nullptr;
}

// The thread that aborts can hold the lock of the heap or of the log, for example when the JVM gives up after a crash in
// malloc. So another thread writes the report, and this one waits for a limited time.
void OnAbort(int signal) {
    if (!g_aborting.exchange(true)) {
        g_frameCount = backtrace(g_frames, kMaxFrames);
        semaphore_signal(g_reportRequest);
        const mach_timespec_t limit{ kReportTimeoutSeconds, 0 };
        while (semaphore_timedwait(g_reportDone, limit) == KERN_ABORTED) {}
    } else if (!pthread_equal(pthread_self(), g_reportThread)) {
        sleep(kReportTimeoutSeconds);
    }
    // The signal stays blocked until this function returns. Then the previous action runs, which ends the process.
    sigaction(signal, &g_previousAction, nullptr);
    raise(signal);
}

} // namespace

namespace platform {

void InstallCrashHandlers() {
    if (g_reportRequest != MACH_PORT_NULL) { return; }
    if (semaphore_create(mach_task_self(), &g_reportRequest, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS ||
        semaphore_create(mach_task_self(), &g_reportDone, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS ||
        pthread_create(&g_reportThread, nullptr, ReportThreadMain, nullptr) != 0) {
        Log("WARNING: Could not install the SIGABRT handler.");
        return;
    }
    pthread_detach(g_reportThread);

    struct sigaction action {};
    action.sa_handler = OnAbort;
    action.sa_flags = SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGABRT, nullptr, &g_previousAction) != 0 || sigaction(SIGABRT, &action, nullptr) != 0) {
        Log("WARNING: Could not install the SIGABRT handler.");
        return;
    }
    Log("Crash handler installed (SIGABRT)");
}

void InstallThreadFaultHandler() {}

bool RunGuarded(const std::string& name, const std::function<void()>& body) {
    try {
        @try {
            body();
        } @catch (NSException* exception) {
            const char* const reason = exception.description.UTF8String;
            throw std::runtime_error(reason != nullptr ? reason : "NSException");
        }
        return true;
    } catch (const std::exception& e) {
        Log("EXCEPTION in " + name + ": " + e.what());
    } catch (...) {
        Log("EXCEPTION in " + name + ": Unknown exception");
    }
    return false;
}

bool RunFaultGuarded(void (*function)(void* context), void* context) noexcept {
    try {
        function(context);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace platform
