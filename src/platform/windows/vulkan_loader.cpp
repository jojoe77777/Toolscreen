#include "platform/windows/vulkan_loader.h"

#include "common/utils.h"
#include "platform/vulkan_platform.h"
#include "platform/windows/game_window.h"
#include "platform/windows/window_attach.h"

#include "MinHook.h"

#include <atomic>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace VulkanHooks;

std::atomic<bool> g_exportsHooked{ false };
std::atomic<bool> g_loaderCameFirst{ false };
// Keeps the export hooks apart from the hooks that EnableCreatedHooks enables all at once.
constexpr ULONG_PTR kExportHookIdent = 0x54535600;
std::atomic<PFN_vkCreateWin32SurfaceKHR> g_realCreateWin32SurfaceKHR{ nullptr };

VKAPI_ATTR VkResult VKAPI_CALL hkCreateWin32SurfaceKHR(
    VkInstance instance, const VkWin32SurfaceCreateInfoKHR* info,
    const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    const auto createSurface = g_realCreateWin32SurfaceKHR.load(std::memory_order_acquire);
    if (!createSurface) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = createSurface(instance, info, allocator, surface);
    if (result == VK_SUCCESS && info && surface && *surface) {
        HWND hwnd = info->hwnd;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (hwnd && IsWindow(hwnd) && pid == GetCurrentProcessId()) {
            TrackSurface(*surface, instance, hwnd);
            Log("[VULKAN] Tracked Win32 surface for its exact Minecraft window.");
        } else {
            Log("[VULKAN] Ignored a Win32 surface with a non-process or invalid HWND.");
        }
    }
    return result;
}

} // namespace

namespace VulkanHooks {

HWND FindDxgiPresentWindow() {
    const HWND rendered = g_subclassedHwnd.load(std::memory_order_acquire);
    return rendered && IsWindow(rendered) ? rendered : g_minecraftHwnd.load(std::memory_order_acquire);
}

bool IsDxgiPresentImage(const VkImageCreateInfo& info) {
    constexpr VkImageUsageFlags kPresentUsage =
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (info.imageType != VK_IMAGE_TYPE_2D || info.mipLevels != 1 || info.arrayLayers != 1 || info.samples != VK_SAMPLE_COUNT_1_BIT ||
        (info.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0 || (info.usage & ~kPresentUsage) != 0) {
        return false;
    }
    for (auto next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext) {
        if (next->sType != VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO) continue;
        return (reinterpret_cast<const VkExternalMemoryImageCreateInfo*>(next)->handleTypes &
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT) != 0;
    }
    return false;
}

bool HookLoadedVulkanLoader() {
    // Normally the loader is not here yet, and LWJGL's lookup of vkGetInstanceProcAddr is answered with a hook. If it is
    // already loaded, LWJGL may keep the real addresses, so hook the functions behind them instead. The loader stays loaded
    // from then on because a reload would drop the hooks.
    HMODULE loader = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"vulkan-1.dll", &loader) || !loader) return false;
    g_loaderCameFirst.store(true, std::memory_order_release);

    // A second Toolscreen copy in the game answers lookups through the normal GetProcAddress with its own functions.
    auto getProcAddress = reinterpret_cast<decltype(&GetProcAddress)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetProcAddress"));
    if (!getProcAddress) getProcAddress = &GetProcAddress;

