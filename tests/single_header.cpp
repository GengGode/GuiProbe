#include <guiprobe.h>

#include <glad/glad.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

int main()
{
    runtime_visualizer visualizer;
    std::atomic<int> frames{0};
    visualizer.register_render([&](const runtime_visualizer::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    visualizer.register_frame_ready([&] { frames.fetch_add(1); });
#if GUIPROBE_ENABLE
    visualizer.enable_probe({.application = "GuiProbeSingleHeader"});
    visualizer.register_probe_state([] { return std::string("{\"single\":true}"); });
    visualizer.register_click_result([] { return std::string(); });
#endif

    try
    {
        visualizer.set_rect(0, 0, 48, 32);
        if (!visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true))
        {
            std::cerr << "single-header test: failed to start\n";
            return 1;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (frames.load() == 0 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (frames.load() == 0)
        {
            std::cerr << "single-header test: no frame was rendered\n";
            return 1;
        }
        visualizer.destroy();
        if (visualizer.running())
        {
            std::cerr << "single-header test: runtime still running after destroy\n";
            return 1;
        }
        std::cout << "single-header checks passed (GUIPROBE_ENABLE=" << GUIPROBE_ENABLE << ")\n";
    }
    catch (const std::exception& error)
    {
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
            return 77;
        std::cerr << "single-header test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
