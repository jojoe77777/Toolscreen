toolscreen_add_macos_test(toolscreen_macos_pointer_speed_tests
    SOURCES
        tests/macos/pointer_speed_tests.cpp
        src/platform/macos/pointer_speed.cpp
    CASES
        own_speed_returns
        change_by_the_player_stays
        killed_game_is_undone
        two_games_share_the_speed
        restart_of_the_system_forgets
        nothing_changes_without_a_record
)
target_include_directories(toolscreen_macos_pointer_speed_tests PRIVATE
    ${TOOLSCREEN_GENERATED_DIR}
    ${nlohmann_json_SOURCE_DIR}/single_include
)
target_link_libraries(toolscreen_macos_pointer_speed_tests PRIVATE Toolscreen::glew toolscreen_imgui "-framework CoreFoundation" "-framework IOKit")
