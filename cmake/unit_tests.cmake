add_executable(toolscreen_interactive_create_tests
    tests/interactive_mirror_create_tests.cpp
    src/features/interactive_mirror_create.cpp
)

target_include_directories(toolscreen_interactive_create_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(toolscreen_interactive_create_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_interactive_create_tests PRIVATE
        /W3
        /MP
        /EHsc
    )
endif()

toolscreen_configure_target_outputs(toolscreen_interactive_create_tests)
toolscreen_enable_release_symbols(toolscreen_interactive_create_tests)

set(TOOLSCREEN_INTERACTIVE_CREATE_TEST_CASES
    unscaled_viewport_maps_one_to_one
    scaled_viewport_divides_by_scale
    viewport_offset_subtracted_from_capture
    source_in_letterbox_gives_negative_input
    dest_rect_keeps_aspect_and_centers
    relative_to_screen_sets_fraction_and_anchor
    fixed_pixels_use_viewport_anchor
    tiny_source_clamped_to_min
    huge_dest_scale_clamped
    extreme_coordinates_saturate_without_overflow
)

foreach(test_case IN LISTS TOOLSCREEN_INTERACTIVE_CREATE_TEST_CASES)
    add_test(
        NAME toolscreen_interactive_create_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_interactive_create_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_background_fit_layout_tests
    tests/background_fit_layout_tests.cpp
    src/render/background_fit_layout.cpp
)

target_include_directories(toolscreen_background_fit_layout_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(toolscreen_background_fit_layout_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_background_fit_layout_tests PRIVATE
        /W3
        /MP
        /EHsc
    )
endif()

toolscreen_configure_target_outputs(toolscreen_background_fit_layout_tests)
toolscreen_enable_release_symbols(toolscreen_background_fit_layout_tests)

set(TOOLSCREEN_BACKGROUND_FIT_TEST_CASES
    parse_normalizes_case_and_unknown
    to_string_round_trips
    backdrop_only_for_visible_modes
    stretch_fills_whole_area
    fit_letterboxes_and_centers
    fill_covers_and_crops
    center_uses_native_size_by_default
    center_scale_adjusts_size
    degenerate_dims_fall_back_to_area
    tile_grid_covers_area_centered
    tile_spacing_reduces_count
    tile_degenerate_and_capped
)

foreach(test_case IN LISTS TOOLSCREEN_BACKGROUND_FIT_TEST_CASES)
    add_test(
        NAME toolscreen_background_fit_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_background_fit_layout_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_mirror_content_scan_tests
    tests/mirror_content_scan_tests.cpp
)

target_include_directories(toolscreen_mirror_content_scan_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(toolscreen_mirror_content_scan_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_mirror_content_scan_tests PRIVATE
        /W3
        /MP
        /EHsc
    )
endif()

toolscreen_configure_target_outputs(toolscreen_mirror_content_scan_tests)
toolscreen_enable_release_symbols(toolscreen_mirror_content_scan_tests)

set(TOOLSCREEN_MIRROR_CONTENT_SCAN_TEST_CASES
    empty_and_transparent_have_no_content
    single_alpha_pixel_found_at_block_boundaries
    only_alpha_counts_within_requested_pixels
)

foreach(test_case IN LISTS TOOLSCREEN_MIRROR_CONTENT_SCAN_TEST_CASES)
    add_test(
        NAME toolscreen_mirror_content_scan_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_mirror_content_scan_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_game_state_source_tests
    tests/game_state_source_tests.cpp
    src/features/game_state_source.cpp
)

target_include_directories(toolscreen_game_state_source_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${nlohmann_json_SOURCE_DIR}/single_include
)

target_compile_definitions(toolscreen_game_state_source_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_game_state_source_tests PRIVATE
        /W3
        /MP
        /EHsc
    )
endif()

toolscreen_configure_target_outputs(toolscreen_game_state_source_tests)
toolscreen_enable_release_symbols(toolscreen_game_state_source_tests)

set(TOOLSCREEN_GAME_STATE_SOURCE_TEST_CASES
    stateoutput_normalizes_unpaused
    stateoutput_normalizes_paused_and_gamescreen
    stateoutput_generating_strips_suffix
    stateoutput_passes_through_canonical
    stateoutput_trims_whitespace
    stateoutput_unknown_returns_nullopt
    hermes_inworld_grabbed_when_no_screen
    hermes_inworld_free_when_screen
    hermes_title_when_no_world
    hermes_loading_screen_generating
    hermes_modern_loading_screen
    hermes_seedqueue_wall
    hermes_invalid_json_nullopt
    select_prefers_hermes
    select_falls_back_to_stateoutput
    select_none
    alive_fresh_same_pid_true
    alive_wrong_pid_false
    alive_stale_heartbeat_false
    alive_future_skew_within_threshold_true
    alive_corrupt_heartbeat_false
    alive_negative_current_time_false
    state_file_from_this_run
)

foreach(test_case IN LISTS TOOLSCREEN_GAME_STATE_SOURCE_TEST_CASES)
    add_test(
        NAME toolscreen_game_state_source_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_game_state_source_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_expression_parser_tests
    tests/expression_parser_tests.cpp
    src/common/expression_parser.cpp
    src/common/number_text.cpp
)

target_include_directories(toolscreen_expression_parser_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(toolscreen_expression_parser_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_expression_parser_tests PRIVATE /W3 /MP /EHsc)
endif()

toolscreen_configure_target_outputs(toolscreen_expression_parser_tests)
toolscreen_enable_release_symbols(toolscreen_expression_parser_tests)

set(TOOLSCREEN_EXPRESSION_PARSER_TEST_CASES
    arithmetic_and_variables
    malformed_numbers_do_not_throw
    non_finite_and_integer_overflow_use_fallback
    numbers_use_a_dot_in_every_locale
)

foreach(test_case IN LISTS TOOLSCREEN_EXPRESSION_PARSER_TEST_CASES)
    add_test(
        NAME toolscreen_expression_parser_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_expression_parser_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_cursor_decoder_tests
    tests/cursor_file_decoder_tests.cpp
    src/common/cursor_file_decoder.cpp
    src/common/stb_image.cpp
)
target_include_directories(toolscreen_cursor_decoder_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(toolscreen_cursor_decoder_tests PRIVATE NOMINMAX UNICODE _UNICODE)
if(MSVC)
    target_compile_options(toolscreen_cursor_decoder_tests PRIVATE /W3 /MP /EHsc)
endif()
toolscreen_configure_target_outputs(toolscreen_cursor_decoder_tests)
toolscreen_enable_release_symbols(toolscreen_cursor_decoder_tests)

set(TOOLSCREEN_CURSOR_DECODER_TEST_CASES
    monochrome_masks
    color_formats
    alpha_wins_over_the_mask
    png_images
    best_size_is_picked
    broken_files_are_refused
)

foreach(test_case IN LISTS TOOLSCREEN_CURSOR_DECODER_TEST_CASES)
    add_test(
        NAME toolscreen_cursor_decoder_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_cursor_decoder_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_base64_tests tests/base64_tests.cpp)
target_include_directories(toolscreen_base64_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/liblogger)
if(MSVC)
    target_compile_options(toolscreen_base64_tests PRIVATE /W3 /MP /EHsc)
endif()
toolscreen_configure_target_outputs(toolscreen_base64_tests)
toolscreen_enable_release_symbols(toolscreen_base64_tests)

foreach(test_case IN ITEMS round_trips_text_and_binary rejects_invalid_input_safely)
    add_test(
        NAME toolscreen_base64_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_base64_tests> --run ${test_case}
    )
endforeach()

add_executable(toolscreen_glsl_legacy_tests
    tests/glsl_legacy_tests.cpp
    src/platform/macos/glsl_legacy.cpp
)

target_include_directories(toolscreen_glsl_legacy_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/tests
)

target_compile_definitions(toolscreen_glsl_legacy_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
    TOOLSCREEN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(toolscreen_glsl_legacy_tests PRIVATE Toolscreen::glew)
if(WIN32)
    target_link_libraries(toolscreen_glsl_legacy_tests PRIVATE opengl32 gdi32 user32)
endif()

if(MSVC)
    target_compile_options(toolscreen_glsl_legacy_tests PRIVATE /W3 /MP /EHsc)
endif()

toolscreen_configure_target_outputs(toolscreen_glsl_legacy_tests)
toolscreen_enable_release_symbols(toolscreen_glsl_legacy_tests)

set(TOOLSCREEN_GLSL_LEGACY_TEST_CASES
    version_line_becomes_120
    vertex_inputs_become_bound_attributes
    only_global_qualifiers_change
    fragment_output_becomes_frag_color
    texture_calls_are_renamed
    comments_and_lines_are_kept
    unsupported_source_is_left_to_the_compiler
    all_shaders_stay_within_glsl_120
)
if(WIN32)
    list(APPEND TOOLSCREEN_GLSL_LEGACY_TEST_CASES all_shaders_compile_as_glsl_120 all_shaders_compile_in_core_profile)
endif()

foreach(test_case IN LISTS TOOLSCREEN_GLSL_LEGACY_TEST_CASES)
    add_test(
        NAME toolscreen_glsl_legacy_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_glsl_legacy_tests> --run ${test_case}
    )
    set_tests_properties(toolscreen_glsl_legacy_${test_case} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

add_executable(toolscreen_input_tests
    tests/input_tests.cpp
    src/common/profiler.cpp
    src/input/gui_input_routing.cpp
    src/input/hotkey_match.cpp
    src/input/hotkeys.cpp
    src/input/input_pipeline.cpp
    src/input/key_repeat_timing.cpp
    src/input/key_rules.cpp
    src/input/mouse_mapping.cpp
    src/input/mouse_sensitivity.cpp
    src/input/rebinds.cpp
    src/window/mode_resize.cpp
)

target_include_directories(toolscreen_input_tests PRIVATE
    ${TOOLSCREEN_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${nlohmann_json_SOURCE_DIR}/single_include
)

target_compile_definitions(toolscreen_input_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

target_link_libraries(toolscreen_input_tests PRIVATE Toolscreen::glew toolscreen_imgui)

if(MSVC)
    target_compile_options(toolscreen_input_tests PRIVATE /W3 /MP /EHsc)
endif()

toolscreen_configure_target_outputs(toolscreen_input_tests)
toolscreen_enable_release_symbols(toolscreen_input_tests)

set(TOOLSCREEN_INPUT_TEST_CASES
    unbound_input_reaches_the_game
    rebound_key_sends_the_other_key
    rebind_output_kinds
    modifier_outputs_are_counted
    mouse_output_keeps_its_route
    rebound_text
    switching_rebinds_on_releases_held_keys
    marked_keys_pass_through
    lost_focus_releases_outputs
    hotkey_press_repeat_and_release_stay_together
    longest_hotkey_wins
    release_and_hold_hotkeys
    hotkey_through_a_rebind
    sensitivity_hotkey
    only_used_keys_need_their_repeats
    settings_take_the_input
    drawing_thread_closes_the_settings
    overlay_toggles
    focused_overlay_takes_the_input
    modifier_sides
    mouse_points_follow_the_mode
    key_repeat_timings
)

foreach(test_case IN LISTS TOOLSCREEN_INPUT_TEST_CASES)
    add_test(
        NAME toolscreen_input_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_input_tests> --run ${test_case}
    )
endforeach()

if(WIN32)
    # The part of the macOS input code that needs no Cocoa.
    function(toolscreen_add_macos_test target_name)
        cmake_parse_arguments(PARSE_ARGV 1 test "" "" "SOURCES;CASES")
        add_executable(${target_name} ${test_SOURCES})
        target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
        target_compile_definitions(${target_name} PRIVATE NOMINMAX UNICODE _UNICODE)
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /W3 /MP /EHsc "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/clang_atomics_for_msvc.h")
        endif()
        toolscreen_configure_target_outputs(${target_name})
        toolscreen_enable_release_symbols(${target_name})
        foreach(test_case IN LISTS test_CASES)
            add_test(NAME ${target_name}_${test_case} COMMAND ${target_name} --run ${test_case})
        endforeach()
    endfunction()

    include(tests/macos/input_tests.cmake)
endif()

find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME toolscreen_shared_code_check
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_shared_code.py
    )
else()
    message(STATUS "Python 3.8 was not found; toolscreen_shared_code_check is left out.")
endif()
