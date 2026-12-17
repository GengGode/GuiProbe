cmake_minimum_required(VERSION 3.25)

include(cmake/vcpkg_env.cmake)

project(GuiProbe LANGUAGES CXX)

include(CTest)
include(cmake/project_setting.cmake)

# Project version: read .version, then generate the CLI header into the build tree.
file(STRINGS "${CMAKE_SOURCE_DIR}/.version" GUIPROBE_VERSION LIMIT_COUNT 1)
string(STRIP "${GUIPROBE_VERSION}" GUIPROBE_VERSION)
if(NOT GUIPROBE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR ".version must contain MAJOR.MINOR.PATCH, got '${GUIPROBE_VERSION}'")
endif()
set(GUIPROBE_BUILD_VERSION "${GUIPROBE_VERSION}")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE _guiprobe_git_hash
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --abbrev-ref HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE _guiprobe_git_branch
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" diff-index --quiet HEAD --
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE _guiprobe_git_dirty)
    if(_guiprobe_git_hash)
        set(GUIPROBE_BUILD_VERSION "${_guiprobe_git_branch}-${_guiprobe_git_hash}")
        if(NOT _guiprobe_git_dirty EQUAL 0)
            string(APPEND GUIPROBE_BUILD_VERSION "-dirty")
        endif()
    endif()
endif()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
configure_file("${CMAKE_SOURCE_DIR}/source/cli/version.h.in" "${CMAKE_BINARY_DIR}/generated/guiprobe_version.h" @ONLY)
message(STATUS "GuiProbe version: ${GUIPROBE_VERSION} (${GUIPROBE_BUILD_VERSION})")

if(NOT WIN32)
    message(FATAL_ERROR "GuiProbe currently supports Windows only.")
endif()

find_package(meojson CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(glad CONFIG REQUIRED)
vcpkg_record_dependencies()

add_subdirectory(source)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
