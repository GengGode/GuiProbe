#include "check.h"

#include <guiprobe/runtime_visualizer.h>

#include <glad/glad.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace standalone_test
{
int frame_sum(const guiprobe::runtime_visualizer::frame_target& target);
}

int main()
{
    guiprobe::runtime_visualizer visualizer;
    const auto main_thread = GetCurrentThreadId();
    std::atomic<bool> initialized{false};
    std::atomic<int> frames{0};
    std::atomic<int> size_sum{0};
    std::atomic<unsigned long> render_thread{0};

    visualizer.register_initialize([&] { initialized.store(true); });
    visualizer.register_render([&](const guiprobe::runtime_visualizer::frame_target& target) {
        render_thread.store(GetCurrentThreadId());
        size_sum.store(standalone_test::frame_sum(target));
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    visualizer.register_frame_ready([&] { frames.fetch_add(1); });

    try
    {
        CHECK(visualizer.initialize_offscreen(40, 30));
        CHECK(visualizer.wait_ready(std::chrono::seconds(10)));
        visualizer.rethrow_if_failed();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (frames.load() == 0 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(frames.load() >= 1);
        CHECK(initialized.load());
        CHECK(size_sum.load() == 70);
        CHECK(render_thread.load() != 0 && render_thread.load() != main_thread);
        visualizer.destroy();
        visualizer.destroy();
        CHECK(!visualizer.failure());
        std::cout << "standalone off checks passed\n";
    }
    catch (const std::exception& error)
    {
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
            return 77;
        std::cerr << "standalone off test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

