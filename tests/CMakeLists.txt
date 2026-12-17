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
        RESULT_VARIABLE _gui_pillow_result
        OUTPUT_QUIET ERROR_QUIET)
    if(_gui_pillow_result EQUAL 0)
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
