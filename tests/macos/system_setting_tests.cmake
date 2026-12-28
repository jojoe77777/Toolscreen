toolscreen_add_macos_test(toolscreen_macos_system_setting_tests
    SOURCES
        tests/macos/system_setting_tests.cpp
        src/platform/macos/system_setting.cpp
    CASES
        own_values_return
        only_wanted_values_change
        change_by_the_player_stays
        failure_loses_nothing
        killed_game_is_undone
        two_games_share_a_setting
        restart_of_the_system_forgets
        nothing_changes_without_a_record
)
target_link_libraries(toolscreen_macos_system_setting_tests PRIVATE "-framework CoreFoundation" "-framework IOKit")
