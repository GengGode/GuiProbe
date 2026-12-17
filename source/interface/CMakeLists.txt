add_library(guiprobe.interface INTERFACE)

target_include_directories(guiprobe.interface INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>)
target_compile_features(guiprobe.interface INTERFACE cxx_std_20)
target_compile_definitions(guiprobe.interface INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(guiprobe.interface INTERFACE TBB::tbb spdlog::spdlog)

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

add_library(guiprobe.client INTERFACE)
target_link_libraries(guiprobe.client INTERFACE guiprobe.interface meojson::meojson)
