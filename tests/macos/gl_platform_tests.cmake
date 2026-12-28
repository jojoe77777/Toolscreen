toolscreen_add_macos_test(toolscreen_gl_platform_tests
    SOURCES
        tests/macos/gl_platform_tests.cpp
        src/platform/macos/gl_platform.cpp
        src/platform/macos/glsl_legacy.cpp
    CASES
        legacy_context
        core_context
)
target_compile_definitions(toolscreen_gl_platform_tests PRIVATE TOOLSCREEN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(toolscreen_gl_platform_tests PRIVATE Toolscreen::glew "-framework OpenGL")
# A machine without a GPU may lack one of the contexts.
set_tests_properties(toolscreen_gl_platform_tests_legacy_context toolscreen_gl_platform_tests_core_context
    PROPERTIES SKIP_RETURN_CODE 77)