    // MinHook writes the trampolines into these pointers while the other threads are stopped.
    const LoaderHooks hooks = GetLoaderHooks();
    static_assert(sizeof(hooks.realGetInstanceProcAddr) == sizeof(void*) && sizeof(hooks.realCreateInstance) == sizeof(void*));
    MH_STATUS status = MH_CreateHookEx(kExportHookIdent, reinterpret_cast<void*>(getProcAddress(loader, "vkGetInstanceProcAddr")),
                                       reinterpret_cast<void*>(hooks.getInstanceProcAddr), reinterpret_cast<void**>(&hooks.realGetInstanceProcAddr));
    if (status == MH_OK) {
        status = MH_CreateHookEx(kExportHookIdent, reinterpret_cast<void*>(getProcAddress(loader, "vkCreateInstance")),
                                 reinterpret_cast<void*>(hooks.createInstance), reinterpret_cast<void**>(&hooks.realCreateInstance));
    }
    if (status == MH_OK) status = MH_EnableHookEx(kExportHookIdent, MH_ALL_HOOKS);
    if (status != MH_OK) {
        MH_RemoveHookEx(kExportHookIdent, MH_ALL_HOOKS);
        hooks.realGetInstanceProcAddr.store(nullptr, std::memory_order_release);
        hooks.realCreateInstance.store(nullptr, std::memory_order_release);
        Log(std::string("[VULKAN] WARNING: vulkan-1.dll was loaded before Toolscreen and could not be hooked (") + MH_StatusToString(status) +
            "). If the game has already looked up its Vulkan functions, Toolscreen will not work with Vulkan in this session.");
        return false;
    }
    g_exportsHooked.store(true, std::memory_order_release);
    Log("[VULKAN] vulkan-1.dll was loaded before Toolscreen; hooked its functions. Vulkan instances created from now on are tracked.");
    return true;
}

