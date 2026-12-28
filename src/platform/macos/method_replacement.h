#pragma once

#import <objc/runtime.h>

#include <type_traits>

// For Objective-C++ files only.
namespace platform::macos {

// Replaces an instance method. Function is the method's C type, for example void(id self, SEL command). original is set
// before the replacement can run. An inherited method is overridden in this class alone. False when there is none.
// Does nothing when original is set already: a second round could make the replacement its own original.
template <typename Function>
bool ReplaceMethod(Class cls, SEL selector, std::type_identity_t<Function>* replacement, Function*& original) {
    static_assert(std::is_function_v<Function>);
    if (original) return true;
    const Method method = class_getInstanceMethod(cls, selector);
    if (!method) return false;
    original = reinterpret_cast<Function*>(method_getImplementation(method));
    class_replaceMethod(cls, selector, reinterpret_cast<IMP>(replacement), method_getTypeEncoding(method));
    return true;
}

} // namespace platform::macos
