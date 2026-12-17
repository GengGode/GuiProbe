#pragma once

#include <algorithm>
#include <climits>
#include <cstdint>
#include <functional>
#include <string>
#include <system_error>
#include <utility>

#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")

namespace guiprobe::platform
{
struct rect
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct window_events
{
    std::function<void(int, int, double, double, int)> mouse_button;
    std::function<void(double, double)> cursor_pos;
    std::function<void(double, double)> scroll;
    std::function<void(int, int)> key;
    std::function<void()> closed;
    std::function<void()> redraw;
    std::function<void()> failed;
};

// The carrier window belongs to the thread that runs the message loop.
// For offscreen use it is a hidden top-level window; otherwise it is a child of `parent`.
class window
{
public:
    window(HWND parent, window_events events)
        : events_(std::move(events))
        , embedded_(parent != nullptr)
    {
        const std::wstring name = L"GuiProbe.Window." + std::to_wstring(reinterpret_cast<std::uintptr_t>(this));
        WNDCLASSW wc{};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = name.c_str();
        atom_ = RegisterClassW(&wc);
        if (!atom_)
            fail("RegisterClassW");

        const DWORD ex_style = embedded_ ? WS_EX_NOPARENTNOTIFY : (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        const DWORD style = embedded_ ? (WS_CHILD | WS_CLIPSIBLINGS) : (WS_POPUP | WS_DISABLED);
        hwnd_ = CreateWindowExW(ex_style, MAKEINTRESOURCEW(atom_), L"", style, 0, 0, 1, 1, parent, nullptr, instance_, this);
        if (!hwnd_)
        {
            const DWORD error = GetLastError();
            UnregisterClassW(MAKEINTRESOURCEW(atom_), instance_);
            fail("CreateWindowExW", error);
        }
    }

    window(const window&) = delete;
    window& operator=(const window&) = delete;

    ~window()
    {
        if (hwnd_)
        {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        UnregisterClassW(MAKEINTRESOURCEW(atom_), instance_);
    }

    [[nodiscard]] HWND handle() const noexcept { return hwnd_; }

    // `view` is relative to the parent client area and `clip` is relative to `view`.
    // Only the clipped part is placed on screen. Offscreen carriers stay hidden at 1x1.
    void geometry(rect view, rect clip, bool visible)
    {
        if (!embedded_ || closed_ || !hwnd_)
            return;
        clip.x = std::clamp(clip.x, 0, (std::max)(view.width, 0));
        clip.y = std::clamp(clip.y, 0, (std::max)(view.height, 0));
        const int right = static_cast<int>(std::clamp<long long>(static_cast<long long>(clip.x) + clip.width, clip.x, (std::max)(view.width, 0)));
        const int bottom = static_cast<int>(std::clamp<long long>(static_cast<long long>(clip.y) + clip.height, clip.y, (std::max)(view.height, 0)));
        clip.width = right - clip.x;
        clip.height = bottom - clip.y;
        clip_ = clip;
        const bool show = visible && clip.width > 0 && clip.height > 0;
        const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        const auto offset = [](int origin, int delta) {
            return origin > INT_MAX - delta ? INT_MAX : origin + delta;
        };
        if (!SetWindowPos(hwnd_, nullptr, offset(view.x, clip.x), offset(view.y, clip.y),
                          (std::max)(clip.width, 1), (std::max)(clip.height, 1), flags) && !closed_)
            fail("SetWindowPos");
    }

private:
    [[noreturn]] static void fail(const char* operation, DWORD error = GetLastError())
    {
        throw std::system_error(static_cast<int>(error), std::system_category(), operation);
    }

    static int modifiers(bool shift, bool control)
    {
        return (shift ? 1 : 0) | (control ? 2 : 0) | (GetKeyState(VK_MENU) < 0 ? 4 : 0) |
               ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? 8 : 0);
    }

    // Maps Win32 virtual keys to GLFW-compatible key numbers.
    static int keycode(int vk, int scan)
    {
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == VK_SPACE)
            return vk;
        if (vk >= VK_F1 && vk <= VK_F24)
            return 290 + vk - VK_F1;
        if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9 && (scan & 0x100) == 0)
            return 320 + vk - VK_NUMPAD0;
        struct mapping
        {
            int native;
            int code;
        };
        static constexpr mapping keys[] = {
            {VK_ESCAPE, 256}, {VK_TAB, 258}, {VK_BACK, 259}, {VK_INSERT, 260}, {VK_DELETE, 261},
            {VK_RIGHT, 262}, {VK_LEFT, 263}, {VK_DOWN, 264}, {VK_UP, 265}, {VK_PRIOR, 266},
            {VK_NEXT, 267}, {VK_HOME, 268}, {VK_END, 269}, {VK_CAPITAL, 280}, {VK_SCROLL, 281},
            {VK_NUMLOCK, 282}, {VK_SNAPSHOT, 283}, {VK_PAUSE, 284}, {VK_DECIMAL, 330},
            {VK_DIVIDE, 331}, {VK_MULTIPLY, 332}, {VK_SUBTRACT, 333}, {VK_ADD, 334},
            {VK_LSHIFT, 340}, {VK_LCONTROL, 341}, {VK_LMENU, 342}, {VK_LWIN, 343},
            {VK_RSHIFT, 344}, {VK_RCONTROL, 345}, {VK_RMENU, 346}, {VK_RWIN, 347}, {VK_APPS, 348},
            {VK_OEM_1, ';'}, {VK_OEM_PLUS, '='}, {VK_OEM_COMMA, ','}, {VK_OEM_MINUS, '-'},
            {VK_OEM_PERIOD, '.'}, {VK_OEM_2, '/'}, {VK_OEM_3, '`'}, {VK_OEM_4, '['},
            {VK_OEM_5, '\\'}, {VK_OEM_6, ']'}, {VK_OEM_7, '\''},
        };
        if (vk == VK_RETURN)
            return (scan & 0x100) ? 335 : 257;
        if (vk == VK_SHIFT)
            return (scan & 0xff) == 0x36 ? 344 : 340;
        if (vk == VK_CONTROL)
            return (scan & 0x100) ? 345 : 341;
        if (vk == VK_MENU)
            return (scan & 0x100) ? 346 : 342;
        for (const auto& item : keys)
        {
            if (item.native == vk)
                return item.code;
        }
        return -1;
    }