bool EnableProcessLocalObsRedirectLayer(HMODULE toolscreenModule) {
    if (!toolscreenModule) {
        LogCategory("init", "[VULKAN][LAYER] Process-local layer enable failed: Toolscreen module is null.");
        return false;
    }
    std::vector<wchar_t> modulePath(32768);
    const DWORD length = GetModuleFileNameW(
        toolscreenModule, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        LogCategory("init", "[VULKAN][LAYER] Process-local layer enable failed: module path unavailable.");
        return false;
    }
    std::wstring directory(modulePath.data(), length);
    const size_t slash = directory.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        LogCategory("init", "[VULKAN][LAYER] Process-local layer enable failed: module directory unavailable.");
        return false;
    }
    directory.resize(slash);
    const std::wstring layerDll = directory + L"\\Toolscreen.dll";
    const std::wstring manifest =
        directory + L"\\VK_LAYER_TOOLSCREEN_obs_redirect.json";
    if (GetFileAttributesW(layerDll.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(manifest.c_str()) == INVALID_FILE_ATTRIBUTES) {
        LogCategory(
            "init",
            "[VULKAN][LAYER] Process-local layer unavailable; expected " +
                WideToUtf8(layerDll) + " and " + WideToUtf8(manifest) +
                ". Stock Vulkan/OBS behavior will be preserved.");
        return false;
    }

    auto appendEnvironmentValue = [](const wchar_t* name,
                                     const std::wstring& value,
                                     wchar_t separator) {
        const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
        std::wstring combined;
        if (required > 1) {
            combined.resize(required);
            const DWORD copied = GetEnvironmentVariableW(
                name, combined.data(), required);
            combined.resize(copied);
            const bool alreadyPresent =
                combined == value ||
                combined.find(std::wstring(1, separator) + value) !=
                    std::wstring::npos ||
                combined.find(value + std::wstring(1, separator)) !=
                    std::wstring::npos;
            if (!alreadyPresent) {
                combined.push_back(separator);
                combined += value;
            }
        } else {
            combined = value;
        }
        return SetEnvironmentVariableW(name, combined.c_str()) != FALSE;
    };
    auto obsLayerRegisteredInHive = [](HKEY hive) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(
                hive, L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers", 0,
                KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
            return false;
        }
        bool found = false;
        for (DWORD index = 0; !found; ++index) {
            wchar_t name[32768]{};
            DWORD nameLength = static_cast<DWORD>(std::size(name));
            DWORD type = 0;
            DWORD enabled = 1;
            DWORD dataLength = sizeof(enabled);
            const LSTATUS status = RegEnumValueW(
                key, index, name, &nameLength, nullptr, &type,
                reinterpret_cast<BYTE*>(&enabled), &dataLength);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS || type != REG_DWORD || enabled != 0)
                continue;
            std::wstring path(name, nameLength);
            const size_t slash = path.find_last_of(L"\\/");
            const std::wstring leaf =
                slash == std::wstring::npos ? path : path.substr(slash + 1);
            found =
                _wcsicmp(leaf.c_str(), L"obs-vulkan64.json") == 0 &&
                GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
        }
        RegCloseKey(key);
        return found;
    };
    const bool obsLayerRegistered =
        obsLayerRegisteredInHive(HKEY_CURRENT_USER) ||
        obsLayerRegisteredInHive(HKEY_LOCAL_MACHINE);

    std::wstring orderedLayers =
        obsLayerRegistered
            ? L"VK_LAYER_OBS_HOOK;VK_LAYER_TOOLSCREEN_obs_redirect"
            : L"VK_LAYER_TOOLSCREEN_obs_redirect";
    const DWORD existingLength =
        GetEnvironmentVariableW(L"VK_INSTANCE_LAYERS", nullptr, 0);
    if (existingLength > 1) {
        std::wstring existing(existingLength, L'\0');
        existing.resize(GetEnvironmentVariableW(
            L"VK_INSTANCE_LAYERS", existing.data(), existingLength));
        size_t start = 0;
        while (start <= existing.size()) {
            const size_t end = existing.find(L';', start);
            const std::wstring layer = existing.substr(
                start, end == std::wstring::npos ? std::wstring::npos
                                                 : end - start);
            if (!layer.empty() &&
                _wcsicmp(layer.c_str(), L"VK_LAYER_OBS_HOOK") != 0 &&
                _wcsicmp(
                    layer.c_str(),
                    L"VK_LAYER_TOOLSCREEN_obs_redirect") != 0) {
                orderedLayers += L";" + layer;
            }
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
    }

    const bool pathSet =
        appendEnvironmentValue(L"VK_LAYER_PATH", directory, L';') &&
        appendEnvironmentValue(L"VK_ADD_LAYER_PATH", directory, L';');
    SetEnvironmentVariableW(kLayerHostPidVariable, std::to_wstring(GetCurrentProcessId()).c_str());
    const bool layerSet = SetEnvironmentVariableW(
        L"VK_INSTANCE_LAYERS", orderedLayers.c_str()) != FALSE;
    if (!pathSet || !layerSet) {
        LogCategory(
            "init",
            "[VULKAN][LAYER] Failed to enable the process-local Vulkan layer (Win32 error " +
                std::to_string(GetLastError()) +
                "); stock Vulkan/OBS behavior will be preserved.");
        return false;
    }
    LogCategory(
        "init",
        "[VULKAN][LAYER] Process-local OBS redirect layer enabled before Vulkan instance/device creation: "
        "orderedLayers=" + WideToUtf8(orderedLayers) +
            " (first is top-most/closest to application), directory=" +
            WideToUtf8(directory) +
            ", obsLayerRegistered=" +
            std::string(obsLayerRegistered ? "true" : "false") +
            ". No registry or OBS installation state was modified.");
    return true;
}

void NotifyModuleLoaded(HMODULE module) {
    if (!module) return;
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, path, MAX_PATH)) return;
    std::wstring_view name(path);
    size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) name.remove_prefix(slash + 1);
    if (_wcsicmp(std::wstring(name).c_str(), L"vulkan-1.dll") == 0 ||
        _wcsicmp(std::wstring(name).c_str(), L"lwjgl.dll") == 0) {
        LogCategory("init", "[VULKAN] Observed graphics module " + WideToUtf8(std::wstring(name)) +
                                "; awaiting proc-address resolution.");
    }
}

