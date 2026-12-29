# For scripts/macos/check_game.py, which plays a real game: one clicks and types, the other lets the game run without a GPU.
add_executable(toolscreen_game_driver tests/macos/game_driver.mm)
target_link_libraries(toolscreen_game_driver PRIVATE toolscreen_macos_options "-framework AppKit" "-framework ApplicationServices" "-framework IOSurface")
toolscreen_configure_target_outputs(toolscreen_game_driver)

toolscreen_add_macos_test_library(software_opengl tests/macos/software_opengl.mm)
target_link_libraries(software_opengl PRIVATE "-framework AppKit")
