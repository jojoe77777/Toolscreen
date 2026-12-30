# The macOS build. The root CMakeLists.txt includes it. ./build-macos.sh runs all of it, including the package.

# The oldest system with the C++ library functions behind std::jthread, and the first one for Apple Silicon.
set(TOOLSCREEN_MACOS_MINIMUM 11.0)
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS TOOLSCREEN_MACOS_MINIMUM)
    message(FATAL_ERROR
        "Set CMAKE_OSX_DEPLOYMENT_TARGET to ${TOOLSCREEN_MACOS_MINIMUM} or newer. build-macos.sh and the macos-* presets do that.")
endif()

set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_EXTENSIONS OFF)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(CheckCXXSourceCompiles)
check_cxx_source_compiles("
#include <format>
#include <thread>
int main() {
    std::jthread thread([](std::stop_token) {});
    return static_cast<int>(sizeof(std::format_context));
}" TOOLSCREEN_HAS_CXX20_LIBRARY)
if(NOT TOOLSCREEN_HAS_CXX20_LIBRARY)
    message(FATAL_ERROR "This C++ library has no std::jthread or no std::format. Install Xcode 26 or newer.")
endif()

include(cmake/common.cmake)

# For every C++ and Objective-C++ target.
add_library(toolscreen_macos_options INTERFACE)
target_compile_options(toolscreen_macos_options INTERFACE
    -Wall
    -Wno-unknown-pragmas
    # A function that the oldest system lacks needs a check with @available.
    -Werror=unguarded-availability
    -Werror=unguarded-availability-new
    # ImGui takes translated texts as format strings.
    -Wno-format-security
    # The game's threads still run while the process ends.
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fno-c++-static-destructors>
    # The shared code was written with a compiler that does not optimise on aliasing rules.
    -fno-strict-aliasing
    # On arm64 the compiler fuses multiplications and additions otherwise, and layouts would differ from Windows by a pixel.
    -ffp-contract=off
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
    # dsymutil needs it for the symbols of a release.
    -g
)
target_compile_definitions(toolscreen_macos_options INTERFACE
    CMAKE_BUILD
    GL_SILENCE_DEPRECATION
)

# std::format for systems before macOS 13.3
add_library(toolscreen_number_text STATIC src/platform/macos/compat/number_text.cpp)
target_compile_options(toolscreen_macos_options INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/compat/number_text.h>"
)
target_link_libraries(toolscreen_number_text PRIVATE toolscreen_macos_options)
target_link_libraries(toolscreen_macos_options INTERFACE $<LINK_ONLY:toolscreen_number_text>)

target_compile_definitions(toolscreen_glew PUBLIC GLEW_NO_GLU)
target_compile_options(toolscreen_glew PRIVATE -Wno-deprecated-declarations)
target_link_libraries(toolscreen_glew PUBLIC "-framework OpenGL")

add_library(toolscreen_imgui STATIC
    ${TOOLSCREEN_IMGUI_CORE_SOURCES}
    ${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)
target_include_directories(toolscreen_imgui PUBLIC ${TOOLSCREEN_IMGUI_INCLUDE_DIRS})
target_compile_definitions(toolscreen_imgui PUBLIC
    IMGUI_IMPL_VULKAN_NO_PROTOTYPES
    # OpenGL 2.1 cannot draw with a vertex offset, so 16-bit indices would limit the size of a window.
    "ImDrawIdx=unsigned int"
)
# The backend uses GLEW's pointers. The OpenGL 2.1 context of Minecraft 1.16 needs the replacements that gl_platform.cpp puts there.
set_source_files_properties(${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp PROPERTIES
    COMPILE_DEFINITIONS IMGUI_IMPL_OPENGL_LOADER_CUSTOM
    COMPILE_OPTIONS "-include;GL/glew.h"
)
target_compile_options(toolscreen_imgui PRIVATE -w)
target_link_libraries(toolscreen_imgui PUBLIC Toolscreen::glew PRIVATE toolscreen_macos_options)

toolscreen_glob_modules(TOOLSCREEN_SOURCES TOOLSCREEN_HEADERS
    ${TOOLSCREEN_SHARED_MODULE_DIRS}
    platform/macos
)
file(GLOB TOOLSCREEN_OBJCXX_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/*.mm"
)
set(TOOLSCREEN_ENTRY_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/entry.mm")
list(REMOVE_ITEM TOOLSCREEN_OBJCXX_SOURCES "${TOOLSCREEN_ENTRY_SOURCE}")

include(cmake/macos/embed_resources.cmake)

# Everything but the entry point, for Toolscreen and for tests that need more than a few files. An object library, because the
# hooks register themselves while the program loads, and the linker would leave such files out of a static library.
add_library(toolscreen_objects OBJECT
    ${TOOLSCREEN_SOURCES}
    ${TOOLSCREEN_HEADERS}
    ${TOOLSCREEN_OBJCXX_SOURCES}
    ${TOOLSCREEN_EMBEDDED_RESOURCES_ASM}
    ${TOOLSCREEN_GENERATED_VERSION_HEADER}
)
target_include_directories(toolscreen_objects PUBLIC
    ${TOOLSCREEN_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${nlohmann_json_SOURCE_DIR}/single_include
    ${cpp_httplib_SOURCE_DIR}
    ${vulkan_headers_SOURCE_DIR}/include
)
target_link_libraries(toolscreen_objects PUBLIC
    toolscreen_macos_options
    Toolscreen::glew
    toolscreen_imgui
    "-framework AppKit"
    "-framework ApplicationServices"
    "-framework AVFoundation"
    "-framework Carbon"
    "-framework CoreFoundation"
    "-framework CoreGraphics"
    "-framework CoreMedia"
    "-framework CoreMediaIO"
    "-framework CoreServices"
    "-framework CoreText"
    "-framework CoreVideo"
    "-framework Foundation"
    "-framework ImageIO"
    "-framework IOKit"
    "-framework IOSurface"
    "-framework Metal"
    "-framework OpenGL"
    "-framework QuartzCore"
    "-weak_framework ScreenCaptureKit"
    "-framework UniformTypeIdentifiers"
    "-framework WebKit"
)

add_library(${PROJECT_NAME} SHARED "${TOOLSCREEN_ENTRY_SOURCE}")
target_link_libraries(${PROJECT_NAME} PRIVATE toolscreen_objects)
set(TOOLSCREEN_MACOS_EXPORTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos/exports.txt")
target_link_options(${PROJECT_NAME} PRIVATE
    "LINKER:-exported_symbols_list,${TOOLSCREEN_MACOS_EXPORTS}"
    LINKER:-dead_strip
    # Leaves out the frameworks above that nothing uses.
    LINKER:-dead_strip_dylibs
)
set_target_properties(${PROJECT_NAME} PROPERTIES
    PREFIX ""
    SUFFIX ".dylib"
    MACOSX_RPATH ON
    LINK_DEPENDS "${TOOLSCREEN_MACOS_EXPORTS}"
)
toolscreen_configure_target_outputs(${PROJECT_NAME})

# For the database of Modrinth App. The SQLite of older systems cannot read its binary JSON.
FetchContent_Declare(
    sqlite
    URL https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip
    URL_HASH SHA3_256=628a44cfe82c66aed1ccbbe85a562d2e33ebe64b3288981ed76285612227934e
)
FetchContent_GetProperties(sqlite)
if(NOT sqlite_POPULATED)
    FetchContent_Populate(sqlite)
endif()
add_library(toolscreen_sqlite STATIC "${sqlite_SOURCE_DIR}/sqlite3.c")
target_include_directories(toolscreen_sqlite SYSTEM PUBLIC "${sqlite_SOURCE_DIR}")
target_compile_definitions(toolscreen_sqlite PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION)

# The installer. build-macos.sh puts install.sh, the libraries, the fonts and the icon into it.
file(GLOB TOOLSCREEN_APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/app/*.mm")
add_executable(toolscreen_app MACOSX_BUNDLE ${TOOLSCREEN_APP_SOURCES})
# The installer has no need for speed.
target_compile_options(toolscreen_app PRIVATE $<$<CONFIG:Release>:-Os>)
target_compile_options(toolscreen_sqlite PRIVATE $<$<CONFIG:Release>:-Os>)
target_link_libraries(toolscreen_app PRIVATE toolscreen_macos_options toolscreen_sqlite "-framework AppKit" "-framework CoreText" "-framework Foundation" "-framework Security")
set_target_properties(toolscreen_app PROPERTIES
    OUTPUT_NAME Toolscreen
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/app/Info.plist.in"
)
toolscreen_configure_target_outputs(toolscreen_app)

enable_testing()
# The tests that Windows has too
link_libraries(toolscreen_macos_options)
include(cmake/unit_tests.cmake)

# toolscreen_add_macos_test(<target> SOURCES <files>... CASES <names>...)
# A test program with the arguments --list and --run <case>, and one test for each case. Link what it needs afterwards. A test
# that needs most of Toolscreen links toolscreen_objects.
function(toolscreen_add_macos_test target_name)
    cmake_parse_arguments(PARSE_ARGV 1 test "" "" "SOURCES;CASES")
    if(test_UNPARSED_ARGUMENTS OR NOT test_SOURCES OR NOT test_CASES)
        message(FATAL_ERROR "toolscreen_add_macos_test(${target_name}) needs SOURCES and CASES.")
    endif()
    add_executable(${target_name} ${test_SOURCES})
    target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(${target_name} PRIVATE toolscreen_macos_options)
    toolscreen_configure_target_outputs(${target_name})
    foreach(test_case IN LISTS test_CASES)
        add_test(NAME ${target_name}_${test_case} COMMAND ${target_name} --run ${test_case})
    endforeach()
endfunction()

# toolscreen_add_macos_test_library(<target> <files>...)
# <target>.dylib next to the test programs, for a test that loads it. Exports only what the source marks as visible.
function(toolscreen_add_macos_test_library target_name)
    add_library(${target_name} SHARED ${ARGN})
    target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(${target_name} PRIVATE toolscreen_macos_options)
    set_target_properties(${target_name} PROPERTIES PREFIX "" SUFFIX ".dylib")
    toolscreen_configure_target_outputs(${target_name})
endfunction()

file(GLOB TOOLSCREEN_MACOS_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/macos/*.cmake")
foreach(macos_test IN LISTS TOOLSCREEN_MACOS_TESTS)
    include("${macos_test}")
endforeach()
