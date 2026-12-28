# The callers that stand in for LWJGL and SDL come from hook_test.cmake.
function(add_fake_vulkan_library target_name output_name)
    toolscreen_add_macos_test_library(${target_name} tests/macos/fake_moltenvk.mm)
    target_include_directories(${target_name} PRIVATE ${vulkan_headers_SOURCE_DIR}/include)
    target_compile_definitions(${target_name} PRIVATE ${ARGN})
    target_link_libraries(${target_name} PRIVATE Toolscreen::glew "-framework Foundation")
    set_target_properties(${target_name} PROPERTIES OUTPUT_NAME "${output_name}")
endfunction()
add_fake_vulkan_library(vulkan_test_moltenvk libMoltenVK)
add_fake_vulkan_library(vulkan_test_loader libvulkan.1 FAKE_VULKAN_LOADER)
add_fake_vulkan_library(vulkan_test_renamed_loader vulkan_test_renamed_loader FAKE_VULKAN_LOADER)
set(fake_vulkan_libraries
    hook_test_caller_1 hook_test_caller_2 vulkan_test_moltenvk vulkan_test_loader vulkan_test_renamed_loader)

toolscreen_add_macos_test(toolscreen_vulkan_loader_tests
    SOURCES
        tests/macos/vulkan_loader_tests.mm
        src/platform/macos/vulkan_loader.mm
        src/platform/macos/import_rebinding.cpp
        src/platform/macos/symbol_hooks.cpp
    CASES
        same_address_for_everyone
        other_function_looked_up_first
        second_library_left_alone
        loader_finds_its_driver
        renamed_loader_finds_its_driver
        many_threads_at_once
        surface_finds_its_window
        surface_of_other_window_ignored
        surface_without_window
        exit_waits_for_a_frame
)
target_include_directories(toolscreen_vulkan_loader_tests PRIVATE ${vulkan_headers_SOURCE_DIR}/include)
target_link_libraries(toolscreen_vulkan_loader_tests PRIVATE Toolscreen::glew
    "-framework AppKit" "-framework CoreFoundation" "-framework Foundation" "-framework QuartzCore")
add_dependencies(toolscreen_vulkan_loader_tests ${fake_vulkan_libraries})
# A machine without a login session has no windows.
set_tests_properties(
    toolscreen_vulkan_loader_tests_surface_finds_its_window
    toolscreen_vulkan_loader_tests_surface_of_other_window_ignored
    toolscreen_vulkan_loader_tests_surface_without_window
    PROPERTIES SKIP_RETURN_CODE 77)

toolscreen_add_macos_test(toolscreen_vulkan_hooks_tests
    SOURCES
        tests/macos/vulkan_hooks_tests.mm
    CASES
        device_and_swapchain_tracked
        device_without_extras
        through_a_loader
)
target_link_libraries(toolscreen_vulkan_hooks_tests PRIVATE toolscreen_objects)
add_dependencies(toolscreen_vulkan_hooks_tests ${fake_vulkan_libraries})
