add_executable(guiprobe main.cpp)
set_cxx_compile_options(guiprobe)
target_compile_definitions(guiprobe PRIVATE
    GUIPROBE_VERSION="${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")
target_link_libraries(guiprobe PRIVATE guiprobe.client)
