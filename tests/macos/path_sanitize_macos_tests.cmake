toolscreen_add_macos_test(toolscreen_macos_path_sanitize_tests
    SOURCES
        tests/macos/path_sanitize_macos_tests.cpp
        src/platform/macos/text.cpp
        src/platform/macos/paths.mm
        src/platform/macos/process.mm
    CASES
        HomeFolderCollapses
        OtherUsersAreMasked
        OtherPathsStay
        OwnHomeComesFromEnvironment
        ConfiguredPaths
        AccountArgumentsOfTheCommandLine
        TextConversion
)
target_link_libraries(toolscreen_macos_path_sanitize_tests PRIVATE "-framework Foundation")
