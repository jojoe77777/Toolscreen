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
                # With /DEBUG the linker keeps code that nothing uses. ICF would put wrong names into stack traces.
                $<$<CONFIG:Release>:/OPT:REF,NOICF>
                $<$<CONFIG:MinSizeRel>:/OPT:REF,NOICF>
            )
        endif()
    endif()
endfunction()

include(FetchContent)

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

FetchContent_GetProperties(vulkan_headers)
if(NOT vulkan_headers_POPULATED)
    FetchContent_Populate(vulkan_headers)
endif()

set(TOOLSCREEN_IMGUI_DIR "${imgui_SOURCE_DIR}")

set(TOOLSCREEN_IMGUI_CORE_SOURCES
    ${TOOLSCREEN_IMGUI_DIR}/imgui.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_draw.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_tables.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_widgets.cpp
    ${TOOLSCREEN_IMGUI_DIR}/imgui_demo.cpp
    ${TOOLSCREEN_IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
)

set(TOOLSCREEN_IMGUI_INCLUDE_DIRS
    ${TOOLSCREEN_IMGUI_DIR}
    ${TOOLSCREEN_IMGUI_DIR}/backends
    ${TOOLSCREEN_IMGUI_DIR}/misc/cpp
    ${vulkan_headers_SOURCE_DIR}/include
)

set(TOOLSCREEN_SHARED_MODULE_DIRS
    bootstrap
    common
    config
    features
    gui
    gui/tabs
    input
    platform
    render
    render/vulkan
    runtime
    testing
    third_party
    window
)

# Lists the files of the given folders below src/, without subfolders.
function(toolscreen_glob_modules sources_variable headers_variable)
    set(sources)
    set(headers)

    foreach(module_dir IN LISTS ARGN)
        file(GLOB module_sources CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.cpp"
        )
        file(GLOB module_headers CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/${module_dir}/*.inl"
        )

        list(APPEND sources ${module_sources})
        list(APPEND headers ${module_headers})
    endforeach()

    list(REMOVE_DUPLICATES sources)
    list(REMOVE_DUPLICATES headers)
    set(${sources_variable} ${sources} PARENT_SCOPE)
    set(${headers_variable} ${headers} PARENT_SCOPE)
endfunction()
