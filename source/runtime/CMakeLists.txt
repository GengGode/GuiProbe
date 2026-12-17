add_library(guiprobe.runtime INTERFACE)
target_link_libraries(guiprobe.runtime INTERFACE
    guiprobe.interface
    meojson::meojson
    PNG::PNG
    ZLIB::ZLIB
    glad::glad
    opengl32
    user32
    gdi32
)

