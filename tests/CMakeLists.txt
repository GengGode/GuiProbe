function(gui_add_test name)
    add_executable(${name}_test ${name}.cpp)
    set_cxx_compile_options(${name}_test)
    target_link_libraries(${name}_test PRIVATE guiprobe.interface ${ARGN})
    add_test(NAME ${name} COMMAND ${name}_test)
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
endfunction()

# 端到端验收脚本 tests/e2e.py 不在 CTest 中注册，按 README 手动运行，避免配置阶段查找 Python。
gui_add_test(wire)
gui_add_test(png PNG::PNG ZLIB::ZLIB)
gui_add_test(transport meojson::meojson)
set_tests_properties(transport PROPERTIES ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/transport-registry")

gui_add_test(offscreen glad::glad opengl32 user32 gdi32)
set_tests_properties(offscreen PROPERTIES SKIP_RETURN_CODE 77)

gui_add_test(persistent guiprobe.runtime guiprobe.client)
set_tests_properties(persistent PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/persistent-registry")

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

add_executable(reference_runtime_test reference_runtime.cpp)
set_cxx_compile_options(reference_runtime_test)
target_link_libraries(reference_runtime_test PRIVATE guiprobe.interface meojson::meojson PNG::PNG ZLIB::ZLIB glad::glad opengl32 user32 gdi32 shell32 dwmapi)
foreach(reference_runtime_mode window embedded texture offscreen async)
    add_test(NAME reference_${reference_runtime_mode} COMMAND reference_runtime_test ${reference_runtime_mode})
    set_tests_properties(reference_${reference_runtime_mode} PROPERTIES TIMEOUT 90)
endforeach()

add_executable(reference_probe_test reference_probe.cpp)
set_cxx_compile_options(reference_probe_test)
target_link_libraries(reference_probe_test PRIVATE guiprobe.client PNG::PNG ZLIB::ZLIB glad::glad opengl32 user32 gdi32 shell32 dwmapi)
add_test(NAME reference_probe COMMAND reference_probe_test)
set_tests_properties(reference_probe PROPERTIES TIMEOUT 90
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/reference-probe-registry")
add_test(NAME reference_probe_window COMMAND reference_probe_test window)
set_tests_properties(reference_probe_window PROPERTIES TIMEOUT 90
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/reference-probe-window-registry")
add_test(NAME reference_probe_texture COMMAND reference_probe_test texture)
set_tests_properties(reference_probe_texture PROPERTIES TIMEOUT 90
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/reference-probe-texture-registry")
add_test(NAME reference_probe_hidden COMMAND reference_probe_test hidden)
set_tests_properties(reference_probe_hidden PROPERTIES TIMEOUT 90
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/reference-probe-hidden-registry")
add_test(NAME reference_probe_isolation COMMAND reference_probe_test isolation)
set_tests_properties(reference_probe_isolation PROPERTIES TIMEOUT 90
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/reference-probe-isolation-registry")
