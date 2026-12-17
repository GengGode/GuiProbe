function(gui_add_test name)
    add_executable(${name}_test ${name}.cpp)
    set_cxx_compile_options(${name}_test)
    target_link_libraries(${name}_test PRIVATE guiprobe.interface ${ARGN})
    add_test(NAME ${name} COMMAND ${name}_test)
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
endfunction()

if(NOT Python3_EXECUTABLE AND DEFINED ENV{GUIPROBE_PYTHON})
    set(Python3_EXECUTABLE "$ENV{GUIPROBE_PYTHON}" CACHE FILEPATH "Python interpreter for tests" FORCE)
endif()

gui_add_test(wire)
gui_add_test(png PNG::PNG ZLIB::ZLIB)
gui_add_test(transport meojson::meojson)
set_tests_properties(transport PROPERTIES ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/transport-registry")

gui_add_test(offscreen glad::glad opengl32 user32 gdi32)
set_tests_properties(offscreen PROPERTIES SKIP_RETURN_CODE 77)

gui_add_test(persistent guiprobe.runtime guiprobe.client)
set_tests_properties(persistent PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/persistent-registry")

find_package(Python3 3.10 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c "import PIL"
        RESULT_VARIABLE pillow_import_result
        OUTPUT_QUIET ERROR_QUIET)
    if(pillow_import_result EQUAL 0)
        add_test(NAME e2e COMMAND Python3::Interpreter
            "${CMAKE_CURRENT_SOURCE_DIR}/e2e.py"
            $<TARGET_FILE:guiprobe_demo>
            $<TARGET_FILE:guiprobe>
            "${CMAKE_CURRENT_BINARY_DIR}/evidence")
        set_tests_properties(e2e PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE
            ENVIRONMENT "PYTHONUTF8=1")
    else()
        message(WARNING "Python found but Pillow is missing; e2e test is not registered")
    endif()
else()
    message(WARNING "Python 3.10+ was not found; e2e test is not registered")
endif()

add_executable(standalone_off_test standalone_off.cpp standalone_off_helper.cpp)
set_cxx_compile_options(standalone_off_test)
target_compile_definitions(standalone_off_test PRIVATE GUIPROBE_ENABLE=0)
target_link_libraries(standalone_off_test PRIVATE guiprobe.interface glad::glad opengl32 user32 gdi32)
add_test(NAME standalone_off COMMAND standalone_off_test)
set_tests_properties(standalone_off PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)

add_executable(standalone_on_test standalone_on.cpp standalone_on_helper.cpp)
set_cxx_compile_options(standalone_on_test)
target_link_libraries(standalone_on_test PRIVATE guiprobe.runtime guiprobe.client glad::glad)
add_test(NAME standalone_on COMMAND standalone_on_test)
set_tests_properties(standalone_on PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/standalone-registry")

gui_add_test(embedded guiprobe.runtime guiprobe.client)
set_tests_properties(embedded PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/embedded-registry")

gui_add_test(interface guiprobe.runtime)
set_tests_properties(interface PROPERTIES TIMEOUT 30)

set(gui_single_header "${CMAKE_BINARY_DIR}/generated/guiprobe.h")
file(GLOB_RECURSE gui_interface_headers CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/source/interface/guiprobe/*.h"
    "${CMAKE_SOURCE_DIR}/source/interface/guiprobe/*.inl")
add_custom_command(
    OUTPUT "${gui_single_header}"
    COMMAND "${CMAKE_COMMAND}"
        "-Damalgamate_entry=${CMAKE_SOURCE_DIR}/source/interface/guiprobe/runtime_visualizer.h"
        "-Damalgamate_output=${gui_single_header}"
        -P "${CMAKE_SOURCE_DIR}/cmake/amalgamate.cmake"
    DEPENDS "${CMAKE_SOURCE_DIR}/cmake/amalgamate.cmake" ${gui_interface_headers}
    COMMENT "生成单头文件 guiprobe.h"
    VERBATIM)
add_custom_target(guiprobe_single_header DEPENDS "${gui_single_header}")

add_executable(single_header_test single_header.cpp)
set_cxx_compile_options(single_header_test)
target_include_directories(single_header_test PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(single_header_test PRIVATE guiprobe.runtime)
add_dependencies(single_header_test guiprobe_single_header)
add_test(NAME single_header COMMAND single_header_test)
set_tests_properties(single_header PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/single-header-registry")

add_executable(single_header_off_test single_header.cpp)
set_cxx_compile_options(single_header_off_test)
target_compile_definitions(single_header_off_test PRIVATE GUIPROBE_ENABLE=0)
target_include_directories(single_header_off_test PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(single_header_off_test PRIVATE glad::glad opengl32 user32 gdi32 TBB::tbb spdlog::spdlog)
add_dependencies(single_header_off_test guiprobe_single_header)
add_test(NAME single_header_off COMMAND single_header_off_test)
set_tests_properties(single_header_off PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
