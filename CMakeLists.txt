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

project(Toolscreen VERSION ${TOOLSCREEN_VERSION} LANGUAGES C CXX)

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

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    enable_language(RC)
    include(cmake/windows.cmake)
elseif(APPLE)
    enable_language(OBJCXX)
    enable_language(ASM)
    include(cmake/macos.cmake)
else()
    message(FATAL_ERROR "Toolscreen only supports Windows and macOS builds.")
endif()
