#pragma once

#include <functional>
#include <string>

namespace platform {

// macOS handles only abort(): the JVM needs SIGSEGV and SIGBUS for itself.
void InstallCrashHandlers();
// Windows: turns access violations on this thread into C++ exceptions. macOS: does nothing.
void InstallThreadFaultHandler();

// Runs the body of a thread and logs what it throws under this name. False then. Installs the thread's fault handler.
bool RunGuarded(const std::string& name, const std::function<void()>& body);
// For a single risky call. Windows: also survives an access violation. macOS: catches exceptions only.
bool RunFaultGuarded(void (*function)(void* context), void* context) noexcept;

} // namespace platform
