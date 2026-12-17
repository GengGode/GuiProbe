#include "check.h"

#include <guiprobe/runtime_visualizer.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

int main()
{
    try
    {
        // 帧槽工具：空闲帧可取得一次，取得后不可重复占用，归还后可再次取得。
        using slot_t = runtime_visualizer::frame_slot;
        alignas(8) std::uint64_t slot = 0;
        CHECK(slot_t::supported(&slot));
        CHECK(!slot_t::supported(nullptr));
        alignas(8) unsigned char unaligned_storage[16]{};
        CHECK(!slot_t::supported(reinterpret_cast<std::uint64_t*>(unaligned_storage + 1)));

        slot = static_cast<std::uint64_t>(7) | (static_cast<std::uint64_t>(40) << slot_t::width_shift)
               | (static_cast<std::uint64_t>(30) << slot_t::height_shift) | slot_t::idle;
        unsigned int texture = 0;
        int width = 0;
        int height = 0;
        CHECK(slot_t::acquire(&slot, texture, width, height));
        CHECK(texture == 7 && width == 40 && height == 30);
        CHECK(!slot_t::acquire(&slot, texture, width, height));
        slot_t::release(&slot);
        CHECK(slot_t::acquire(&slot, texture, width, height));
        slot_t::release(&slot);

        runtime_visualizer visualizer;
        visualizer.set_display_scale(1.25f);
        CHECK(visualizer.display_scale() == 1.25f);
        visualizer.set_title("interface");
        visualizer.set_cursor_shape(runtime_visualizer::cursor_shape::hand);

        std::atomic<int> events{0};
        std::atomic<int> frames{0};
        std::atomic<double> cursor_x{0};
        std::atomic<double> cursor_y{0};
        std::atomic<int> last_button{-1};
        std::atomic<int> last_button_action{-1};
        std::atomic<int> button_mods{-1};
        std::atomic<double> scroll_x{0};
        std::atomic<double> scroll_y{0};
        std::atomic<int> scroll_mods{-1};
        std::atomic<int> last_key{-1};
        std::atomic<int> key_scancode{-1};
        std::atomic<int> key_action{-1};
        std::atomic<int> key_mods{-1};
        std::atomic<unsigned int> last_char{0};
        std::atomic<bool> last_focus{false};
        std::atomic<bool> cursor_entered{false};
        std::atomic<int> drop_count{0};
        std::mutex drop_mutex;
        std::string drop_path;

        visualizer.register_cursor_pos([&](double x, double y) {
            cursor_x.store(x);
            cursor_y.store(y);
            events.fetch_add(1);
        });
        visualizer.register_cursor_enter([&](bool entered) {
            cursor_entered.store(entered);
            events.fetch_add(1);
        });
        visualizer.register_mouse_button([&](int button, int action, double, double, int mods) {
            last_button.store(button);
            last_button_action.store(action);
            button_mods.store(mods);
            events.fetch_add(1);
        });
        visualizer.register_scroll([&](double dx, double dy, int mods) {
            scroll_x.store(dx);
            scroll_y.store(dy);
            scroll_mods.store(mods);
            events.fetch_add(1);
        });
        visualizer.register_key([&](int key, int scancode, int action, int mods) {
            last_key.store(key);
            key_scancode.store(scancode);
            key_action.store(action);
            key_mods.store(mods);
            events.fetch_add(1);
        });
        visualizer.register_char([&](unsigned int codepoint) {
            last_char.store(codepoint);
            events.fetch_add(1);
        });
        visualizer.register_focus([&](bool focused) {
            last_focus.store(focused);
            events.fetch_add(1);
        });
        visualizer.register_drop([&](int count, const char* const* paths, double, double) {
            drop_count.store(count);
            {
                std::lock_guard lock(drop_mutex);
                drop_path = count > 0 && paths && paths[0] ? paths[0] : "";
            }
            events.fetch_add(1);
        });
        visualizer.register_frame_ready([&] { frames.fetch_add(1); });

        visualizer.set_rect(0, 0, 32, 24);
        CHECK(visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true));
        CHECK(visualizer.running());
        CHECK(visualizer.native_window() == nullptr);
        CHECK(visualizer.frame_slot_address() == nullptr);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (frames.load() == 0 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(frames.load() >= 1);

        visualizer.host_frame();
        visualizer.request_redraw();
        visualizer.post_cursor_pos(1.5, 2.5);
        visualizer.post_cursor_enter(true);
        visualizer.post_mouse_button(0, 1, 3.0, 4.0, 2);
        visualizer.post_scroll(0.5, -1.0, 1);
        visualizer.post_key(65, 30, 1, 1);
        visualizer.post_char(0x4E2D);
        visualizer.post_focus(true);
        const char* paths[] = {"a.txt", "b.txt"};
        visualizer.post_drop(2, paths, 5.0, 6.0);

        while (events.load() < 8 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(events.load() == 8);
        CHECK(cursor_x.load() == 1.5 && cursor_y.load() == 2.5);
        CHECK(cursor_entered.load());
        CHECK(last_button.load() == 0 && last_button_action.load() == 1 && button_mods.load() == 2);
        CHECK(scroll_x.load() == 0.5 && scroll_y.load() == -1.0 && scroll_mods.load() == 1);
        CHECK(last_key.load() == 65 && key_scancode.load() == 30 && key_action.load() == 1 && key_mods.load() == 1);
        CHECK(last_char.load() == 0x4E2Du);
        CHECK(last_focus.load());
        CHECK(drop_count.load() == 2);
        {
            std::lock_guard lock(drop_mutex);
            CHECK(drop_path == "a.txt");
        }

        visualizer.destroy();
        CHECK(!visualizer.running());

        runtime_visualizer texture_runtime;
        texture_runtime.set_rect(0, 0, 16, 16);
        CHECK(!texture_runtime.initialize(runtime_visualizer::surface_mode::texture, true));
        CHECK(!texture_runtime.running());
        std::cout << "interface checks passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "interface test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
