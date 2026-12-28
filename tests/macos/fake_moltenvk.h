#pragma once

// What fake_moltenvk.mm saw. Each copy of the library has its own.
struct FakeVulkanState {
    int createInstanceCalls = 0;
    int createDeviceCalls = 0;
    int createSwapchainCalls = 0;
    int presentCalls = 0;
    int blitCalls = 0;
    int metalSurfaces = 0;
    int macosSurfaces = 0;
    bool recursion = false;          // A loader reached itself through its own driver
    bool refuseNextDevice = false;   // Set by a test
    bool hostMemoryEnabled = false;  // By the last device
    bool dynamicRenderingEnabled = false;
    unsigned swapchainUsage = 0;
};

using GetFakeVulkanStateFn = FakeVulkanState*();
