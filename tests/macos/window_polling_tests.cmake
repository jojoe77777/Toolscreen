toolscreen_add_macos_test(toolscreen_macos_window_polling_tests
    SOURCES
        tests/macos/window_polling_tests.mm
        src/platform/macos/window_polling.mm
    CASES
        own_window
)
target_link_libraries(toolscreen_macos_window_polling_tests PRIVATE Toolscreen::glew "-framework AppKit" "-framework CoreGraphics")
# It skips systems that do not use this, and machines without a screen.
set_tests_properties(toolscreen_macos_window_polling_tests_own_window PROPERTIES SKIP_RETURN_CODE 77)
