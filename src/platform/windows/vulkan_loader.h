#pragma once

#include "render/vulkan/vulkan_hooks.h"

#include <Windows.h>

#include <vulkan/vulkan_win32.h>

namespace VulkanHooks {

// True for the image Minecraft imports from Direct3D 12 to present through DXGI.
bool IsDxgiPresentImage(const VkImageCreateInfo& info);
// With DXGI no VkSurfaceKHR names the window. Mods can open windows of their own, so this stays with the one Toolscreen
// already renders in for as long as it lives.
HWND FindDxgiPresentWindow();

// Holds the ID of the process that turned on the Vulkan layer. Programs it starts inherit the variable.
inline constexpr wchar_t kLayerHostPidVariable[] = L"TOOLSCREEN_LAYER_HOST_PID";

// Hooks vulkan-1.dll if it is already loaded; normally it is not. Call before GetProcAddress is hooked.
bool HookLoadedVulkanLoader();
bool EnableProcessLocalObsRedirectLayer(HMODULE toolscreenModule);
void NotifyModuleLoaded(HMODULE module);
FARPROC InterceptLoaderGetProcAddress(HMODULE module, LPCSTR name, FARPROC realFunction);

} // namespace VulkanHooks
