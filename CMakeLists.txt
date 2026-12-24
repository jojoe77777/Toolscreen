cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()

if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/ToolscreenVersion.cmake")
set(TOOLSCREEN_VERSION "${TOOLSCREEN_VERSION_MAJOR}.${TOOLSCREEN_VERSION_MINOR}.${TOOLSCREEN_VERSION_PATCH}")

set(TOOLSCREEN_PROJECT_NAME "Toolscreen")
set(TOOLSCREEN_COMPANY_NAME "jojoe77777")
set(TOOLSCREEN_COPYRIGHT "Copyright (c) 2026 jojoe77777")
set(TOOLSCREEN_DLL_FILE_DESCRIPTION "Toolscreen hook DLL")
set(TOOLSCREEN_LIBLOGGER_FILE_DESCRIPTION "LibLogger")
set(TOOLSCREEN_INSTALLER_FILE_DESCRIPTION "Toolscreen installer")
set(TOOLSCREEN_DOWNLOADER_FILE_DESCRIPTION "Toolscreen downloader")

project(Toolscreen VERSION ${TOOLSCREEN_VERSION} LANGUAGES C CXX RC)

include(CTest)

set(TOOLSCREEN_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(TOOLSCREEN_GENERATED_VERSION_HEADER "${TOOLSCREEN_GENERATED_DIR}/version.h")
file(MAKE_DIRECTORY "${TOOLSCREEN_GENERATED_DIR}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cmake")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common/version.h.in"
    "${TOOLSCREEN_GENERATED_VERSION_HEADER}"
    @ONLY
)

if(NOT WIN32)
    message(FATAL_ERROR "Toolscreen only supports Windows builds.")
endif()

option(TOOLSCREEN_ENABLE_JAR_PACKAGING "Enable the EasyInjectBundled jar packaging target." ON)
option(TOOLSCREEN_ENABLE_EXE_PACKAGING "Enable the EasyInjectBundled EXE packaging targets." ON)
option(TOOLSCREEN_BUILD_DOWNLOADER_ARTIFACTS "Build the downloader jar and downloader EXE artifacts." ON)
option(TOOLSCREEN_ENABLE_NINJABRAIN_API_MANUAL_TESTS "Enable the manual-only Ninjabrain API integration test target." OFF)
option(TOOLSCREEN_USE_SCCACHE_FRIENDLY_DEBUG_INFO "Use /Z7 instead of /Zi for MSVC release-style builds so compiler launcher caches can hit." OFF)
option(TOOLSCREEN_STAGE_LIBLOGGER_PDB "Stage the liblogger PDB into the build output directory." ON)
set(TOOLSCREEN_TARGET_ARCH "" CACHE STRING "Target architecture (x64 or arm64); normally detected from the compiler")
set(TOOLSCREEN_PACKAGING_DLL_PATH "" CACHE FILEPATH "Optional override DLL path used for jar and EXE packaging inputs")
set(TOOLSCREEN_PACKAGING_LIBLOGGER_PATH "" CACHE FILEPATH "Optional override liblogger DLL path used for jar and EXE packaging inputs")
set(TOOLSCREEN_PACKAGING_X64_DLL_PATH "" CACHE FILEPATH "x64 Toolscreen DLL to embed in universal installers")
set(TOOLSCREEN_PACKAGING_ARM64_DLL_PATH "" CACHE FILEPATH "ARM64 Toolscreen DLL to embed in universal installers")
set(TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH "" CACHE FILEPATH "x64 liblogger DLL to embed in universal installers")
set(TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH "" CACHE FILEPATH "ARM64 liblogger DLL to embed in universal installers")
set(TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH "" CACHE FILEPATH "Path to the signed prebuilt liblogger DLL to stage into build outputs")
set(TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH "" CACHE FILEPATH "Path to the matching prebuilt liblogger PDB to stage into build outputs")
option(TOOLSCREEN_BUILD_LIBLOGGER_FROM_SOURCE "Build liblogger locally instead of using a prebuilt signed artifact" OFF)

if(NOT TOOLSCREEN_TARGET_ARCH)
    if(CMAKE_GENERATOR_PLATFORM)
        set(TOOLSCREEN_TARGET_ARCH "${CMAKE_GENERATOR_PLATFORM}")
    elseif(MSVC_CXX_ARCHITECTURE_ID)
        set(TOOLSCREEN_TARGET_ARCH "${MSVC_CXX_ARCHITECTURE_ID}")
    else()
        set(TOOLSCREEN_TARGET_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
endif()

string(TOLOWER "${TOOLSCREEN_TARGET_ARCH}" TOOLSCREEN_TARGET_ARCH)
if(TOOLSCREEN_TARGET_ARCH MATCHES "^(arm64|aarch64)$")
    set(TOOLSCREEN_TARGET_ARCH "arm64")
elseif(TOOLSCREEN_TARGET_ARCH MATCHES "^(x64|amd64|x86_64)$")
    set(TOOLSCREEN_TARGET_ARCH "x64")
else()
    message(FATAL_ERROR "Unsupported Toolscreen target architecture '${TOOLSCREEN_TARGET_ARCH}'. Supported architectures are x64 and arm64.")
endif()
set(TOOLSCREEN_TARGET_ARCH "${TOOLSCREEN_TARGET_ARCH}" CACHE STRING "Target architecture (x64 or arm64); normally detected from the compiler" FORCE)
message(STATUS "Toolscreen target architecture: ${TOOLSCREEN_TARGET_ARCH}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(TOOLSCREEN_ARTIFACT_ROOT "${CMAKE_BINARY_DIR}/bin")

function(toolscreen_configure_target_outputs target_name)
    foreach(config Debug Release RelWithDebInfo MinSizeRel)
        string(TOUPPER "${config}" config_upper)
        set_target_properties(${target_name} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${TOOLSCREEN_ARTIFACT_ROOT}/${config}"
            LIBRARY_OUTPUT_DIRECTORY_${config_upper} "${TOOLSCREEN_ARTIFACT_ROOT}/${config}"
            ARCHIVE_OUTPUT_DIRECTORY_${config_upper} "${CMAKE_BINARY_DIR}/lib/${config}"
            PDB_OUTPUT_DIRECTORY_${config_upper} "${TOOLSCREEN_ARTIFACT_ROOT}/${config}"
            COMPILE_PDB_OUTPUT_DIRECTORY_${config_upper} "${CMAKE_BINARY_DIR}/obj/${config}/${target_name}"
        )
    endforeach()
endfunction()

function(toolscreen_enable_release_symbols target_name)
    if(MSVC)
        set(toolscreen_release_debug_info_flag "/Zi")
        if(TOOLSCREEN_USE_SCCACHE_FRIENDLY_DEBUG_INFO)
            set(toolscreen_release_debug_info_flag "/Z7")
        endif()

        target_compile_options(${target_name} PRIVATE
            $<$<CONFIG:Release>:${toolscreen_release_debug_info_flag}>
            $<$<CONFIG:MinSizeRel>:${toolscreen_release_debug_info_flag}>
        )

        if(TARGET ${target_name} AND NOT "${target_name}" MATCHES "_minhook$|_glew$|_imgui$")
            target_link_options(${target_name} PRIVATE
                $<$<CONFIG:Release>:/DEBUG:FULL>
                $<$<CONFIG:MinSizeRel>:/DEBUG:FULL>
            )
        endif()
    endif()
endfunction()

function(toolscreen_set_brand_version branding_file version_string)
    file(READ "${branding_file}" toolscreen_branding_contents)
    string(REPLACE "\r\n" "\n" toolscreen_branding_contents "${toolscreen_branding_contents}")

    if(toolscreen_branding_contents MATCHES "(^|\n)brand\\.version=")
        string(REGEX REPLACE "(^|\n)brand\\.version=[^\n]*" "\\1brand.version=${version_string}"
            toolscreen_branding_contents "${toolscreen_branding_contents}")
    else()
        string(APPEND toolscreen_branding_contents "\nbrand.version=${version_string}\n")
    endif()

    file(WRITE "${branding_file}" "${toolscreen_branding_contents}")
endfunction()

function(toolscreen_write_text_file_if_different file_path content)
    set(toolscreen_should_write TRUE)

    if(EXISTS "${file_path}")
        file(READ "${file_path}" toolscreen_existing_content)
        if(toolscreen_existing_content STREQUAL content)
            set(toolscreen_should_write FALSE)
        endif()
    endif()

    if(toolscreen_should_write)
        file(WRITE "${file_path}" "${content}")
    endif()
endfunction()

if(MSVC)
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} /O2 /Ob2 /GL")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /O2 /Ob2 /GL")
    set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /LTCG")
endif()

include(FetchContent)

FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/m417z/minhook-detours
    GIT_TAG v1.0.6
)

FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
    FetchContent_Populate(minhook)

    add_library(toolscreen_minhook STATIC
        ${minhook_SOURCE_DIR}/src/MinHook.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Disassembler.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/InlineHook.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Instruction.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Memory.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Thread.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Trampoline.c
        ${minhook_SOURCE_DIR}/src/SlimDetours/Transaction.c
    )

    target_include_directories(toolscreen_minhook PUBLIC
        ${minhook_SOURCE_DIR}/src
        ${minhook_SOURCE_DIR}/src/phnt
    )

    set_target_properties(toolscreen_minhook PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

    toolscreen_enable_release_symbols(toolscreen_minhook)

add_library(Toolscreen::minhook ALIAS toolscreen_minhook)

FetchContent_Declare(
    glew
    URL https://github.com/nigels-com/glew/releases/download/glew-2.2.0/glew-2.2.0.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui
    GIT_TAG v1.92.6
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    cpp_httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib
    GIT_TAG v0.40.0
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    webview2_sdk
    URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.3650.58
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# Header-only. The DLL resolves every Vulkan entry point at runtime, so this
# does not introduce a Vulkan SDK or vulkan-1.dll runtime dependency.
FetchContent_Declare(
    vulkan_headers
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG v1.4.350
    GIT_SHALLOW TRUE
)

FetchContent_GetProperties(glew)
if(NOT glew_POPULATED)
    FetchContent_Populate(glew)

    add_library(toolscreen_glew STATIC
        ${glew_SOURCE_DIR}/src/glew.c
    )

    target_include_directories(toolscreen_glew PUBLIC ${glew_SOURCE_DIR}/include)
    target_compile_definitions(toolscreen_glew PUBLIC GLEW_STATIC)

    set_target_properties(toolscreen_glew PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        OUTPUT_NAME "libglew32"
    )
endif()

    toolscreen_enable_release_symbols(toolscreen_glew)

add_library(Toolscreen::glew ALIAS toolscreen_glew)

FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

FetchContent_GetProperties(nlohmann_json)
if(NOT nlohmann_json_POPULATED)
    FetchContent_Populate(nlohmann_json)
endif()

FetchContent_GetProperties(cpp_httplib)
if(NOT cpp_httplib_POPULATED)
    FetchContent_Populate(cpp_httplib)
endif()

FetchContent_GetProperties(webview2_sdk)
if(NOT webview2_sdk_POPULATED)
    FetchContent_Populate(webview2_sdk)
endif()

FetchContent_GetProperties(vulkan_headers)
if(NOT vulkan_headers_POPULATED)
    FetchContent_Populate(vulkan_headers)
endif()

set(TOOLSCREEN_WEBVIEW2_NATIVE_DIR "${webview2_sdk_SOURCE_DIR}/build/native")
set(TOOLSCREEN_WEBVIEW2_INCLUDE_DIR "${TOOLSCREEN_WEBVIEW2_NATIVE_DIR}/include")
set(TOOLSCREEN_WEBVIEW2_ARCH_DIR "${TOOLSCREEN_TARGET_ARCH}")
set(TOOLSCREEN_WEBVIEW2_LOADER_STATIC_LIB "${TOOLSCREEN_WEBVIEW2_NATIVE_DIR}/${TOOLSCREEN_WEBVIEW2_ARCH_DIR}/WebView2LoaderStatic.lib")

if(NOT EXISTS "${TOOLSCREEN_WEBVIEW2_INCLUDE_DIR}/WebView2.h")
    message(FATAL_ERROR "WebView2 SDK headers were not found at ${TOOLSCREEN_WEBVIEW2_INCLUDE_DIR}")
endif()

if(NOT EXISTS "${TOOLSCREEN_WEBVIEW2_LOADER_STATIC_LIB}")
    message(FATAL_ERROR "WebView2LoaderStatic.lib was not found at ${TOOLSCREEN_WEBVIEW2_LOADER_STATIC_LIB}")
endif()

set(TOOLSCREEN_IMGUI_DIR "${imgui_SOURCE_DIR}")

add_library(toolscreen_imgui STATIC
    ${TOOLSCREEN_IMGUI_DIR}/imgui.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_draw.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_tables.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_widgets.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_demo.cpp
    ${TOOLSCREEN_IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
    ${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
    ${TOOLSCREEN_IMGUI_DIR}/backends/imgui_impl_win32.cpp
)

target_include_directories(toolscreen_imgui PUBLIC
    ${TOOLSCREEN_IMGUI_DIR}
    ${TOOLSCREEN_IMGUI_DIR}/backends
    ${TOOLSCREEN_IMGUI_DIR}/misc/cpp
    ${vulkan_headers_SOURCE_DIR}/include
)

target_compile_definitions(toolscreen_imgui PUBLIC
    IMGUI_IMPL_OPENGL_LOADER_GLEW
    IMGUI_IMPL_VULKAN_NO_PROTOTYPES
)

target_link_libraries(toolscreen_imgui PUBLIC
    Toolscreen::glew
    dwmapi
    gdi32
    imm32
    opengl32
)

set_target_properties(toolscreen_imgui PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

toolscreen_enable_release_symbols(toolscreen_imgui)

find_package(OpenGL REQUIRED)

set(TOOLSCREEN_MODULE_DIRS
    bootstrap
    common
    config
    features
    gui
    gui/tabs
    hooks
    platform
    render
    render/vulkan
    render/vulkan/layer
    runtime
    testing
    third_party
)

set(TOOLSCREEN_SOURCES)
set(TOOLSCREEN_HEADERS)

foreach(module_dir IN LISTS TOOLSCREEN_MODULE_DIRS)
    file(GLOB module_sources CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.cpp"
    )
    file(GLOB module_headers CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.inl"
    )

    list(APPEND TOOLSCREEN_SOURCES ${module_sources})
    list(APPEND TOOLSCREEN_HEADERS ${module_headers})
endforeach()

list(REMOVE_DUPLICATES TOOLSCREEN_SOURCES)
list(REMOVE_DUPLICATES TOOLSCREEN_HEADERS)

add_library(${PROJECT_NAME} SHARED
    ${TOOLSCREEN_SOURCES}
    ${TOOLSCREEN_HEADERS}
    ${TOOLSCREEN_GENERATED_VERSION_HEADER}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/resource.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/toolscreen_vulkan_layer.def
)

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/fonts/Monocraft.ttf"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts/Monocraft.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/fonts/Minecraft.ttf"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts/Minecraft.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/fonts/OpenSans-Regular.ttf"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/fonts/OpenSans-Regular.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/VK_LAYER_TOOLSCREEN_obs_redirect.json"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/VK_LAYER_TOOLSCREEN_obs_redirect.json"
    COMMENT "Copying bundled fonts and Vulkan layer manifest to output directory"
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "Source Files" FILES
    ${TOOLSCREEN_SOURCES}
    ${TOOLSCREEN_HEADERS}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/resource.rc
)
source_group("Generated Files" FILES ${TOOLSCREEN_GENERATED_VERSION_HEADER})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${TOOLSCREEN_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${TOOLSCREEN_WEBVIEW2_INCLUDE_DIR}
    ${nlohmann_json_SOURCE_DIR}/single_include
    ${cpp_httplib_SOURCE_DIR}
    ${vulkan_headers_SOURCE_DIR}/include
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    TOOLSCREEN_EXPORTS
    TOOLSCREEN_VULKAN_LAYER_EMBEDDED
    CMAKE_BUILD
    GLEW_STATIC
    NOMINMAX
    UNICODE
    _UNICODE
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    Toolscreen::minhook
    Toolscreen::glew
    toolscreen_imgui
    OpenGL::GL
    "${TOOLSCREEN_WEBVIEW2_LOADER_STATIC_LIB}"
    comdlg32
    dbghelp
    dwmapi
    gdi32
    imm32
    msimg32
    ntdll
    opengl32
    psapi
    shell32
    shlwapi
    user32
    version
    ws2_32
)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3
        /MP
        /EHa
        /bigobj
    )
endif()

toolscreen_configure_target_outputs(${PROJECT_NAME})
toolscreen_enable_release_symbols(${PROJECT_NAME})

set(TOOLSCREEN_LIBLOGGER_BASENAME "liblogger_${TOOLSCREEN_TARGET_ARCH}")
set(TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${TOOLSCREEN_LIBLOGGER_BASENAME}.dll")
set(TOOLSCREEN_LIBLOGGER_ARTIFACT_PDB_PATH "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${TOOLSCREEN_LIBLOGGER_BASENAME}.pdb")
set(TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY "")

set(TOOLSCREEN_DEFAULT_LIBLOGGER_DLL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/prebuilt-liblogger/${TOOLSCREEN_LIBLOGGER_BASENAME}.dll")
if(NOT TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH)
    set(TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH "${TOOLSCREEN_DEFAULT_LIBLOGGER_DLL_PATH}")
endif()

if(NOT TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH)
    set(TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/prebuilt-liblogger/${TOOLSCREEN_LIBLOGGER_BASENAME}.pdb")
endif()

if(TOOLSCREEN_BUILD_LIBLOGGER_FROM_SOURCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/liblogger")
    set(TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY liblogger_windows)
else()
    get_filename_component(TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH "${TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH "${TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(TOOLSCREEN_PREBUILT_LIBLOGGER_DIR "${TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH}" DIRECTORY)

    # A DLL supplied from outside the download folder is staged as it is, not replaced by the released one.
    set(TOOLSCREEN_USE_SUPPLIED_LIBLOGGER ON)
    string(TOLOWER "${TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH}" TOOLSCREEN_LIBLOGGER_PATH_LOWER)
    string(TOLOWER "${TOOLSCREEN_DEFAULT_LIBLOGGER_DLL_PATH}" TOOLSCREEN_DEFAULT_LIBLOGGER_PATH_LOWER)
    if(TOOLSCREEN_LIBLOGGER_PATH_LOWER STREQUAL TOOLSCREEN_DEFAULT_LIBLOGGER_PATH_LOWER)
        set(TOOLSCREEN_USE_SUPPLIED_LIBLOGGER OFF)
    endif()
    get_filename_component(TOOLSCREEN_FETCH_LIBLOGGER_SCRIPT_PATH "${CMAKE_CURRENT_SOURCE_DIR}/scripts/fetch_signed_liblogger.ps1" ABSOLUTE)

    file(GENERATE
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/stage_prebuilt_liblogger_$<CONFIG>.cmake"
            CONTENT "set(SOURCE_DLL \"${TOOLSCREEN_PREBUILT_LIBLOGGER_DLL_PATH}\")\nset(SOURCE_PDB \"${TOOLSCREEN_PREBUILT_LIBLOGGER_PDB_PATH}\")\nset(SOURCE_DIR \"${TOOLSCREEN_PREBUILT_LIBLOGGER_DIR}\")\nset(FETCH_SCRIPT \"${TOOLSCREEN_FETCH_LIBLOGGER_SCRIPT_PATH}\")\nset(DEST_DLL \"${TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH}\")\nset(DEST_PDB \"${TOOLSCREEN_LIBLOGGER_ARTIFACT_PDB_PATH}\")\nset(STAGE_PDB \"${TOOLSCREEN_STAGE_LIBLOGGER_PDB}\")\nset(USE_SUPPLIED_DLL \"${TOOLSCREEN_USE_SUPPLIED_LIBLOGGER}\")\nget_filename_component(DEST_DIR \"\${DEST_DLL}\" DIRECTORY)\nfile(MAKE_DIRECTORY \"\${DEST_DIR}\")\nif(NOT EXISTS \"\${FETCH_SCRIPT}\")\n  message(FATAL_ERROR \"Missing liblogger fetch script at '\${FETCH_SCRIPT}'\")\nendif()\nif(NOT USE_SUPPLIED_DLL OR NOT EXISTS \"\${SOURCE_DLL}\")\n  execute_process(COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File \"\${FETCH_SCRIPT}\" -DestinationDirectory \"\${SOURCE_DIR}\" RESULT_VARIABLE FETCH_RESULT)\n  if(NOT FETCH_RESULT EQUAL 0)\n    if(NOT EXISTS \"\${SOURCE_DLL}\")\n      message(FATAL_ERROR \"Failed to download signed liblogger artifacts into '\${SOURCE_DIR}'\")\n    endif()\n    message(WARNING \"Failed to download signed liblogger artifacts. Using the existing '\${SOURCE_DLL}', which may be out of date.\")\n  endif()\nendif()\nif(NOT EXISTS \"\${SOURCE_DLL}\")\n  message(FATAL_ERROR \"Expected prebuilt liblogger DLL at '\${SOURCE_DLL}'\")\nendif()\nexecute_process(COMMAND \"${CMAKE_COMMAND}\" -E copy_if_different \"\${SOURCE_DLL}\" \"\${DEST_DLL}\" RESULT_VARIABLE COPY_DLL_RESULT)\nif(NOT COPY_DLL_RESULT EQUAL 0)\n  message(FATAL_ERROR \"Failed to stage prebuilt liblogger DLL from '\${SOURCE_DLL}' to '\${DEST_DLL}'\")\nendif()\nif(STAGE_PDB)\n  if(NOT EXISTS \"\${SOURCE_PDB}\")\n    message(FATAL_ERROR \"Expected prebuilt liblogger PDB at '\${SOURCE_PDB}'\")\n  endif()\n  execute_process(COMMAND \"${CMAKE_COMMAND}\" -E copy_if_different \"\${SOURCE_PDB}\" \"\${DEST_PDB}\" RESULT_VARIABLE COPY_PDB_RESULT)\n  if(NOT COPY_PDB_RESULT EQUAL 0)\n    message(FATAL_ERROR \"Failed to stage prebuilt liblogger PDB from '\${SOURCE_PDB}' to '\${DEST_PDB}'\")\n  endif()\nendif()\n"
    )

    set(TOOLSCREEN_LIBLOGGER_STAGE_DEPENDENCIES
        "${CMAKE_CURRENT_BINARY_DIR}/cmake/stage_prebuilt_liblogger_$<CONFIG>.cmake"
    )
    if(EXISTS "${TOOLSCREEN_FETCH_LIBLOGGER_SCRIPT_PATH}")
        list(APPEND TOOLSCREEN_LIBLOGGER_STAGE_DEPENDENCIES "${TOOLSCREEN_FETCH_LIBLOGGER_SCRIPT_PATH}")
    endif()

    set(TOOLSCREEN_LIBLOGGER_STAGE_BYPRODUCTS
        "${TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH}"
    )
    if(TOOLSCREEN_STAGE_LIBLOGGER_PDB)
        list(APPEND TOOLSCREEN_LIBLOGGER_STAGE_BYPRODUCTS "${TOOLSCREEN_LIBLOGGER_ARTIFACT_PDB_PATH}")
    endif()

    add_custom_target(toolscreen_stage_liblogger_artifacts
        BYPRODUCTS ${TOOLSCREEN_LIBLOGGER_STAGE_BYPRODUCTS}
        COMMAND ${CMAKE_COMMAND} -E env "TOOLSCREEN_LIBLOGGER_ARCH=${TOOLSCREEN_TARGET_ARCH}"
            ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/stage_prebuilt_liblogger_$<CONFIG>.cmake"
        DEPENDS ${TOOLSCREEN_LIBLOGGER_STAGE_DEPENDENCIES}
        COMMENT "Fetching and staging prebuilt liblogger artifacts"
        VERBATIM
    )

    set(TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY toolscreen_stage_liblogger_artifacts)
endif()

if(TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY)
    add_dependencies(${PROJECT_NAME} ${TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY})
endif()

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE_DIR:${PROJECT_NAME}>/WebView2Loader.dll"
    COMMENT "Removing stale copied WebView2Loader.dll"
)

enable_testing()
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_artifact_$<CONFIG>.cmake"
    CONTENT "if(NOT EXISTS \"$<TARGET_FILE:${PROJECT_NAME}>\")\n  message(FATAL_ERROR \"Expected built Toolscreen artifact at '$<TARGET_FILE:${PROJECT_NAME}>'\")\nendif()\nif(NOT EXISTS \"$<TARGET_PDB_FILE:${PROJECT_NAME}>\")\n  message(FATAL_ERROR \"Expected Toolscreen PDB at '$<TARGET_PDB_FILE:${PROJECT_NAME}>'\")\nendif()\n"
)

file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_liblogger_artifact_$<CONFIG>.cmake"
    CONTENT "set(EXPECT_PDB \"${TOOLSCREEN_STAGE_LIBLOGGER_PDB}\")\nif(NOT EXISTS \"${TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH}\")\n  message(FATAL_ERROR \"Expected liblogger DLL at '${TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH}'\")\nendif()\nif(EXPECT_PDB AND NOT EXISTS \"${TOOLSCREEN_LIBLOGGER_ARTIFACT_PDB_PATH}\")\n  message(FATAL_ERROR \"Expected liblogger PDB at '${TOOLSCREEN_LIBLOGGER_ARTIFACT_PDB_PATH}'\")\nendif()\n"
)

add_test(
    NAME toolscreen_artifact_exists
    COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_artifact_$<CONFIG>.cmake"
)

add_test(
    NAME liblogger_artifact_exists
    COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_liblogger_artifact_$<CONFIG>.cmake"
)

if(BUILD_TESTING AND TOOLSCREEN_ENABLE_NINJABRAIN_API_MANUAL_TESTS)
    set(TOOLSCREEN_NINJABRAIN_BOT_VERSION "1.5.2")
    set(TOOLSCREEN_NINJABRAIN_BOT_SHA256 "98099F6321A90D4ACEC13400E86D05F7AF8D60E5639C2F38427E968DC71450FF")
    set(TOOLSCREEN_NINJABRAIN_BOT_URL
        "https://github.com/Ninjabrain1/Ninjabrain-Bot/releases/download/${TOOLSCREEN_NINJABRAIN_BOT_VERSION}/Ninjabrain-Bot-${TOOLSCREEN_NINJABRAIN_BOT_VERSION}.jar")
    set(TOOLSCREEN_NINJABRAIN_BOT_JAR
        "${CMAKE_CURRENT_BINARY_DIR}/downloads/Ninjabrain-Bot-${TOOLSCREEN_NINJABRAIN_BOT_VERSION}.jar")

    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/downloads")

    set(TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_REQUIRED ON)
    if(EXISTS "${TOOLSCREEN_NINJABRAIN_BOT_JAR}")
        file(SHA256 "${TOOLSCREEN_NINJABRAIN_BOT_JAR}" TOOLSCREEN_NINJABRAIN_BOT_EXISTING_SHA256)
        if(TOOLSCREEN_NINJABRAIN_BOT_EXISTING_SHA256 STREQUAL TOOLSCREEN_NINJABRAIN_BOT_SHA256)
            set(TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_REQUIRED OFF)
        else()
            file(REMOVE "${TOOLSCREEN_NINJABRAIN_BOT_JAR}")
        endif()
    endif()

    if(TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_REQUIRED)
        file(DOWNLOAD
            "${TOOLSCREEN_NINJABRAIN_BOT_URL}"
            "${TOOLSCREEN_NINJABRAIN_BOT_JAR}"
            EXPECTED_HASH "SHA256=${TOOLSCREEN_NINJABRAIN_BOT_SHA256}"
            TLS_VERIFY ON
            SHOW_PROGRESS
            STATUS TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS
        )
        list(GET TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS 0 TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS_CODE)
        list(GET TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS 1 TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS_TEXT)
        if(NOT TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS_CODE EQUAL 0)
            message(FATAL_ERROR
                "Failed to download Ninjabrain Bot ${TOOLSCREEN_NINJABRAIN_BOT_VERSION}: ${TOOLSCREEN_NINJABRAIN_BOT_DOWNLOAD_STATUS_TEXT}")
        endif()
    endif()

    find_package(Java COMPONENTS Runtime REQUIRED)

    string(REPLACE "\\" "\\\\" TOOLSCREEN_TEST_JAVA_EXECUTABLE_LITERAL "${Java_JAVA_EXECUTABLE}")
    string(REPLACE "\\" "\\\\" TOOLSCREEN_TEST_NINJABRAIN_BOT_JAR_LITERAL "${TOOLSCREEN_NINJABRAIN_BOT_JAR}")

    add_executable(toolscreen_ninjabrain_api_tests
        tests/ninjabrain_api_tests.cpp
        src/features/ninjabrain_api.cpp
        src/features/ninjabrain_data.cpp
    )

    target_include_directories(toolscreen_ninjabrain_api_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${nlohmann_json_SOURCE_DIR}/single_include
        ${cpp_httplib_SOURCE_DIR}
    )

    target_compile_definitions(toolscreen_ninjabrain_api_tests PRIVATE
        CMAKE_BUILD
        NOMINMAX
        UNICODE
        _UNICODE
        TOOLSCREEN_TEST_JAVA_EXECUTABLE="${TOOLSCREEN_TEST_JAVA_EXECUTABLE_LITERAL}"
        TOOLSCREEN_TEST_NINJABRAIN_BOT_JAR="${TOOLSCREEN_TEST_NINJABRAIN_BOT_JAR_LITERAL}"
    )

    target_link_libraries(toolscreen_ninjabrain_api_tests PRIVATE
        ws2_32
    )

    if(MSVC)
        target_compile_options(toolscreen_ninjabrain_api_tests PRIVATE
            /W3
            /MP
            /EHa
        )
    endif()

    toolscreen_configure_target_outputs(toolscreen_ninjabrain_api_tests)
    toolscreen_enable_release_symbols(toolscreen_ninjabrain_api_tests)

    set(TOOLSCREEN_NINJABRAIN_API_TEST_CASES
        boat_event_parses_snapshot
        connection_tracker_treats_blind_as_connected
        blind_event_parses_snapshot
        blind_event_disabled_clears_snapshot
        stronghold_failure_preserves_boat
        stronghold_clear_preserves_blind
        stronghold_event_parses_prediction_details
        stronghold_increment_recovery_without_correction_increments
        live_ninjabrain_api_http_server_smoke
        live_ninjabrain_api_session_reconnects
    )

    foreach(test_case IN LISTS TOOLSCREEN_NINJABRAIN_API_TEST_CASES)
        add_test(
            NAME toolscreen_ninjabrain_${test_case}
            COMMAND toolscreen_ninjabrain_api_tests --run ${test_case}
        )
        set_tests_properties(
            toolscreen_ninjabrain_${test_case}
            PROPERTIES LABELS "manual;ninjabrain"
        )
    endforeach()
endif()

if(TOOLSCREEN_ENABLE_JAR_PACKAGING OR TOOLSCREEN_ENABLE_EXE_PACKAGING)
    if(TOOLSCREEN_ENABLE_JAR_PACKAGING)
        find_package(Java COMPONENTS Development REQUIRED)

        find_program(TOOLSCREEN_MAVEN_EXECUTABLE NAMES mvn.cmd mvn)

        if(NOT TOOLSCREEN_MAVEN_EXECUTABLE)
            FetchContent_Declare(
                maven
                URL https://archive.apache.org/dist/maven/maven-3/3.9.9/binaries/apache-maven-3.9.9-bin.zip
                URL_HASH SHA512=8beac8d11ef208f1e2a8df0682b9448a9a363d2ad13ca74af43705549e72e74c9378823bf689287801cbbfc2f6ea9596201d19ccacfdfb682ee8a2ff4c4418ba
            )

            FetchContent_GetProperties(maven)
            if(NOT maven_POPULATED)
                FetchContent_Populate(maven)
            endif()

            set(TOOLSCREEN_MAVEN_EXECUTABLE "${maven_SOURCE_DIR}/bin/mvn.cmd")
        endif()
    endif()

    FetchContent_Declare(
        easyinjectbundled
        GIT_REPOSITORY https://github.com/jojoe77777/EasyInjectBundled.git
        GIT_TAG e4c34ce516bae373cd85ce15fb4408f059054e9c
    )

    FetchContent_GetProperties(easyinjectbundled)
    if(NOT easyinjectbundled_POPULATED)
        FetchContent_Populate(easyinjectbundled)
    endif()

    file(REMOVE "${easyinjectbundled_SOURCE_DIR}/custom-dlls/WebView2Loader.dll")

    set(TOOLSCREEN_EASYINJECT_BRANDING_PROPERTIES "${easyinjectbundled_SOURCE_DIR}/branding.properties")
    toolscreen_set_brand_version("${TOOLSCREEN_EASYINJECT_BRANDING_PROPERTIES}" "${PROJECT_VERSION}")

    set(JAR_NAME "Toolscreen-${PROJECT_VERSION}-double-click-me.jar")
    set(JAR_OUTPUT "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${JAR_NAME}")
    set(DOWNLOADER_JAR_NAME "toolscreen-downloader.jar")
    set(DOWNLOADER_JAR_OUTPUT "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${DOWNLOADER_JAR_NAME}")
    set(EXE_NAME "Toolscreen-${PROJECT_VERSION}-double-click-me.exe")
    set(EXE_OUTPUT "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${EXE_NAME}")
    set(DOWNLOADER_EXE_NAME "toolscreen-downloader.exe")
    set(DOWNLOADER_EXE_OUTPUT "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/${DOWNLOADER_EXE_NAME}")

    set(TOOLSCREEN_PACKAGING_DLL_SOURCE "$<TARGET_FILE:${PROJECT_NAME}>")
    if(TOOLSCREEN_PACKAGING_DLL_PATH)
        set(TOOLSCREEN_PACKAGING_DLL_SOURCE "${TOOLSCREEN_PACKAGING_DLL_PATH}")
    endif()

    set(TOOLSCREEN_PACKAGING_LOGGER_SOURCE "${TOOLSCREEN_LIBLOGGER_ARTIFACT_DLL_PATH}")
    if(TOOLSCREEN_PACKAGING_LIBLOGGER_PATH)
        set(TOOLSCREEN_PACKAGING_LOGGER_SOURCE "${TOOLSCREEN_PACKAGING_LIBLOGGER_PATH}")
    endif()

    # Universal installers aggregate the products of both native builds. The
    # current architecture may come from this build target; the other one is
    # normally supplied by CI or found in the sibling local preset output.
    if(NOT TOOLSCREEN_PACKAGING_X64_DLL_PATH)
        if(TOOLSCREEN_TARGET_ARCH STREQUAL "x64")
            set(TOOLSCREEN_PACKAGING_X64_DLL_PATH "${TOOLSCREEN_PACKAGING_DLL_SOURCE}")
        else()
            set(TOOLSCREEN_PACKAGING_X64_DLL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/build/bin/Release/Toolscreen.dll")
        endif()
    endif()
    if(NOT TOOLSCREEN_PACKAGING_ARM64_DLL_PATH)
        if(TOOLSCREEN_TARGET_ARCH STREQUAL "arm64")
            set(TOOLSCREEN_PACKAGING_ARM64_DLL_PATH "${TOOLSCREEN_PACKAGING_DLL_SOURCE}")
        else()
            set(TOOLSCREEN_PACKAGING_ARM64_DLL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/build-arm64/bin/Release/Toolscreen.dll")
        endif()
    endif()
    if(NOT TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH)
        if(TOOLSCREEN_TARGET_ARCH STREQUAL "x64")
            set(TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH "${TOOLSCREEN_PACKAGING_LOGGER_SOURCE}")
        else()
            set(TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/build/bin/Release/liblogger_x64.dll")
        endif()
    endif()
    if(NOT TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH)
        if(TOOLSCREEN_TARGET_ARCH STREQUAL "arm64")
            set(TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH "${TOOLSCREEN_PACKAGING_LOGGER_SOURCE}")
        else()
            set(TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH "${CMAKE_CURRENT_SOURCE_DIR}/out/build-arm64/bin/Release/liblogger_arm64.dll")
        endif()
    endif()

    set(TOOLSCREEN_PACKAGING_DEPENDENCIES)
    if(NOT TOOLSCREEN_PACKAGING_DLL_PATH)
        list(APPEND TOOLSCREEN_PACKAGING_DEPENDENCIES ${PROJECT_NAME})
    endif()
    if(TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY AND NOT TOOLSCREEN_PACKAGING_LIBLOGGER_PATH)
        list(APPEND TOOLSCREEN_PACKAGING_DEPENDENCIES ${TOOLSCREEN_LIBLOGGER_BUILD_DEPENDENCY})
    endif()

    if(TOOLSCREEN_ENABLE_JAR_PACKAGING)
        set(TOOLSCREEN_JAR_TARGET_COMMANDS
            COMMAND ${CMAKE_COMMAND} -E make_directory "${easyinjectbundled_SOURCE_DIR}/custom-dlls"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${easyinjectbundled_SOURCE_DIR}/src/main/resources/dlls"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>"
            COMMAND ${CMAKE_COMMAND} -E rm -f "${easyinjectbundled_SOURCE_DIR}/custom-dlls/Toolscreen.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_X64_DLL_PATH}" "${easyinjectbundled_SOURCE_DIR}/custom-dlls/Toolscreen_x64.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_ARM64_DLL_PATH}" "${easyinjectbundled_SOURCE_DIR}/custom-dlls/Toolscreen_arm64.dll"
            COMMAND ${CMAKE_COMMAND} -E rm -f "${easyinjectbundled_SOURCE_DIR}/custom-dlls/ToolscreenVulkanLayer.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/VK_LAYER_TOOLSCREEN_obs_redirect.json" "${easyinjectbundled_SOURCE_DIR}/custom-dlls/VK_LAYER_TOOLSCREEN_obs_redirect.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH}" "${easyinjectbundled_SOURCE_DIR}/src/main/resources/dlls/liblogger_x64.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH}" "${easyinjectbundled_SOURCE_DIR}/src/main/resources/dlls/liblogger_arm64.dll"
            COMMAND ${CMAKE_COMMAND} -E rm -f "${easyinjectbundled_SOURCE_DIR}/custom-dlls/WebView2Loader.dll"
            COMMAND ${TOOLSCREEN_MAVEN_EXECUTABLE} -f "${easyinjectbundled_SOURCE_DIR}/pom.xml" -q --batch-mode --no-transfer-progress clean package
                    -Dbrand.name=Toolscreen
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${easyinjectbundled_SOURCE_DIR}/target/${JAR_NAME}" "${JAR_OUTPUT}"
        )
        set(TOOLSCREEN_JAR_TARGET_COMMENT "Building ${JAR_NAME}")

        if(TOOLSCREEN_BUILD_DOWNLOADER_ARTIFACTS)
            file(GENERATE
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/copy_toolscreen_downloader_jar_$<CONFIG>.cmake"
                CONTENT "set(NEW_DOWNLOADER_JAR \"${easyinjectbundled_SOURCE_DIR}/target/${DOWNLOADER_JAR_NAME}\")\nset(TYPO_DOWNLOADER_JAR \"${easyinjectbundled_SOURCE_DIR}/target/tioolscrteen-downloader.jar\")\nset(LEGACY_INSTALLER_JAR \"${easyinjectbundled_SOURCE_DIR}/target/toolscreen-installer.jar\")\nset(DOWNLOADER_JAR_OUTPUT \"${DOWNLOADER_JAR_OUTPUT}\")\nif(EXISTS \"${easyinjectbundled_SOURCE_DIR}/target/${DOWNLOADER_JAR_NAME}\")\n  set(DOWNLOADER_JAR_SOURCE \"${easyinjectbundled_SOURCE_DIR}/target/${DOWNLOADER_JAR_NAME}\")\nelseif(EXISTS \"${easyinjectbundled_SOURCE_DIR}/target/tioolscrteen-downloader.jar\")\n  set(DOWNLOADER_JAR_SOURCE \"${easyinjectbundled_SOURCE_DIR}/target/tioolscrteen-downloader.jar\")\nelseif(EXISTS \"${easyinjectbundled_SOURCE_DIR}/target/toolscreen-installer.jar\")\n  set(DOWNLOADER_JAR_SOURCE \"${easyinjectbundled_SOURCE_DIR}/target/toolscreen-installer.jar\")\nelse()\n  message(FATAL_ERROR \"Expected downloader jar at '${easyinjectbundled_SOURCE_DIR}/target/${DOWNLOADER_JAR_NAME}', typo downloader jar at '${easyinjectbundled_SOURCE_DIR}/target/tioolscrteen-downloader.jar', or legacy installer jar at '${easyinjectbundled_SOURCE_DIR}/target/toolscreen-installer.jar'\")\nendif()\nexecute_process(COMMAND \"${CMAKE_COMMAND}\" -E copy_if_different \"\${DOWNLOADER_JAR_SOURCE}\" \"\${DOWNLOADER_JAR_OUTPUT}\" RESULT_VARIABLE COPY_RESULT)\nif(NOT COPY_RESULT EQUAL 0)\n  message(FATAL_ERROR \"Failed to copy downloader jar from '\${DOWNLOADER_JAR_SOURCE}' to '\${DOWNLOADER_JAR_OUTPUT}'\")\nendif()\n"
            )

            list(APPEND TOOLSCREEN_JAR_TARGET_COMMANDS
                COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/copy_toolscreen_downloader_jar_$<CONFIG>.cmake"
            )
            set(TOOLSCREEN_JAR_TARGET_COMMENT "Building ${JAR_NAME} and ${DOWNLOADER_JAR_NAME}")
        endif()

        add_custom_target(jar ALL
            ${TOOLSCREEN_JAR_TARGET_COMMANDS}
            DEPENDS ${TOOLSCREEN_PACKAGING_DEPENDENCIES}
            COMMENT "${TOOLSCREEN_JAR_TARGET_COMMENT}"
            VERBATIM
        )
    endif()

    if(TOOLSCREEN_ENABLE_EXE_PACKAGING)
        FetchContent_Declare(
            easyinjectbundled_exe
            GIT_REPOSITORY https://github.com/jojoe77777/EasyInjectBundled.git
            GIT_TAG e4c34ce516bae373cd85ce15fb4408f059054e9c
        )

        FetchContent_GetProperties(easyinjectbundled_exe)
        if(NOT easyinjectbundled_exe_POPULATED)
            FetchContent_Populate(easyinjectbundled_exe)
        endif()

        file(REMOVE "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/WebView2Loader.dll")
        file(REMOVE "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/Toolscreen.dll")

        set(TOOLSCREEN_EASYINJECT_EXE_BRANDING_PROPERTIES "${easyinjectbundled_exe_SOURCE_DIR}/branding.properties")
        toolscreen_set_brand_version("${TOOLSCREEN_EASYINJECT_EXE_BRANDING_PROPERTIES}" "${PROJECT_VERSION}")
        toolscreen_write_text_file_if_different(
            "${easyinjectbundled_exe_SOURCE_DIR}/exe/src/embedded_resources.rc.in"
            [=[#include <winres.h>

1 ICON "@APP_ICON_FILE_RC@"

VS_VERSION_INFO VERSIONINFO
 FILEVERSION @TOOLSCREEN_VERSION_MAJOR@,@TOOLSCREEN_VERSION_MINOR@,@TOOLSCREEN_VERSION_PATCH@,0
 PRODUCTVERSION @TOOLSCREEN_VERSION_MAJOR@,@TOOLSCREEN_VERSION_MINOR@,@TOOLSCREEN_VERSION_PATCH@,0
 FILEFLAGSMASK 0x3fL
#ifdef _DEBUG
 FILEFLAGS 0x1L
#else
 FILEFLAGS 0x0L
#endif
 FILEOS 0x40004L
 FILETYPE 0x1L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "CompanyName", "@TOOLSCREEN_COMPANY_NAME@\0"
            VALUE "FileDescription", "@TOOLSCREEN_INSTALLER_FILE_DESCRIPTION@\0"
            VALUE "FileVersion", "@TOOLSCREEN_VERSION@\0"
            VALUE "InternalName", "Toolscreen\0"
            VALUE "LegalCopyright", "@TOOLSCREEN_COPYRIGHT@\0"
            VALUE "OriginalFilename", "Toolscreen-@BRAND_VERSION@-double-click-me.exe\0"
            VALUE "ProductName", "@TOOLSCREEN_PROJECT_NAME@\0"
            VALUE "ProductVersion", "@TOOLSCREEN_VERSION@\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END

@BRANDING_RESOURCE_ID@ RCDATA "@BRANDING_FILE_RC@"
@DLL_INDEX_RESOURCE_ID@ RCDATA "@EMBED_DLL_INDEX_FILE_RC@"
@EMBED_DLL_RESOURCE_LINES@
]=]
        )

        file(MAKE_DIRECTORY "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls")
        # EasyInject enumerates optional support resources while configuring its
        # native resource table, so seed the manifest before add_subdirectory.
        # The preparation target below refreshes it again before compilation.
        file(COPY_FILE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/VK_LAYER_TOOLSCREEN_obs_redirect.json"
            "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/VK_LAYER_TOOLSCREEN_obs_redirect.json"
            ONLY_IF_DIFFERENT)
        add_subdirectory("${easyinjectbundled_exe_SOURCE_DIR}/exe" "${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-exe")
        toolscreen_configure_target_outputs(EasyInjectExe)

        add_custom_target(toolscreen_prepare_easyinject_exe_inputs
            COMMAND ${CMAKE_COMMAND} -E make_directory "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${easyinjectbundled_exe_SOURCE_DIR}/src/main/resources/dlls"
            COMMAND ${CMAKE_COMMAND} -E rm -f "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/Toolscreen.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_X64_DLL_PATH}" "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/Toolscreen_x64.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_ARM64_DLL_PATH}" "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/Toolscreen_arm64.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/VK_LAYER_TOOLSCREEN_obs_redirect.json" "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/VK_LAYER_TOOLSCREEN_obs_redirect.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_X64_LIBLOGGER_PATH}" "${easyinjectbundled_exe_SOURCE_DIR}/src/main/resources/dlls/liblogger_x64.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TOOLSCREEN_PACKAGING_ARM64_LIBLOGGER_PATH}" "${easyinjectbundled_exe_SOURCE_DIR}/src/main/resources/dlls/liblogger_arm64.dll"
            COMMAND ${CMAKE_COMMAND} -E rm -f "${easyinjectbundled_exe_SOURCE_DIR}/custom-dlls/WebView2Loader.dll"
            DEPENDS ${TOOLSCREEN_PACKAGING_DEPENDENCIES}
            COMMENT "Preparing EasyInject exe packaging inputs"
            VERBATIM
        )

        add_dependencies(EasyInjectExe toolscreen_prepare_easyinject_exe_inputs)

        add_custom_target(installer_exe ALL
            DEPENDS EasyInjectExe
            COMMENT "Building ${EXE_NAME}"
        )

        file(GENERATE
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_$<CONFIG>.cmake"
            CONTENT "if(NOT EXISTS \"${EXE_OUTPUT}\")\n  message(FATAL_ERROR \"Expected Toolscreen exe at '${EXE_OUTPUT}'\")\nendif()\n"
        )

        file(GENERATE
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_embeds_dll_$<CONFIG>.cmake"
            CONTENT "set(EMBED_DLL_INDEX_FILE \"${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-exe/embedded_dll_index.txt\")\nif(NOT EXISTS \"${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-exe/embedded_dll_index.txt\")\n  message(FATAL_ERROR \"Expected EasyInject embedded resource index at '${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-exe/embedded_dll_index.txt'\")\nendif()\nfile(READ \"${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-exe/embedded_dll_index.txt\" EMBED_DLL_INDEX_CONTENT)\nforeach(REQUIRED_RESOURCE liblogger_x64.dll liblogger_arm64.dll Toolscreen_x64.dll Toolscreen_arm64.dll VK_LAYER_TOOLSCREEN_obs_redirect.json)\n  if(NOT EMBED_DLL_INDEX_CONTENT MATCHES \"\${REQUIRED_RESOURCE}\")\n    message(FATAL_ERROR \"Expected universal EasyInject EXE to embed \${REQUIRED_RESOURCE}\")\n  endif()\nendforeach()\n"
        )

        if(TOOLSCREEN_TARGET_ARCH STREQUAL "x64")
            file(SHA512
                "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan/layer/VK_LAYER_TOOLSCREEN_obs_redirect.json"
                TOOLSCREEN_VULKAN_LAYER_MANIFEST_SHA512)
            string(TOLOWER "${TOOLSCREEN_VULKAN_LAYER_MANIFEST_SHA512}"
                TOOLSCREEN_VULKAN_LAYER_MANIFEST_SHA512)
            file(GENERATE
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_resources_$<CONFIG>.cmake"
                CONTENT "execute_process(COMMAND \"${EXE_OUTPUT}\" --info RESULT_VARIABLE INFO_RESULT OUTPUT_VARIABLE INFO_OUTPUT ERROR_VARIABLE INFO_ERROR)\nif(NOT INFO_RESULT EQUAL 0)\n  message(FATAL_ERROR \"EasyInject --info failed (\${INFO_RESULT}): \${INFO_ERROR}\")\nendif()\nstring(FIND \"\${INFO_OUTPUT}\" \"Name:   VK_LAYER_TOOLSCREEN_obs_redirect.json\" MANIFEST_NAME_INDEX)\nif(MANIFEST_NAME_INDEX LESS 0)\n  message(FATAL_ERROR \"EasyInject EXE did not report the Vulkan manifest:\\n\${INFO_OUTPUT}\")\nendif()\nstring(SUBSTRING \"\${INFO_OUTPUT}\" \${MANIFEST_NAME_INDEX} -1 MANIFEST_OUTPUT)\nstring(FIND \"\${MANIFEST_OUTPUT}\" \"Type:   support resource\" MANIFEST_TYPE_INDEX)\nstring(TOLOWER \"\${MANIFEST_OUTPUT}\" MANIFEST_OUTPUT_LOWER)\nstring(FIND \"\${MANIFEST_OUTPUT_LOWER}\" \"${TOOLSCREEN_VULKAN_LAYER_MANIFEST_SHA512}\" MANIFEST_HASH_INDEX)\nif(MANIFEST_TYPE_INDEX LESS 0 OR MANIFEST_HASH_INDEX LESS MANIFEST_TYPE_INDEX)\n  message(FATAL_ERROR \"EasyInject EXE did not report the Vulkan manifest as a readable, byte-exact support resource:\\n\${INFO_OUTPUT}\")\nendif()\n"
            )
        endif()

        add_test(
            NAME toolscreen_exe_exists
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_$<CONFIG>.cmake"
        )

        add_test(
            NAME toolscreen_exe_embeds_dll
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_embeds_dll_$<CONFIG>.cmake"
        )

        if(TOOLSCREEN_TARGET_ARCH STREQUAL "x64")
            add_test(
                NAME toolscreen_exe_resources_readable
                COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_exe_resources_$<CONFIG>.cmake"
            )
        endif()

        if(TOOLSCREEN_BUILD_DOWNLOADER_ARTIFACTS)
            set(TOOLSCREEN_DOWNLOADER_SOURCE_DIR "${easyinjectbundled_SOURCE_DIR}/toolscreen-installer-exe")
            if(EXISTS "${easyinjectbundled_SOURCE_DIR}/toolscreen-downloader-exe/CMakeLists.txt")
                set(TOOLSCREEN_DOWNLOADER_SOURCE_DIR "${easyinjectbundled_SOURCE_DIR}/toolscreen-downloader-exe")
            elseif(EXISTS "${easyinjectbundled_SOURCE_DIR}/tioolscrteen-downloader-exe/CMakeLists.txt")
                set(TOOLSCREEN_DOWNLOADER_SOURCE_DIR "${easyinjectbundled_SOURCE_DIR}/tioolscrteen-downloader-exe")
            endif()

            toolscreen_write_text_file_if_different(
                "${TOOLSCREEN_DOWNLOADER_SOURCE_DIR}/src/app.rc.in"
                [=[#include <winres.h>

1 ICON "@APP_ICON_FILE_RC@"

VS_VERSION_INFO VERSIONINFO
 FILEVERSION @TOOLSCREEN_VERSION_MAJOR@,@TOOLSCREEN_VERSION_MINOR@,@TOOLSCREEN_VERSION_PATCH@,0
 PRODUCTVERSION @TOOLSCREEN_VERSION_MAJOR@,@TOOLSCREEN_VERSION_MINOR@,@TOOLSCREEN_VERSION_PATCH@,0
 FILEFLAGSMASK 0x3fL
#ifdef _DEBUG
 FILEFLAGS 0x1L
#else
 FILEFLAGS 0x0L
#endif
 FILEOS 0x40004L
 FILETYPE 0x1L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "CompanyName", "@TOOLSCREEN_COMPANY_NAME@\0"
            VALUE "FileDescription", "@TOOLSCREEN_DOWNLOADER_FILE_DESCRIPTION@\0"
            VALUE "FileVersion", "@TOOLSCREEN_VERSION@\0"
            VALUE "InternalName", "toolscreen-downloader\0"
            VALUE "LegalCopyright", "@TOOLSCREEN_COPYRIGHT@\0"
            VALUE "OriginalFilename", "toolscreen-downloader.exe\0"
            VALUE "ProductName", "@TOOLSCREEN_PROJECT_NAME@\0"
            VALUE "ProductVersion", "@TOOLSCREEN_VERSION@\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
]=]
            )

            add_subdirectory("${TOOLSCREEN_DOWNLOADER_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/easyinjectbundled-toolscreen-downloader-exe")

            if(TARGET ToolscreenDownloaderExe)
                set(TOOLSCREEN_DOWNLOADER_TARGET ToolscreenDownloaderExe)
            elseif(TARGET TioolscrteenDownloaderExe)
                set(TOOLSCREEN_DOWNLOADER_TARGET TioolscrteenDownloaderExe)
            elseif(TARGET ToolscreenInstallerExe)
                set(TOOLSCREEN_DOWNLOADER_TARGET ToolscreenInstallerExe)
            else()
                message(FATAL_ERROR "Could not find the EasyInject downloader executable target after adding ${TOOLSCREEN_DOWNLOADER_SOURCE_DIR}")
            endif()

            set_target_properties(${TOOLSCREEN_DOWNLOADER_TARGET} PROPERTIES OUTPUT_NAME "toolscreen-downloader")
            toolscreen_configure_target_outputs(${TOOLSCREEN_DOWNLOADER_TARGET})

            add_custom_target(downloader_exe ALL
                DEPENDS ${TOOLSCREEN_DOWNLOADER_TARGET}
                COMMENT "Building ${DOWNLOADER_EXE_NAME}"
            )

            file(GENERATE
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_downloader_exe_$<CONFIG>.cmake"
                CONTENT "if(NOT EXISTS \"${DOWNLOADER_EXE_OUTPUT}\")\n  message(FATAL_ERROR \"Expected Toolscreen downloader exe at '${DOWNLOADER_EXE_OUTPUT}'\")\nendif()\n"
            )

            add_test(
                NAME toolscreen_downloader_exe_exists
                COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_downloader_exe_$<CONFIG>.cmake"
            )
        endif()
    endif()

    if(TOOLSCREEN_ENABLE_JAR_PACKAGING)
        string(CONCAT TOOLSCREEN_JAR_CHECK_SCRIPT
                "set(TOOLSCREEN_JAR \"${JAR_OUTPUT}\")\n"
                "set(TOOLSCREEN_JAR_CHECK_DIR \"${CMAKE_CURRENT_BINARY_DIR}/jar-universal-dll-check-$<CONFIG>\")\n"
                "if(NOT EXISTS \"\${TOOLSCREEN_JAR}\")\n"
                "  message(FATAL_ERROR \"Expected Toolscreen jar at '\${TOOLSCREEN_JAR}'\")\n"
                "endif()\n"
                "file(REMOVE_RECURSE \"\${TOOLSCREEN_JAR_CHECK_DIR}\")\n"
                "file(MAKE_DIRECTORY \"\${TOOLSCREEN_JAR_CHECK_DIR}\")\n"
                "file(ARCHIVE_EXTRACT INPUT \"\${TOOLSCREEN_JAR}\" DESTINATION \"\${TOOLSCREEN_JAR_CHECK_DIR}\")\n"
                "foreach(REQUIRED_DLL Toolscreen_x64.dll Toolscreen_arm64.dll liblogger_x64.dll liblogger_arm64.dll)\n"
                "  if(NOT EXISTS \"\${TOOLSCREEN_JAR_CHECK_DIR}/dlls/\${REQUIRED_DLL}\")\n"
                "    message(FATAL_ERROR \"Universal Toolscreen jar does not contain dlls/\${REQUIRED_DLL}\")\n"
                "  endif()\n"
                "endforeach()\n"
                "foreach(SQLITE_ARCH x86_64 aarch64)\n"
                "  if(NOT EXISTS \"\${TOOLSCREEN_JAR_CHECK_DIR}/org/sqlite/native/Windows/\${SQLITE_ARCH}/sqlitejdbc.dll\")\n"
                "    message(FATAL_ERROR \"Universal Toolscreen jar does not contain Windows SQLite JNI for \${SQLITE_ARCH}\")\n"
                "  endif()\n"
                "endforeach()\n"
                "if(EXISTS \"\${TOOLSCREEN_JAR_CHECK_DIR}/dlls/ToolscreenVulkanLayer.dll\")\n"
                "  message(FATAL_ERROR \"Vulkan layer must be integrated into Toolscreen.dll, not packaged as ToolscreenVulkanLayer.dll\")\n"
                "endif()\n"
                "set(TOOLSCREEN_LAYER_MANIFEST \"\${TOOLSCREEN_JAR_CHECK_DIR}/dlls/VK_LAYER_TOOLSCREEN_obs_redirect.json\")\n"
                "if(NOT EXISTS \"\${TOOLSCREEN_LAYER_MANIFEST}\")\n"
                "  message(FATAL_ERROR \"Toolscreen jar does not contain the Vulkan layer manifest\")\n"
                "endif()\n"
                "file(READ \"\${TOOLSCREEN_LAYER_MANIFEST}\" TOOLSCREEN_LAYER_MANIFEST_CONTENT)\n"
                "if(NOT TOOLSCREEN_LAYER_MANIFEST_CONTENT MATCHES \"Toolscreen[.]dll\")\n"
                "  message(FATAL_ERROR \"Vulkan layer manifest does not target Toolscreen.dll\")\n"
                "endif()\n"
                "if(TOOLSCREEN_LAYER_MANIFEST_CONTENT MATCHES \"ToolscreenVulkanLayer[.]dll\")\n"
                "  message(FATAL_ERROR \"Vulkan layer manifest still targets the retired separate Vulkan DLL\")\n"
                "endif()\n"
        )
        file(GENERATE
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_jar_$<CONFIG>.cmake"
            CONTENT "${TOOLSCREEN_JAR_CHECK_SCRIPT}"
        )

        add_test(
            NAME toolscreen_jar_exists
            COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_jar_$<CONFIG>.cmake"
        )

        if(TOOLSCREEN_BUILD_DOWNLOADER_ARTIFACTS)
            file(GENERATE
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_downloader_jar_$<CONFIG>.cmake"
                CONTENT "if(NOT EXISTS \"${DOWNLOADER_JAR_OUTPUT}\")\n  message(FATAL_ERROR \"Expected Toolscreen downloader jar at '${DOWNLOADER_JAR_OUTPUT}'\")\nendif()\n"
            )

            add_test(
                NAME toolscreen_downloader_jar_exists
                COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake/check_toolscreen_downloader_jar_$<CONFIG>.cmake"
            )
        endif()
    endif()
endif()

set(TOOLSCREEN_GUI_INTEGRATION_SUITE_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration_tests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/config_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/rebind_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/render_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ui_and_log_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/hook_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/vulkan_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ux_rebinds_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ux_modes_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ux_mirrors_images_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ux_windows_browsers_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/ux_shell_tests.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_integration/runner.inl
)

add_executable(toolscreen_gui_integration_tests
    ${TOOLSCREEN_SOURCES}
    ${TOOLSCREEN_GENERATED_VERSION_HEADER}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/resource.rc
    ${TOOLSCREEN_GUI_INTEGRATION_SUITE_FILES}
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/tests" PREFIX "Tests" FILES
    ${TOOLSCREEN_GUI_INTEGRATION_SUITE_FILES}
)

target_include_directories(toolscreen_gui_integration_tests PRIVATE
    ${TOOLSCREEN_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${TOOLSCREEN_WEBVIEW2_INCLUDE_DIR}
    ${nlohmann_json_SOURCE_DIR}/single_include
    ${cpp_httplib_SOURCE_DIR}
)

target_compile_definitions(toolscreen_gui_integration_tests PRIVATE
    CMAKE_BUILD
    GLEW_STATIC
    NOMINMAX
    TOOLSCREEN_GUI_INTEGRATION_TESTS
    TOOLSCREEN_VULKAN_LAYER_EMBEDDED
    UNICODE
    _UNICODE
)

target_link_libraries(toolscreen_gui_integration_tests PRIVATE
    Toolscreen::minhook
    Toolscreen::glew
    toolscreen_imgui
    OpenGL::GL
    "${TOOLSCREEN_WEBVIEW2_LOADER_STATIC_LIB}"
    comdlg32
    dbghelp
    dwmapi
    gdi32
    imm32
    msimg32
    ntdll
    opengl32
    psapi
    shell32
    shlwapi
    user32
    version
    winhttp
)

if(MSVC)
    target_compile_options(toolscreen_gui_integration_tests PRIVATE
        /W3
        /MP
        /EHa
        /bigobj
    )
endif()

toolscreen_configure_target_outputs(toolscreen_gui_integration_tests)
toolscreen_enable_release_symbols(toolscreen_gui_integration_tests)

set(TOOLSCREEN_GUI_INTEGRATION_TEST_CASES
    log-multi-instance-latest-suffix
    log-header-includes-peer-info
    log-compression-roundtrip
    log-concurrent-flush-keeps-lines
    log-windows-error-text
    log-early-init-lines
    settings-validate-image-file-non-ascii-path
    settings-validate-image-file-missing-share
    settings-upload-redacts-browser-overlays
    browser-overlay-helpers
    custom-cursor-names
    settings-upload-trims-log-middle
    settings-custom-theme-keeps-preset-colors
    settings-image-appears-later
    settings-translation-fallback
    settings-minecraft-version-ids
    settings-new-item-name-skips-used-names
    settings-basic-active-mode-resize
    settings-sensitivity-above-slider-limit
    settings-key-repeat-drag-keeps-other-auto
    settings-basic-ninjabrain-toggle-starts-client
    settings-spinner-hold
    settings-mode-rename
    settings-browser-overlay-rename
    settings-hotkey-buttons
    settings-resets-update-modes
    settings-ninjabrain-modes-and-reset
    mode-rename-updates-references
    mode-file-keeps-newest-mode
    mode-borderless-follows-window
    key-rebind-binding-event-keeps-message-key
    key-rebind-gui-keyboard-layout-split-trigger-clears-scan
    key-rebind-gui-keyboard-layout-dismiss-cancels-capture
    key-rebind-gui-keyboard-layout-cancel-keeps-rebind
    key-rebind-gui-keyboard-layout-enables-rebind
    key-rebind-gui-keyboard-layout-cursor-state-clears-character
    key-rebind-gui-keyboard-layout-cursor-state-keeps-own-key
    key-rebind-gui-keyboard-layout-cursor-state-scroll
    log-archive-collision-handling
    log-released-slot-reuse
    config-default-load
    config-roundtrip
    config-roundtrip-global-settings
    config-roundtrip-modes
    config-roundtrip-mirrors
    config-roundtrip-mirror-groups
    config-roundtrip-images
    config-roundtrip-window-overlays
    config-roundtrip-browser-overlays
    config-roundtrip-hotkeys
    config-roundtrip-sensitivity-hotkeys
    config-roundtrip-cursors-eyezoom
    config-roundtrip-key-rebinds-appearance
    config-roundtrip-debug-settings
    config-load-embedded-ninjabrain-presets
    config-load-bundled-font-paths-normalized
    config-load-ninjabrain-overlay-slider-range
    config-load-mirror-group-scale-flag
    config-load-keeps-colors
    config-save-keeps-ninjabrain-header-color
    config-load-missing-required-modes
    config-load-invalid-hotkey-mode-references
    config-load-relative-mode-dimensions
    config-load-expression-mode-dimensions
    config-load-legacy-version-upgrade
    config-load-clamp-global-values
    config-load-mode-default-dimensions-restored
    config-load-mode-source-lists-loaded
    config-downgrade-sources-compat
    config-migrate-version-applies
    config-load-mode-percentage-dimensions-detected
    config-load-mode-typed-sources-loaded
    config-load-mode-source-helpers
    config-load-empty-main-hotkey-fallback
    config-load-missing-gui-hotkey-defaulted
    config-load-empty-gui-hotkey-defaulted
    config-load-legacy-mirror-gamma-migrated
    config-load-mirror-capture-dimensions-clamped
    config-load-eyezoom-clone-width-normalized
    config-load-eyezoom-overlay-width-defaulted
    config-load-eyezoom-overlay-width-clamped
    config-load-eyezoom-legacy-margins-migrated
    config-load-eyezoom-legacy-custom-position-migrated
    config-load-eyezoom-invalid-active-overlay-reset
    config-load-window-overlay-crop-migrated
    config-load-window-overlay-capture-method-migrated
    config-load-window-overlay-frame-crop-kept
    config-load-old-drawing-settings
    config-load-unused-drawing-settings
    config-load-cursor-trail-look
    config-load-window-overlay-fps-exact
    config-load-window-overlay-ansi-title-matches
    config-load-key-rebind-unicode-string-parsed
    config-load-key-rebind-escaped-unicode-string-parsed
    config-load-key-rebind-hex-unicode-string-parsed
    config-load-key-rebind-invalid-unicode-defaulted
    config-load-key-rebind-legacy-show-indicator-migrated
    config-load-key-rebind-cannot-type-clears-typed-output
    config-load-key-rebind-shift-layer-caps-lock-parsed
    config-load-key-rebind-shift-layer-caps-lock-defaulted
    config-load-key-rebind-cursor-state-defaulted
    config-publish-key-rebind-cannot-type-clears-typed-output
    key-rebind-runtime-full-forwarding
    key-rebind-runtime-split-vk-output
    key-rebind-runtime-split-unicode-output
    key-rebind-runtime-unicode-output-ignores-vk
    key-rebind-runtime-shift-layer-unicode-output-ignores-vk
    key-rebind-runtime-shift-layer-shift-activated
    key-rebind-runtime-shift-layer-caps-lock-activated
    key-rebind-runtime-full-caps-lock-honored
    key-rebind-runtime-split-caps-lock-ignored
    key-rebind-runtime-non-typable-trigger-consumes-char
    key-rebind-runtime-trigger-disabled-still-types
    key-rebind-runtime-types-disabled-still-triggers
    key-rebind-runtime-shift-types-disabled-still-triggers
    key-rebind-runtime-mouse-source-emits-key-and-char
    key-rebind-runtime-modifier-output-released-on-deactivate
    key-rebind-runtime-suppressed-caps-lock-released-on-deactivate
    key-rebind-runtime-custom-modifier-output-uses-synthetic-key
    key-rebind-runtime-wndproc-keeps-synthetic-modifier-held
    key-rebind-runtime-disabled-rebind-ignored
    key-rebind-runtime-cursor-state-keyup-passthrough
    key-rebind-runtime-held-output-released-on-rebind-change
    key-rebind-runtime-held-output-released-on-no-match-up
    key-rebind-runtime-held-output-released-on-mouse-output-up
    key-rebind-runtime-held-output-released-on-modifier-output-up
    key-rebind-runtime-held-output-released-on-gui-open
    key-rebind-runtime-held-mouse-output-repeats
    key-rebind-runtime-early-release-keeps-source-held
    key-rebind-runtime-pause-output
    key-rebind-runtime-hotkey-on-source-keeps-pairs
    key-rebind-runtime-repeat-keeps-pressed-rebind
    key-rebind-runtime-toggle-keeps-mode-sizes
    key-rebind-runtime-altgr-control-passes-through
    key-rebind-runtime-mouse-messages-carry-held-buttons
    key-rebind-runtime-sdl-relative-mouse
    hotkey-runtime-settings-click-stays-hidden
    hotkey-runtime-swapped-mouse-buttons
    hotkey-runtime-sdl-blocked-mouse-button
    key-rebind-runtime-char-needs-its-key
    key-rebind-runtime-shift-release-keeps-shared-output
    key-rebind-runtime-toggle-saved-while-playing
    key-rebind-runtime-old-pause-output
    key-rebind-runtime-scroll-output
    key-rebind-runtime-cursor-hidden-in-menu
    hotkey-runtime-press-repeats
    hotkey-runtime-rebind-matches-trigger
    key-rebind-ux-list
    key-rebind-ux-left-click-while-off
    key-rebind-ux-mode-switch-undo
    key-rebind-ux-swap
    key-rebind-ux-inherited
    key-rebind-ux-pick-original
    key-rebind-ux-custom-keys
    key-rebind-ux-layout-view-saved
    key-rebind-ux-layout-view-old-config
    settings-ux-modes-pixel-size
    settings-ux-modes-duplicate
    settings-ux-hotkeys-bind-and-delete
    settings-ux-hotkeys-old-game-version
    settings-ux-basic-use-global-sensitivity
    settings-overlay-rename
    settings-overlay-duplicate
    settings-image-typed-path
    settings-raw-output-disables-matching
    vulkan-browser-overlay-editor
    settings-window-browser-tabs
    settings-ninjabrain-modes-and-reasons
    settings-ux-search-finds-labels
    settings-ux-window-placement
    settings-ux-theme-custom
    settings-ux-save-failed-warning
    settings-ux-config-error-redaction
    profile-ux-name-taken
    hotkey-runtime-toggles-repeat
    hotkey-runtime-hold-follows-its-press
    hotkey-runtime-hold-ends-after-background-release
    hotkey-runtime-exclusion-detects-early-vulkan-key
    hotkey-runtime-resent-vulkan-key-is-one-press
    hotkey-runtime-late-vulkan-copy-is-dropped
    hotkey-runtime-settings-keep-pressed-keys
    hotkey-runtime-overlay-focus-releases-held-input
    hotkey-runtime-vulkan-gui-press-counts-once
    hotkey-runtime-release-needs-its-press
    hotkey-runtime-release-uses-state-at-release
    hotkey-runtime-release-canceled-by-any-key
    hotkey-runtime-game-state-needs-source
    hotkey-runtime-suppressed-modifier-matches
    hotkey-runtime-old-rebind-hides-modifier
    hotkey-runtime-gui-hotkey-ignores-rebinds
    hotkey-runtime-sensitivity-removed-hotkey
    key-rebind-runtime-cursor-state-priority-and-fallback
    key-rebind-gui-keyboard-layout-full-bind-and-trigger
    key-rebind-gui-keyboard-layout-split-bind-and-trigger
    key-rebind-gui-text-override-pick-rejects-non-typable-key
    key-rebind-gui-keyboard-layout-disabled-output
    key-rebind-gui-keyboard-layout-split-disabled-targets
    key-rebind-gui-keyboard-layout-mouse-source-bind-and-trigger
    key-rebind-gui-keyboard-layout-mouse-trigger-label-mapping
    key-rebind-gui-keyboard-layout-xbutton-trigger-label-mapping
    key-rebind-gui-keyboard-layout-scroll-trigger-label-mapping
    key-rebind-gui-keyboard-layout-print-screen-label
    key-rebind-gui-keyboard-layout-scroll-source-popup-options
    key-rebind-gui-keyboard-layout-cursor-state-override
    key-rebind-gui-keyboard-layout-cursor-state-own-output
    key-rebind-gui-keyboard-layout-add-custom-bind-button
    key-rebind-gui-keyboard-layout-add-custom-bind-escape
    key-rebind-gui-keyboard-layout-remove-custom-bind-button
    key-rebind-gui-keyboard-layout-add-built-in-custom-bind-button
    key-rebind-gui-keyboard-layout-change-custom-input-picker
    key-rebind-gui-keyboard-layout-change-custom-input-capture
    key-rebind-gui-keyboard-layout-full-bind-scan-picker-runtime
    key-rebind-gui-keyboard-layout-full-bind-scan-picker-cannot-type
    key-rebind-gui-keyboard-layout-scan-picker-filter
    key-rebind-gui-keyboard-layout-scan-picker-reset-to-default
    config-load-fullscreen-stretch-repaired
    config-load-fullscreen-manual-dimensions-preserved
    config-load-fullscreen-relative-dimensions-preserved
    fullscreen-relative-external-resize-skips-stale-resend
    fullscreen-relative-os-wmsize-overrides-computed-dimensions
    fullscreen-relative-display-dimensions-follow-window-resize
    fullscreen-relative-gui-publish-preserves-recalculated-size
    config-load-preemptive-sync-existing-mode
    config-load-thin-min-width-enforced
    config-load-recover-from-bak
    config-load-recover-from-snapshot
    config-load-empty-file-reset-to-defaults
    config-load-binary-garbage-reset-to-defaults
    config-load-invalid-without-backup-kept-in-place
    config-load-snapshot-dedup
    config-load-stale-temp-files-removed
    config-load-interrupted-save-restored
    config-load-float-colors
    config-save-keeps-unreadable-file
    config-save-while-saving
    config-save-after-gui-close
    config-load-fullscreen-stretch-not-dirty
    config-load-instance-directory-unicode-path
    settings-upload-without-instance-directory
    settings-upload-hides-player
    config-load-browser-overlay-defaults
    config-load-window-overlay-defaults
    config-load-image-defaults
    config-load-hotkey-default-flags
    config-load-sensitivity-hotkey-default-flags
    config-old-behavior-round-trip
    config-old-behavior-swapped-mouse-buttons
    config-load-older-version-keeps-behavior
    config-defaults-have-no-old-behavior
    config-load-image-color-key-default-sensitivity
    config-load-window-overlay-color-key-default-sensitivity
    config-load-browser-overlay-color-key-default-sensitivity
    config-load-repairs-bundled-font
    config-load-unreadable-folder
    config-load-held-file
    mode-mirror-render-screen-anchors
    mode-mirror-render-viewport-anchors
    mode-mirror-render-screen-anchor-size-matrix
    mode-mirror-render-viewport-anchor-size-matrix
    mode-mirror-render-raw-output-dynamic-border-size
    mode-mirror-render-low-alpha-visibility
    mode-mirror-render-relative-stretching
    mode-mirror-render-transparent-output-border
    mode-eyezoom-slide-zoom-in
    cursor-trail-stamp-spacing
    cursor-trail-sprite-upright
    image-load-bottom-row-first
    gradient-stop-sort
    mode-mirror-group-render
    mode-mirror-group-relative-position-resolution
    mode-mirror-group-slide-unit-transition
    mode-mirror-transition-placement
    mode-removed-items-free-textures
    mode-border-corner-limit
    mode-window-overlay-render
    mode-window-overlay-render-resets-blend-equation
    mode-window-overlay-render-unbinds-sampler
    mode-window-overlay-hit-test-matches-render
    mode-window-overlay-follows-config
    mode-window-overlay-capture-schedule
    mode-window-overlay-retries-missing-buffers
    mode-window-overlay-busy-target
    mode-window-overlay-forwards-keys-once
    mode-image-size-unknown-until-loaded
    virtual-camera-timestamp
    editor-corner-drag
    editor-mirror-drag
    editor-selection-panel-position
    mode-mirror-capture-zone-resize
    mode-browser-overlay-render
    mode-image-overlay-render-png
    mode-image-overlay-render-mpeg
    video-odd-size-edges
    mode-ninjabrain-overlay-render
    render-ninjabrain-information-message-translation-spans
    render-ninjabrain-translated-glyphs
    gl-scoped-state-unbinds-sampler
    gl-texture-grid-restores-state
    gl-cursor-load-keeps-texture-binding
    rebind-indicator-renders-below-settings-gui
    rebind-indicator-follows-profile-switch
    config-error-gui
    profiler-unspecified-breakdown
    hook-present-viewport-ignores-bound-texture
    profiler-summary
    profiler-external-timing
    profiler-frame-averages
    profiler-exited-thread-lifetime
    image-load-outdated-decode-dropped
    ninjabrain-extreme-prediction-payload
    ninjabrain-keeps-newest-throws
    ninjabrain-invalid-address-reports-offline
    settings-gui-basic
    settings-gui-advanced
    settings-key-repeat-system-repeat-hides-local-controls
    settings-mouse-translation-prefers-live-viewport
    mode-switch-invalidates-latest-viewport-size
    mode-switch-posts-size-after-publish
    mode-transition-snapshot-lock
    settings-search-subcategory-filtering
    settings-search-specific-options
    settings-search-reset-on-close
    settings-font-picker-follows-config
    settings-close-releases-held-keys
    settings-masked-path-reset-on-close
    settings-tab-general-default
    settings-tab-other-default
    settings-tab-supporters-default
    settings-tab-modes-default
    settings-tab-mirrors-default
    settings-tab-images-default
    settings-tab-window-overlays-default
    settings-tab-browser-overlays-default
    settings-tab-hotkeys-default
    settings-tab-inputs-mouse-default
    settings-tab-inputs-keyboard-default
    settings-tab-settings-default
    settings-tab-appearance-default
    settings-tab-misc-default
    settings-tab-general-populated
    settings-tab-other-populated
    settings-tab-modes-populated
    settings-tab-mirrors-populated
    settings-tab-images-populated
    settings-tab-window-overlays-populated
    settings-tab-browser-overlays-populated
    settings-tab-hotkeys-populated
    settings-tab-inputs-mouse-populated
    settings-tab-inputs-keyboard-populated
    settings-tab-settings-populated
    settings-tab-appearance-populated
    settings-tab-misc-populated
    settings-tab-supporters-populated
    settings-tabs-keep-old-drawing
    settings-edits-fix-old-drawing
    vulkan-overlay-border-outside-rectangle
    vulkan-old-border-placement
    vulkan-mirror-capture
    vulkan-gradient-direction
    vulkan-rebind-indicator-corner
    vulkan-texture-sources
    vulkan-editor-drags-fix-old-drawing
    vulkan-obs-settings-gui-windows
    vulkan-overlay-exception-keeps-frame
    vulkan-window-overlay-anchors
    vulkan-image-browser-anchors
    vulkan-camera-releases-imports-before-unmap
    vulkan-gui-hotkey-poll-ignores-gaps
    vulkan-gui-hotkey-mouse-buttons
    vulkan-missed-by-toolscreen-warning
    vulkan-fake-driver-tracking
    vulkan-loader-before-toolscreen
    hook-input-override-record
    hook-game-texture-matches-render-size
    hook-present-blit-without-direct-state-access
    hook-blank-cursor
    hook-layer-child-process-stays-inert
    hook-game-window-tracking
    hook-viewport-before-first-frame
    hook-chained-window-procedure
    hook-confined-cursor-area
    hook-sdl-display-change-resends-mode-size
    hook-sdl-grabbed-mouse-stays-in-window
    hook-sdl-fullscreen-exit-restores-size
    hook-failure-keeps-others
    hook-second-copy
    profile-apply-fields-roundtrip
    profile-keeps-drawing-settings
    profile-profiles-config-roundtrip
    profile-name-validation
    profile-create-duplicate-delete
    profile-keeps-old-behavior
    profile-migrate
    profile-delete-guards
    profile-rename
    profile-selective-switch-shared-fallback
    profile-case-insensitive-collisions
    profile-recover-missing-metadata
    profile-write-protected-file
    profile-recover-damaged-profile-file
    profile-recover-damaged-metadata
    profile-backup-follows-rename-and-delete
    profile-unloaded-file-kept
    profile-directory-cannot-be-created
    profile-seed-from-old-config-migrates-once
    profile-active-file-removed
    profile-save-failure-keeps-dirty
    profile-exit-save-ignores-held-lock
    profile-switch-waits-for-background-save
    profile-switch-applies-runtime-state
    profile-sections-survive-dropped-metadata
    profile-sections-recorded-for-older-files
    profile-locked-metadata-kept
    profile-other-instance-metadata-merged
    profile-switch-keeps-shared-hotkey-targets
    profile-switch-requests-game-resize
    profile-async-save-skip-deleted-profile
    profile-switch-ninjabrain-async-stop
    profile-switch-ninjabrain-async-restart
    ninjabrain-offline-keeps-data-stale
    profile-switch-invalid-default-mode-fallback
    profile-switch-reader-mode-fallback
    profile-switch-concurrent-readers
    profile-switch-concurrent-lifecycle
    profile-switch-concurrent-metadata-rebuild
    profile-switch-concurrent-snapshot-writes
)

set(TOOLSCREEN_GUI_INTEGRATION_CASE_TIMEOUT_SECONDS 120)
set(TOOLSCREEN_GUI_INTEGRATION_GROUP_TIMEOUT_SECONDS 300)

foreach(test_case IN LISTS TOOLSCREEN_GUI_INTEGRATION_TEST_CASES)
    string(REPLACE "-" "_" test_name_suffix "${test_case}")
    add_test(
        NAME toolscreen_integration_${test_name_suffix}
        COMMAND $<TARGET_FILE:toolscreen_gui_integration_tests> ${test_case}
    )
    set_tests_properties(
        toolscreen_integration_${test_name_suffix}
        PROPERTIES TIMEOUT ${TOOLSCREEN_GUI_INTEGRATION_CASE_TIMEOUT_SECONDS}
    )
    # The rebind cases hold Shift or Caps Lock through SetKeyboardState. Windows carries that state across processes
    # through the foreground input queue, so two of these cases running at once read each other's modifiers.
    if(test_case MATCHES "^(key-rebind-|key-repeat-|hotkey-runtime-)")
        set_tests_properties(toolscreen_integration_${test_name_suffix} PROPERTIES RESOURCE_LOCK toolscreen_keyboard_state)
    endif()
endforeach()

set(TOOLSCREEN_GUI_INTEGRATION_TEST_GROUPS
    config
    rebind
    render
    settings-and-ui
    logs-and-profiles
)

foreach(test_group IN LISTS TOOLSCREEN_GUI_INTEGRATION_TEST_GROUPS)
    string(REPLACE "-" "_" test_group_suffix "${test_group}")
    add_test(
        NAME toolscreen_integration_group_${test_group_suffix}
        COMMAND $<TARGET_FILE:toolscreen_gui_integration_tests> --run-group ${test_group}
    )
    set_tests_properties(
        toolscreen_integration_group_${test_group_suffix}
        PROPERTIES
            LABELS "gui-integration;group;${test_group}"
            TIMEOUT ${TOOLSCREEN_GUI_INTEGRATION_GROUP_TIMEOUT_SECONDS}
    )
    if(test_group STREQUAL "rebind")
        set_tests_properties(toolscreen_integration_group_${test_group_suffix} PROPERTIES RESOURCE_LOCK toolscreen_keyboard_state)
    endif()
endforeach()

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

add_executable(toolscreen_path_sanitize_tests
    tests/path_sanitize_tests.cpp
)

add_executable(toolscreen_startup_lifecycle_tests
    tests/startup_lifecycle_tests.cpp
    src/hooks/glfw_module.cpp
)
target_include_directories(toolscreen_startup_lifecycle_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(toolscreen_startup_lifecycle_tests PRIVATE UNICODE _UNICODE NOMINMAX)

# Stand-in GLFW that the startup tests load under different file names.
add_library(toolscreen_fake_glfw SHARED tests/fake_glfw.cpp)
toolscreen_configure_target_outputs(toolscreen_fake_glfw)
add_dependencies(toolscreen_startup_lifecycle_tests toolscreen_fake_glfw)
add_dependencies(toolscreen_gui_integration_tests toolscreen_fake_glfw)

# Stand-in lwjgl.dll and jvm.dll for the startup tests.
add_library(toolscreen_fake_lwjgl SHARED tests/fake_lwjgl.cpp)
target_include_directories(toolscreen_fake_lwjgl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
toolscreen_configure_target_outputs(toolscreen_fake_lwjgl)
add_dependencies(toolscreen_startup_lifecycle_tests toolscreen_fake_lwjgl)

# Stand-in vulkan-1.dll. It has its own folder so that no other test loads it instead of the real one.
add_library(toolscreen_fake_vulkan_loader SHARED tests/fake_vulkan_loader.cpp)
target_include_directories(toolscreen_fake_vulkan_loader PRIVATE ${vulkan_headers_SOURCE_DIR}/include)
set_target_properties(toolscreen_fake_vulkan_loader PROPERTIES
    OUTPUT_NAME vulkan-1
    RUNTIME_OUTPUT_DIRECTORY "${TOOLSCREEN_ARTIFACT_ROOT}/$<CONFIG>/fake_vulkan"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>/fake_vulkan"
)
add_dependencies(toolscreen_gui_integration_tests toolscreen_fake_vulkan_loader)

if(MSVC)
    target_compile_options(toolscreen_startup_lifecycle_tests PRIVATE /W3 /MP /EHsc)
endif()

toolscreen_configure_target_outputs(toolscreen_startup_lifecycle_tests)
toolscreen_enable_release_symbols(toolscreen_startup_lifecycle_tests)

foreach(test_case IN ITEMS
    glfw_destroy_recreate_rejects_stale_replay
    late_glfw_discovery_does_not_classify_bootstrap_wgl
    sdl_destroy_recreate_rejects_stale_window
    late_sdl_discovery_accepts_owned_opengl_window
    sdl_relative_mouse_mode_defers_while_gui_open
    opengl_latches_only_after_initialization
    vulkan_rejects_missing_exact_window
    vulkan_teardown_waits_for_recording
    renamed_glfw_is_found_from_the_game_window
    glfw_that_owns_the_game_window_wins
    lwjgl_thread_calls_stay_off_until_it_is_ready
    lwjgl_already_loaded_is_only_guarded_while_not_ready
    lwjgl_guard_works_with_two_users_and_unload)
    add_test(NAME toolscreen_startup_lifecycle_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_startup_lifecycle_tests> --run ${test_case})
endforeach()

target_include_directories(toolscreen_path_sanitize_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(toolscreen_path_sanitize_tests PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    target_compile_options(toolscreen_path_sanitize_tests PRIVATE
        /W3
        /MP
        /EHsc
    )
endif()

target_link_libraries(toolscreen_path_sanitize_tests PRIVATE
    shell32
    shlwapi
    ole32
)

toolscreen_configure_target_outputs(toolscreen_path_sanitize_tests)
toolscreen_enable_release_symbols(toolscreen_path_sanitize_tests)

set(TOOLSCREEN_PATH_SANITIZE_TEST_CASES
    home_prefix_collapses_to_tilde
    home_prefix_exact_match_collapses
    mid_string_users_occurrence_masked
    case_insensitive_on_drive_and_users
    non_home_path_untouched
    empty_string_passthrough
    home_prefix_does_not_partial_match_segment
    utf8_overload_uses_resolved_home
    filename_from_windows_path
    filename_from_forward_slash_path
    filename_no_separator_passthrough
    filename_empty_passthrough
    account_arguments_hidden
    account_arguments_hidden_when_quoted
    account_arguments_hidden_in_log_text
    other_text_keeps_account_words
    player_found
    player_hidden
    player_with_ordinary_name_hidden
)

foreach(test_case IN LISTS TOOLSCREEN_PATH_SANITIZE_TEST_CASES)
    add_test(
        NAME toolscreen_path_sanitize_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_path_sanitize_tests> --run ${test_case}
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
)

foreach(test_case IN LISTS TOOLSCREEN_EXPRESSION_PARSER_TEST_CASES)
    add_test(
        NAME toolscreen_expression_parser_${test_case}
        COMMAND $<TARGET_FILE:toolscreen_expression_parser_tests> --run ${test_case}
    )
endforeach()

# Injects DLLs into a running game the same way EasyInjectBundled does; used by scripts/game_tests/run_game_tests.ps1.
add_executable(toolscreen_game_test_injector tests/game/injector/game_test_injector.cpp)
target_compile_definitions(toolscreen_game_test_injector PRIVATE UNICODE _UNICODE NOMINMAX)
toolscreen_configure_target_outputs(toolscreen_game_test_injector)

# Stand-in third-party overlay that detours wglSwapBuffers with its own MinHook, for the hook-chain game test.
add_library(toolscreen_game_test_overlay SHARED tests/game/overlay/game_test_overlay.cpp)
target_compile_definitions(toolscreen_game_test_overlay PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(toolscreen_game_test_overlay PRIVATE Toolscreen::minhook ntdll)
set_target_properties(toolscreen_game_test_overlay PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
toolscreen_configure_target_outputs(toolscreen_game_test_overlay)

# In-game tests against real Minecraft dev clients (see tests/game/README.md). They are named
# toolscreen_integration_* so CI's ctest run skips them; run locally with:
#   ctest --preset debug -R toolscreen_integration_game --output-on-failure
find_program(TOOLSCREEN_POWERSHELL_EXECUTABLE NAMES powershell pwsh)
if(TOOLSCREEN_POWERSHELL_EXECUTABLE)
    foreach(game_test_spec IN ITEMS "1.16.1:opengl" "26.3:opengl" "26.3:vulkan")
        string(REPLACE ":" ";" game_test_parts "${game_test_spec}")
        list(GET game_test_parts 0 game_test_version)
        list(GET game_test_parts 1 game_test_backend)
        string(REPLACE "." "_" game_test_version_id "${game_test_version}")
        add_test(
            NAME toolscreen_integration_game_${game_test_version_id}_${game_test_backend}
            COMMAND ${TOOLSCREEN_POWERSHELL_EXECUTABLE} -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/game_tests/run_game_tests.ps1"
                -MinecraftVersion ${game_test_version} -GraphicsBackend ${game_test_backend} -Configuration $<CONFIG>
                -BuildDir "${CMAKE_BINARY_DIR}"
        )
        set_tests_properties(toolscreen_integration_game_${game_test_version_id}_${game_test_backend} PROPERTIES
            TIMEOUT 1800
            RUN_SERIAL TRUE
        )
    endforeach()
    # Close the game normally (so DLL_PROCESS_DETACH runs) and require a clean, prompt exit, including when a
    # thread that process exit kills was holding the log file lock. Runs on every in-game client.
    foreach(game_test_spec IN ITEMS "1.16.1:opengl" "26.3:opengl" "26.3:vulkan")
        string(REPLACE ":" ";" game_test_parts "${game_test_spec}")
        list(GET game_test_parts 0 game_test_version)
        list(GET game_test_parts 1 game_test_backend)
        string(REPLACE "." "_" game_test_version_id "${game_test_version}")
        foreach(game_test_exit_mode IN ITEMS plain log_lock)
            set(game_test_name toolscreen_integration_game_${game_test_version_id}_${game_test_backend}_exit_${game_test_exit_mode})
            add_test(
                NAME ${game_test_name}
                COMMAND ${TOOLSCREEN_POWERSHELL_EXECUTABLE} -NoProfile -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/game_tests/run_game_tests.ps1"
                    -MinecraftVersion ${game_test_version} -GraphicsBackend ${game_test_backend} -Configuration $<CONFIG>
                    -BuildDir "${CMAKE_BINARY_DIR}"
                    -Filter startup.version -ExitMode ${game_test_exit_mode}
            )
            set_tests_properties(${game_test_name} PROPERTIES
                TIMEOUT 1800
                RUN_SERIAL TRUE
            )
        endforeach()
    endforeach()
    # Config fixtures, run on every in-game client:
    #   config_error   - a config.toml that cannot be loaded or restored must show the error screen.
    #   config_restore - a corrupt config.toml beside a good launch snapshot must be restored silently.
    foreach(game_test_spec IN ITEMS "1.16.1:opengl" "26.3:opengl" "26.3:vulkan")
        string(REPLACE ":" ";" game_test_parts "${game_test_spec}")
        list(GET game_test_parts 0 game_test_version)
        list(GET game_test_parts 1 game_test_backend)
        string(REPLACE "." "_" game_test_version_id "${game_test_version}")
        set(game_test_prefix toolscreen_integration_game_${game_test_version_id}_${game_test_backend})
        add_test(
            NAME ${game_test_prefix}_config_error
            COMMAND ${TOOLSCREEN_POWERSHELL_EXECUTABLE} -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/game_tests/run_game_tests.ps1"
                -MinecraftVersion ${game_test_version} -GraphicsBackend ${game_test_backend} -Configuration $<CONFIG>
                -BuildDir "${CMAKE_BINARY_DIR}"
                -Filter "startup.,config.load_error_screen"
                -RequiredTests "config.load_error_screen"
                -ConfigFixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/fixtures/broken_config.toml"
        )
        add_test(
            NAME ${game_test_prefix}_config_restore
            COMMAND ${TOOLSCREEN_POWERSHELL_EXECUTABLE} -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/game_tests/run_game_tests.ps1"
                -MinecraftVersion ${game_test_version} -GraphicsBackend ${game_test_backend} -Configuration $<CONFIG>
                -BuildDir "${CMAKE_BINARY_DIR}"
                -Filter "startup.,render.frames_hooked,config.recovered_from_backup"
                -RequiredTests "config.recovered_from_backup"
                -ConfigFixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/fixtures/corrupt_config_with_backup"
        )
        set_tests_properties(${game_test_prefix}_config_error ${game_test_prefix}_config_restore PROPERTIES
            TIMEOUT 1800
            RUN_SERIAL TRUE
        )
    endforeach()
endif()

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

