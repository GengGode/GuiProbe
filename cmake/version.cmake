# Reads .version and generates build/.../generated/guiprobe_version.h.
# The source tree is never modified by a configure run.
function(gui_configure_version)
    set(version_file "${CMAKE_SOURCE_DIR}/.version")
    set(version_string "0.1.0")
    if(EXISTS "${version_file}")
        file(READ "${version_file}" version_string)
        string(STRIP "${version_string}" version_string)
    endif()
    if(NOT version_string MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR ".version must contain MAJOR.MINOR.PATCH, got '${version_string}'")
    endif()

    find_package(Git QUIET)
    set(build_version "${version_string}")
    if(GIT_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            OUTPUT_VARIABLE git_hash
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --abbrev-ref HEAD
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            OUTPUT_VARIABLE git_branch
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" diff-index --quiet HEAD --
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            RESULT_VARIABLE git_dirty)
        if(git_hash)
            set(build_version "${git_branch}-${git_hash}")
            if(NOT git_dirty EQUAL 0)
                string(APPEND build_version "-dirty")
            endif()
        endif()
    endif()

    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${CMAKE_BINARY_DIR}/generated/guiprobe_version.h"
        "#pragma once\n"
        "#define GUIPROBE_VERSION \"${version_string}\"\n"
        "#define GUIPROBE_BUILD_VERSION \"${build_version}\"\n")
    message(STATUS "GuiProbe version: ${version_string} (${build_version})")
    set(GUIPROBE_VERSION_STRING "${version_string}" PARENT_SCOPE)
    set(GUIPROBE_BUILD_VERSION_STRING "${build_version}" PARENT_SCOPE)
endfunction()