    void position(LPARAM lp)
    {
        x_ = static_cast<double>(clip_.x) + static_cast<short>(LOWORD(lp));
        y_ = static_cast<double>(clip_.y) + static_cast<short>(HIWORD(lp));
    }

    void button(int index, bool down, WPARAM wp, LPARAM lp)
    {
        const int bit = 1 << index;
        if (down)
        {
            if (IsWindowVisible(hwnd_) && GetAncestor(hwnd_, GA_ROOT) == GetForegroundWindow())
                SetFocus(hwnd_);
            if (closed_)
                return;
            if (!buttons_)
                SetCapture(hwnd_);
            if (closed_)
                return;
            buttons_ |= bit;
        }
        else
        {
            if (!(buttons_ & bit))
                return;
            buttons_ &= ~bit;
        }
        position(lp);
        if (events_.mouse_button)
            events_.mouse_button(index, down ? 1 : 0, x_, y_, modifiers((wp & MK_SHIFT) != 0, (wp & MK_CONTROL) != 0));
        if (!buttons_ && hwnd_ && GetCapture() == hwnd_)
            ReleaseCapture();
    }

    void notify_closed() noexcept
    {
        if (std::exchange(closed_, true))
            return;
        if (hwnd_ && GetCapture() == hwnd_)
            ReleaseCapture();
        try
        {
            if (events_.closed)
                events_.closed();
        }
        catch (...)
        {
        }
    }

    LRESULT message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_DESTROY || msg == WM_NCDESTROY)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            hwnd_ = nullptr;
            notify_closed();
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        if (msg == WM_CLOSE)
        {
            notify_closed();
            return 0;
        }
        if (msg == WM_ERASEBKGND)
            return 1;
        if (msg == WM_PAINT)
        {
            ValidateRect(hwnd, nullptr);
            if (!closed_ && events_.redraw)
                events_.redraw();
            return 0;
        }
        if (closed_ || !embedded_)
            return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg)
        {
        case WM_MOUSEMOVE:
            position(lp);
            if (events_.cursor_pos)
                events_.cursor_pos(x_, y_);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            button(0, msg == WM_LBUTTONDOWN, wp, lp);
            return 0;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
            button(1, msg == WM_RBUTTONDOWN, wp, lp);
            return 0;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            button(2, msg == WM_MBUTTONDOWN, wp, lp);
            return 0;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
            button(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4, msg == WM_XBUTTONDOWN, wp, lp);
            return TRUE;
        case WM_CAPTURECHANGED:
        {
            const int held = std::exchange(buttons_, 0);
            for (int b = 0; b < 5 && !closed_; ++b)
            {
                if ((held & (1 << b)) && events_.mouse_button)
                    events_.mouse_button(b, 0, x_, y_, 0);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        {
            const double step = GET_WHEEL_DELTA_WPARAM(wp) / static_cast<double>(WHEEL_DELTA);
            if (events_.scroll)
                events_.scroll(msg == WM_MOUSEHWHEEL ? step : 0.0, msg == WM_MOUSEWHEEL ? step : 0.0);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYUP:
        {
            const int scan = HIWORD(lp) & 0x1ff;
            const int code = keycode(static_cast<int>(wp), scan);
            const bool up = msg == WM_KEYUP || msg == WM_SYSKEYUP;
            const int action = up ? 0 : ((lp & (1u << 30)) ? 2 : 1);
            if (code >= 0 && events_.key)
                events_.key(code, action);
            break;
        }
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) noexcept
    {
        if (msg == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(hwnd, msg, wp, lp);
        try
        {
            return self->message(hwnd, msg, wp, lp);
        }
        catch (...)
        {
            if (self->events_.failed)
                self->events_.failed();
            self->notify_closed();
            return 0;
        }
    }

    window_events events_;
    const bool embedded_;
    HINSTANCE instance_ = GetModuleHandleW(nullptr);
    ATOM atom_ = 0;
    HWND hwnd_ = nullptr;
    bool closed_ = false;
    rect clip_;
    int buttons_ = 0;
    double x_ = 0;
    double y_ = 0;
};
}

