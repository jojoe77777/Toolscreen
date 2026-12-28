#pragma once

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef __OBJC__
#import <Foundation/Foundation.h>
#endif

void Log(const std::string& message); // common/utils.h

// For wrappers and callbacks: no exception may reach Java, GLFW, SDL, AppKit or dyld. Both return false when the body threw.
// Do not call the real function inside, or a failure after it could lead to a second call.
namespace platform::macos {

inline void LogCaught(const char* where, const char* what) noexcept {
    try {
        Log(std::string("[MACOS] Exception in ") + where + ": " + what);
    } catch (...) {
    }
}

template <typename Body> bool RunNoThrow(const char* where, Body&& body) noexcept {
    try {
        std::forward<Body>(body)();
        return true;
    } catch (const std::exception& e) {
        LogCaught(where, e.what());
    } catch (...) {
        LogCaught(where, "unknown");
    }
    return false;
}

#ifdef __OBJC__
// The same for code that calls AppKit. Logs the reason of an NSException.
template <typename Body> bool RunNoThrowObjC(const char* where, Body&& body) noexcept {
    return RunNoThrow(where, [&] {
        @try {
            std::forward<Body>(body)();
        } @catch (NSException* exception) {
            const char* reason = exception.description.UTF8String;
            throw std::runtime_error(reason ? reason : "NSException");
        }
    });
}
#endif

} // namespace platform::macos
