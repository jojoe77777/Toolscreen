#include "platform/resources.h"

#include <Windows.h>

namespace platform {

std::span<const unsigned char> GetEmbeddedResource(int id) {
    // Our own module, not the game's: resources live in the DLL.
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&GetEmbeddedResource), &module)) {
        return {};
    }
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return {};
    const HGLOBAL loaded = LoadResource(module, resource);
    if (!loaded) return {};
    const void* data = LockResource(loaded);
    if (!data) return {};
    return { static_cast<const unsigned char*>(data), SizeofResource(module, resource) };
}

} // namespace platform
