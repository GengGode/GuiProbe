add_executable(guiprobe_demo demo.cpp)
set_cxx_compile_options(guiprobe_demo)
target_link_libraries(guiprobe_demo PRIVATE guiprobe.runtime)

