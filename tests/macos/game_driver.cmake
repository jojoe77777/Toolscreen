# Clicks and types into a real game for scripts/macos/check_game.py.
add_executable(toolscreen_game_driver tests/macos/game_driver.mm)
target_link_libraries(toolscreen_game_driver PRIVATE toolscreen_macos_options "-framework AppKit" "-framework ApplicationServices")
toolscreen_configure_target_outputs(toolscreen_game_driver)
