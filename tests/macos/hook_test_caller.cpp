// Stands in for liblwjgl.dylib: it looks functions up for the test, with imports that Toolscreen has to rebind.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>

#define EXPORT extern "C" __attribute__((visibility("default")))

// Keeps the lookup before it from becoming a jump, which would hide this image from the function that is called.
static void* Keep(void* found) {
    __asm__ volatile("" : : "r"(found));
    return found;
}

EXPORT void* CallerDlsym(void* handle, const char* name) { return Keep(dlsym(handle, name)); }
EXPORT void* CallerBundleLookup(CFBundleRef bundle, CFStringRef name) { return Keep(CFBundleGetFunctionPointerForName(bundle, name)); }

// Each caller library has its own, so a lookup with RTLD_SELF shows whose return address dlsym saw.
EXPORT int glfwCallerMarker() { return HOOK_TEST_ID; }
EXPORT int CallerMarker() { return HOOK_TEST_ID; }
EXPORT void* CallerFindOwn(const char* name) { return Keep(dlsym(RTLD_SELF, name)); }
