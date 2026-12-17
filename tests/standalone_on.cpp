#include "check.h"

#include <guiprobe/capture/png.h>
#include <guiprobe/client.h>
#include <guiprobe/runtime_visualizer.h>
#include <guiprobe/transport/registry.h>

#include <glad/glad.h>

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace standalone_test
{
int frame_sum(const guiprobe::runtime_visualizer::frame_target& target);
}

int main()
{
    guiprobe::runtime_visualizer visualizer;
    visualizer.register_render([&](const guiprobe::runtime_visualizer::frame_target& target) {
        standalone_test::frame_sum(target);
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(10.0f / 255.0f, 20.0f / 255.0f, 30.0f / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
#if GUIPROBE_ENABLE
    visualizer.register_probe_state([] {
        json::value state;
        state["value"] = 42;
        return state.to_string();
    });
#endif

    try
    {
        visualizer.enable_probe({.application = "GuiProbeStandalone", .allow_shutdown = true});
        CHECK(visualizer.initialize_offscreen(48, 32));
        CHECK(visualizer.wait_ready(std::chrono::seconds(10)));
        visualizer.rethrow_if_failed();

        std::string session_id;
        for (const auto& item : guiprobe::registry::list_instances())
        {
            if (item.application == "GuiProbeStandalone" && item.pid == GetCurrentProcessId())
                session_id = item.session_id;
        }
        CHECK(!session_id.empty());
        guiprobe::client client;
        client.connect(session_id);
        const auto hello = client.hello();
        CHECK(hello.at("ok").as_boolean());
        const auto captured = client.capture();
        CHECK(captured.json.at("ok").as_boolean());
        CHECK(captured.json.at("state").at("value").as_integer() == 42);
        const auto pixels = guiprobe::decode_png(captured.binary, 48, 32);
        CHECK(pixels.size() == 48u * 32u * 4u);
        CHECK(pixels[0] == 10 && pixels[1] == 20 && pixels[2] == 30 && pixels[3] == 255);
        const auto shutdown = client.shutdown();
        CHECK(shutdown.at("ok").as_boolean());
        visualizer.wait_exit();
        CHECK(!visualizer.failure());
        visualizer.destroy();
        std::cout << "standalone on checks passed\n";
    }
    catch (const std::exception& error)
    {
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
            return 77;
        std::cerr << "standalone on test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