FARPROC InterceptLoaderGetProcAddress(HMODULE module, LPCSTR name, FARPROC realFunction) {
    if (!module || !name || reinterpret_cast<uintptr_t>(name) <= 0xFFFFu || !realFunction) {
        return realFunction;
    }

    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, path, MAX_PATH)) return realFunction;
    std::wstring_view moduleName(path);
    const size_t slash = moduleName.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) moduleName.remove_prefix(slash + 1);
    if (_wcsicmp(std::wstring(moduleName).c_str(), L"vulkan-1.dll") != 0) {
        return realFunction;
    }

    // The hooks are in the functions themselves. Every lookup must return the same address because Minecraft 26.x compares
    // the ones that LWJGL and SDL got.
    if (g_exportsHooked.load(std::memory_order_acquire)) return realFunction;

    PFN_vkVoidFunction real = reinterpret_cast<PFN_vkVoidFunction>(realFunction);
    if (strcmp(name, "vkGetInstanceProcAddr") == 0) {
        GetLoaderHooks().realGetInstanceProcAddr.store(reinterpret_cast<PFN_vkGetInstanceProcAddr>(realFunction), std::memory_order_release);
        if (!g_loaderCameFirst.load(std::memory_order_acquire)) {
            Log("[VULKAN] LWJGL requested vkGetInstanceProcAddr; proc-address interception is active.");
        }
    }
    return reinterpret_cast<FARPROC>(SubstituteFunction(name, real));
}

} // namespace VulkanHooks

namespace platform::vulkan {

PFN_vkVoidFunction WrapSurfaceFunction(const char* name, PFN_vkVoidFunction real) {
    if (strcmp(name, "vkCreateWin32SurfaceKHR") != 0) return real;
    PFN_vkCreateWin32SurfaceKHR expected = nullptr;
    g_realCreateWin32SurfaceKHR.compare_exchange_strong(expected, reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(real), std::memory_order_acq_rel);
    return reinterpret_cast<PFN_vkVoidFunction>(&hkCreateWin32SurfaceKHR);
}

PFN_vkGetDeviceProcAddr GetRendererDeviceProcAddr(VkDevice device) {
    if (HMODULE layer = GetModuleHandleW(L"Toolscreen.dll")) {
        using GetLowerGdpaFn =
            PFN_vkGetDeviceProcAddr(VKAPI_PTR*)(VkDevice);
        if (auto getLower = reinterpret_cast<GetLowerGdpaFn>(
                GetProcAddress(
                    layer,
                    "ToolscreenVulkanLayerGetDeviceProcAddr"))) {
            return getLower(device);
        }
    }
    return nullptr;
}

bool DefersRendererTeardown(VkDevice device) { return GetRendererDeviceProcAddr(device) != nullptr; }

bool DescribeIndirectPresentImage(VkDevice device, const VkImageCreateInfo& info, SwapchainMetadata& target) {
    if (!IsDxgiPresentImage(info)) return false;
    target.device = device;
    target.format = info.format;
    target.extent = { info.extent.width, info.extent.height };
    target.usage = info.usage;
    // One imported image serves all frames, so it says nothing about how many are in flight. This is the number
    // of buffers in the game's DXGI swapchain.
    target.minImageCount = 3;
    target.presentedIndirectly = true;
    Log("[VULKAN] The game presents through DXGI; tracked its " + std::to_string(info.extent.width) + "x" +
        std::to_string(info.extent.height) + " Direct3D 12 image.");
    return true;
}

WindowHandle GetIndirectPresentWindow() { return FindDxgiPresentWindow(); }

bool BeginFrameWork() { return true; }
void EndFrameWork() {}

bool IsLibraryLoaded() { return GetModuleHandleW(L"vulkan-1.dll") != nullptr; }

void Shutdown() {
    if (g_exportsHooked.exchange(false, std::memory_order_acq_rel)) MH_RemoveHookEx(kExportHookIdent, MH_ALL_HOOKS);
}

} // namespace platform::vulkan
