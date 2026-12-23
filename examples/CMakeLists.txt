add_executable(guiprobe_demo demo.cpp)
set_cxx_compile_options(guiprobe_demo)
target_link_libraries(guiprobe_demo PRIVATE guiprobe.runtime)

# 直接使用 tests/reference_runtime 下的参考运行时头文件，不链接 GuiProbe 运行时库。
add_executable(guiprobe_color_game color_block_game.cpp)
set_cxx_compile_options(guiprobe_color_game)
target_include_directories(guiprobe_color_game PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_link_libraries(guiprobe_color_game PRIVATE
    guiprobe.interface
    meojson::meojson
    PNG::PNG
    ZLIB::ZLIB
    glad::glad
    opengl32
    user32
    gdi32
    shell32
    dwmapi
)
