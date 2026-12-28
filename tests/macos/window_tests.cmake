toolscreen_add_macos_test_library(fake_glfw tests/macos/fake_glfw.cpp)
toolscreen_add_macos_test_library(fake_sdl tests/macos/fake_sdl.cpp)

toolscreen_add_macos_test(toolscreen_macos_window_tests
    SOURCES
        tests/macos/window_tests.cpp
        tests/macos/window_tests_native.mm
        src/platform/macos/game_window.mm
        src/platform/macos/glfw_window_hooks.mm
        src/platform/macos/main_thread.mm
        src/platform/macos/opengl_present.mm
        src/platform/macos/sdl_window_hooks.mm
        src/platform/macos/symbol_hooks.cpp
        src/platform/macos/timing.cpp
        src/platform/macos/tracked_window.mm
    CASES
        callbacks_before_the_first_pump
        mode_resize_reaches_the_callbacks
        real_resize_keeps_the_mode_size
        request_before_ready_is_kept
        fullscreen_exit_restores_the_real_size
        swap_draws_once
        hidden_glfw_helper
        new_window_gets_the_last_size
        waiting_game_wakes_up
        sdl_helper_opengl
        sdl_helper_vulkan
        sdl_real_resize
        sdl_fullscreen_exit
        sdl_wait_hides_the_wake_event
        sdl_warps_wait_for_the_settings
        borderless_window
        lwjgl2_window
)
target_include_directories(toolscreen_macos_window_tests PRIVATE
    ${TOOLSCREEN_GENERATED_DIR}
    ${nlohmann_json_SOURCE_DIR}/single_include
    ${vulkan_headers_SOURCE_DIR}/include
)
target_link_libraries(toolscreen_macos_window_tests PRIVATE Toolscreen::glew toolscreen_imgui
    "-framework AppKit" "-framework CoreFoundation" "-framework CoreGraphics" "-framework OpenGL")
add_dependencies(toolscreen_macos_window_tests fake_glfw fake_sdl)
get_property(window_tests DIRECTORY PROPERTY TESTS)
list(FILTER window_tests INCLUDE REGEX "^toolscreen_macos_window_tests_")
# A machine without a window server cannot run them.
set_tests_properties(${window_tests} PROPERTIES SKIP_RETURN_CODE 77)
