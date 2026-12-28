#pragma once

namespace platform::macos {

// The answer to a lookup of a vk* name, see symbol_hooks.h. Everyone who asks for a function of the game's Vulkan library
// gets the same address: Minecraft 26.3 and later compare what LWJGL and SDL got and give Vulkan up when it differs.
void* InterceptVulkanSymbol(const char* name, void* real, const void* caller);

} // namespace platform::macos
