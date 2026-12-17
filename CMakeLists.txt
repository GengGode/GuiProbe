cmake_minimum_required(VERSION 3.25)

include(cmake/vcpkg_env.cmake)

project(GuiProbe VERSION 0.1.0 LANGUAGES CXX)

include(CTest)
include(cmake/project_setting.cmake)
include(cmake/version.cmake)
gui_configure_version()

if(NOT WIN32)
    message(FATAL_ERROR "GuiProbe currently supports Windows only.")
endif()

find_package(meojson CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(glad CONFIG REQUIRED)
gui_record_vcpkg_dependencies()

add_subdirectory(source)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

