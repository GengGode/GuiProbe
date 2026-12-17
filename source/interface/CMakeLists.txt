add_library(guiprobe.interface INTERFACE)

target_include_directories(guiprobe.interface INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(guiprobe.interface INTERFACE cxx_std_20)
target_compile_definitions(guiprobe.interface INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

