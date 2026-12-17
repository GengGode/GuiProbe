# vcpkg configuration. This file must be included before project().
#
# Local configuration files in the project root override environment variables:
#   .vcpkg-root
#   .vcpkg-target-triplet
#   .vcpkg-host-triplet
#   .vcpkg-binary-sources
#   .vcpkg-overlay-ports
#
# If VCPKG_ROOT is not configured, this file does nothing: no toolchain is selected
# and no install is requested. After project() and all find_package() calls have
# succeeded, call vcpkg_record_dependencies() so the next configure can skip
# running vcpkg install while vcpkg.json is unchanged.

set(_vcpkg_active OFF)

function(_vcpkg_read_first_line path out_var)
    set(content "")
    if(EXISTS "${path}")
        file(STRINGS "${path}" content LIMIT_COUNT 1)
        string(STRIP "${content}" content)
    endif()
    set(${out_var} "${content}" PARENT_SCOPE)
endfunction()

_vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-root" _vcpkg_local_root)
if(_vcpkg_local_root)
    set(ENV{VCPKG_ROOT} "${_vcpkg_local_root}")
    message(STATUS "VCPKG_ROOT: ${_vcpkg_local_root} (from .vcpkg-root)")
elseif(DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    message(STATUS "VCPKG_ROOT: $ENV{VCPKG_ROOT} (from environment)")
else()
    message(STATUS "VCPKG_ROOT is not set, skipping vcpkg setup")
endif()

if(_vcpkg_local_root OR (DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL ""))
    set(_vcpkg_active ON)

    _vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-target-triplet" _vcpkg_target_triplet)
    if(_vcpkg_target_triplet)
        set(ENV{VCPKG_TARGET_TRIPLET} "${_vcpkg_target_triplet}")
    elseif(NOT DEFINED ENV{VCPKG_TARGET_TRIPLET} OR "$ENV{VCPKG_TARGET_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_TARGET_TRIPLET} "x64-windows-static-md")
    endif()
    _vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-host-triplet" _vcpkg_host_triplet)
    if(_vcpkg_host_triplet)
        set(ENV{VCPKG_HOST_TRIPLET} "${_vcpkg_host_triplet}")
    elseif(NOT DEFINED ENV{VCPKG_HOST_TRIPLET} OR "$ENV{VCPKG_HOST_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_HOST_TRIPLET} "x64-windows")
    endif()

    foreach(pair IN ITEMS "VCPKG_BINARY_SOURCES;.vcpkg-binary-sources" "VCPKG_OVERLAY_PORTS;.vcpkg-overlay-ports")
        list(GET pair 0 var_name)
        list(GET pair 1 file_name)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${file_name}")
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${file_name}" content)
            string(STRIP "${content}" content)
            set(ENV{${var_name}} "${content}")
        endif()
    endforeach()

    if(NOT CMAKE_TOOLCHAIN_FILE)
        if(DEFINED ENV{CMAKE_TOOLCHAIN_FILE} AND NOT "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL "")
            set(CMAKE_TOOLCHAIN_FILE "$ENV{CMAKE_TOOLCHAIN_FILE}" CACHE FILEPATH "External toolchain file")
        else()
            file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" _vcpkg_toolchain_file)
            if(NOT EXISTS "${_vcpkg_toolchain_file}")
                message(FATAL_ERROR "vcpkg toolchain not found: ${_vcpkg_toolchain_file}")
            endif()
            set(CMAKE_TOOLCHAIN_FILE "${_vcpkg_toolchain_file}" CACHE FILEPATH "vcpkg toolchain file")
        endif()
    endif()

    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "Use vcpkg manifest mode" FORCE)
    set(VCPKG_APPLOCAL_DEPS ON CACHE BOOL "Copy dependent DLLs next to binaries" FORCE)
    set(VCPKG_INSTALLED_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed" CACHE PATH "Installed vcpkg packages" FORCE)
    set(VCPKG_TARGET_TRIPLET "$ENV{VCPKG_TARGET_TRIPLET}" CACHE STRING "vcpkg target triplet" FORCE)
    set(VCPKG_HOST_TRIPLET "$ENV{VCPKG_HOST_TRIPLET}" CACHE STRING "vcpkg host triplet" FORCE)
    set(VCPKG_MANIFEST_DIR "${CMAKE_SOURCE_DIR}" CACHE PATH "Directory containing vcpkg.json")

    set(_vcpkg_manifest "${VCPKG_MANIFEST_DIR}/vcpkg.json")
    set(_vcpkg_status "${VCPKG_INSTALLED_DIR}/vcpkg/status")
    set(_vcpkg_state "${CMAKE_BINARY_DIR}/vcpkg-installed-manifest.json")
    if(EXISTS "${_vcpkg_manifest}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_vcpkg_manifest}")
    endif()

    # Skip the install when the installed tree exists and the manifest content is
    # the same as the one recorded after the last successful installation. Overlay
    # contents are intentionally not tracked; delete the build directory to reinstall.
    set(_vcpkg_install ON)
    if(EXISTS "${_vcpkg_state}"
       AND EXISTS "${_vcpkg_status}"
       AND EXISTS "${_vcpkg_manifest}"
       AND IS_DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
        file(READ "${_vcpkg_manifest}" _vcpkg_manifest_content)
        file(READ "${_vcpkg_state}" _vcpkg_recorded_content)
        if(_vcpkg_manifest_content STREQUAL _vcpkg_recorded_content)
            set(_vcpkg_install OFF)
            message(STATUS "vcpkg dependencies unchanged, skipping install")
        endif()
    endif()
    set(VCPKG_MANIFEST_INSTALL "${_vcpkg_install}" CACHE BOOL "Install manifest dependencies during configure" FORCE)
    if(_vcpkg_install)
        file(REMOVE "${_vcpkg_state}")
    endif()
endif()

# Call after project() and after all find_package() calls have succeeded.
function(vcpkg_record_dependencies)
    if(NOT _vcpkg_active)
        return()
    endif()
    if(_vcpkg_install AND EXISTS "${_vcpkg_manifest}" AND EXISTS "${_vcpkg_status}")
        file(READ "${_vcpkg_manifest}" _vcpkg_manifest_content)
        file(WRITE "${_vcpkg_state}" "${_vcpkg_manifest_content}")
        message(STATUS "vcpkg dependencies recorded in ${_vcpkg_state}")
    endif()
endfunction()

