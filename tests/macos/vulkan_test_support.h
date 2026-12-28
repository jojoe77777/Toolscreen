#pragma once

// For the two Vulkan test programs: libraries next to the program and a caller that stands in for LWJGL or SDL.
#include "fake_moltenvk.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>

#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

inline int g_failures = 0;

inline void Check(bool condition, const char* label) {
    if (!condition) {
        std::cerr << "  ASSERT FAILED: " << label << '\n';
        ++g_failures;
    }
}

inline void* OpenTestLibrary(const char* file) {
    char executable[PATH_MAX];
    std::uint32_t size = sizeof(executable);
    if (_NSGetExecutablePath(executable, &size) != 0) std::exit(3);
    void* const handle = dlopen((std::filesystem::path(executable).parent_path() / file).c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        std::cerr << "  " << dlerror() << '\n';
        std::exit(3);
    }
    return handle;
}

inline FakeVulkanState& StateOf(void* library) {
    return *reinterpret_cast<GetFakeVulkanStateFn*>(dlsym(library, "GetFakeVulkanState"))();
}

// hook_test_caller.cpp
struct Caller {
    explicit Caller(const char* file)
        : lookup(reinterpret_cast<void* (*)(void*, const char*)>(dlsym(OpenTestLibrary(file), "CallerDlsym"))) {}

    template <typename Function> Function Find(void* library, const char* name) const {
        return reinterpret_cast<Function>(lookup(library, name));
    }

    void* (*lookup)(void*, const char*);
};

struct TestCase {
    const char* name;
    std::function<void()> run;
};

inline constexpr int kSkipped = 77;

inline int RunTests(int argc, char** argv, const std::vector<TestCase>& cases) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const TestCase& test : cases) std::cout << test.name << '\n';
        return 0;
    }
    if (argc != 3 || std::strcmp(argv[1], "--run") != 0) return 2;
    for (const TestCase& test : cases) {
        if (std::strcmp(argv[2], test.name) != 0) continue;
        test.run();
        return g_failures == 0 ? 0 : 1;
    }
    return 2;
}
