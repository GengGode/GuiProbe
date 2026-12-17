add_executable(guiprobe main.cpp)
set_cxx_compile_options(guiprobe)
target_include_directories(guiprobe PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(guiprobe PRIVATE guiprobe.interface)

