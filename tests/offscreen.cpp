#include "check.h"

#include <guiprobe/platform/surface.h>
#include <guiprobe/platform/window.h>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

int main()
{
    try
    {
        guiprobe::platform::window carrier(nullptr, false, {});
        guiprobe::platform::prepare_pixel_format(carrier.handle());
        guiprobe::platform::surface surface(carrier.handle());
        surface.resize(8, 6);
        surface.bind();
        glClearColor(0.25f, 0.5f, 0.75f, 0.25f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const auto pixels = surface.read_rgba();
        CHECK(pixels.size() == 8u * 6u * 4u);
        for (std::size_t i = 0; i < pixels.size(); i += 4)
        {
            CHECK(pixels[i] == 64 || pixels[i] == 63);
            CHECK(pixels[i + 1] == 128 || pixels[i + 1] == 127);
            CHECK(pixels[i + 2] == 191 || pixels[i + 2] == 192);
            CHECK(pixels[i + 3] == 255);
        }

        surface.resize(5, 3);
        surface.bind();
        glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        const auto smaller = surface.read_rgba();
        CHECK(smaller.size() == 5u * 3u * 4u);
        CHECK(smaller[0] == 255 && smaller[1] == 0 && smaller[2] == 0 && smaller[3] == 255);
        std::cout << "offscreen checks passed\n";
    }
    catch (const std::exception& error)
    {
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
        {
            std::cerr << "OpenGL unavailable: " << error.what() << '\n';
            return 77;
        }
        std::cerr << "offscreen test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
