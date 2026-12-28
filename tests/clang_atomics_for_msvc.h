#pragma once

// Two built-in functions of Clang that src/platform/macos uses, for the tests that compile those files with MSVC.

#include <atomic>

#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_ACQ_REL 4

template <typename T, typename V>
T __atomic_exchange_n(T* object, V value, int) {
    return std::atomic_ref<T>(*object).exchange(value);
}
template <typename T>
T __atomic_load_n(T* object, int) {
    return std::atomic_ref<T>(*object).load();
}
