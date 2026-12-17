function(gui_add_test name)
    add_executable(${name}_test ${name}.cpp)
    set_cxx_compile_options(${name}_test)
    target_link_libraries(${name}_test PRIVATE guiprobe.interface ${ARGN})
    add_test(NAME ${name} COMMAND ${name}_test)
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
endfunction()

gui_add_test(wire)
gui_add_test(png PNG::PNG ZLIB::ZLIB)
gui_add_test(transport meojson::meojson)
set_tests_properties(transport PROPERTIES ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/transport-registry")

gui_add_test(offscreen glad::glad opengl32 user32 gdi32)
set_tests_properties(offscreen PROPERTIES SKIP_RETURN_CODE 77)

gui_add_test(persistent guiprobe.runtime guiprobe.client)
set_tests_properties(persistent PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GUIPROBE_REGISTRY_DIR=${CMAKE_CURRENT_BINARY_DIR}/persistent-registry")
