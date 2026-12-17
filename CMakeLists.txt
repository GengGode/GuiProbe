cmake_minimum_required(VERSION 3.25)

include(cmake/vcpkg_env.cmake)

project(GuiProbe LANGUAGES CXX)

include(CTest)
include(cmake/project_setting.cmake)
include(cmake/auto_increment_version.cmake)
auto_generate_version("${CMAKE_SOURCE_DIR}/.version" "${CMAKE_SOURCE_DIR}/.build_version")

if(NOT WIN32)
    message(FATAL_ERROR "GuiProbe currently supports Windows only.")
endif()

find_package(meojson CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(TBB CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

add_subdirectory(source)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
