foreach(number 1 2)
    toolscreen_add_macos_test_library(hook_test_caller_${number} tests/macos/hook_test_caller.cpp)
    target_compile_definitions(hook_test_caller_${number} PRIVATE HOOK_TEST_ID=${number})
    target_link_libraries(hook_test_caller_${number} PRIVATE "-framework CoreFoundation")

    toolscreen_add_macos_test_library(hook_test_library_${number} tests/macos/hook_test_library.cpp)
    target_compile_definitions(hook_test_library_${number} PRIVATE HOOK_TEST_ID=${number})
endforeach()

toolscreen_add_macos_test_library(hook_test_library_sdl2 tests/macos/hook_test_library.cpp)
target_compile_definitions(hook_test_library_sdl2 PRIVATE HOOK_TEST_ID=3 HOOK_TEST_SDL2)

toolscreen_add_macos_test(toolscreen_macos_hook_tests
    SOURCES
        tests/macos/hook_test.cpp
        src/platform/macos/import_rebinding.cpp
        src/platform/macos/symbol_hooks.cpp
    CASES
        rebound_images
        other_lookups_unchanged
        lookup_functions_replaced
        originals_filled_together
        second_library_left_alone
        sdl2_left_alone
        opengl_through_both_ways
        vulkan_interceptor_asked
        many_threads_at_once
)
target_link_libraries(toolscreen_macos_hook_tests PRIVATE "-framework CoreFoundation" "-framework OpenGL")
add_dependencies(toolscreen_macos_hook_tests
    hook_test_caller_1 hook_test_caller_2 hook_test_library_1 hook_test_library_2 hook_test_library_sdl2)
