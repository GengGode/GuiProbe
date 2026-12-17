#pragma once

#include <algorithm>
#include <climits>
#include <cstdint>
#include <functional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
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

// 窗口层事件。所有回调由事件线程在消息处理过程中同步调用。
struct window_events
{
    std::function<void(int, int, double, double, int)> mouse_button;
    std::function<void(double, double)> cursor_pos;
    std::function<void(bool)> cursor_enter;
    std::function<void(double, double, int)> scroll;
    // 参数依次为 GLFW 兼容键码、扫描码、动作（0 释放，1 按下，2 重复）和修饰键。
    std::function<void(int, int, int, int)> key;
    std::function<void(unsigned int)> character;
    std::function<void(bool)> focus;
    std::function<void(int, const char* const*, double, double)> drop;
    // 独立窗口收到关闭请求时调用；未设置时直接进入关闭流程。
    std::function<void()> close_request;
    std::function<void()> closed;
    std::function<void()> redraw;
    std::function<void()> failed;
};

// 载体窗口由运行消息循环的线程持有。
// 提供父窗口时是嵌入式子窗口；standalone 为真时是独立顶层窗口；两者都不满足时是隐藏的离屏载体。
class window
{
public:
    window(HWND parent, bool standalone, window_events events)
        : events_(std::move(events))
        , embedded_(parent != nullptr)
        , standalone_(!embedded_ && standalone)
    {
        class_name_ = L"GuiProbe.Window." + std::to_wstring(reinterpret_cast<std::uintptr_t>(this));
        WNDCLASSW wc{};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = class_name_.c_str();
        atom_ = RegisterClassW(&wc);
        if (!atom_)
            fail("RegisterClassW");

        DWORD ex_style = 0;
        DWORD style = 0;
        if (embedded_)
        {
            ex_style = WS_EX_NOPARENTNOTIFY;
            style = WS_CHILD | WS_CLIPSIBLINGS;
        }
        else if (standalone_)
        {
            style = WS_OVERLAPPEDWINDOW;
        }
        else
        {
            ex_style = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            style = WS_POPUP | WS_DISABLED;
        }
        hwnd_ = CreateWindowExW(ex_style, MAKEINTRESOURCEW(atom_), L"", style, 0, 0, 1, 1, embedded_ ? parent : nullptr,
                                nullptr, instance_, this);
        if (!hwnd_)
        {
            const DWORD error = GetLastError();
            UnregisterClassW(MAKEINTRESOURCEW(atom_), instance_);
            fail("CreateWindowExW", error);
        }
        if (embedded_ || standalone_)
            DragAcceptFiles(hwnd_, TRUE);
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

    // 嵌入式窗口的 view 相对父窗口客户区，clip 相对 view；独立窗口的 view 使用屏幕坐标，
    // 宽高表示客户区尺寸。离屏载体始终隐藏，不做几何更新。
    void geometry(rect view, rect clip, bool visible)
    {
        if (carrier_offscreen() || closed_ || !hwnd_)
            return;

        if (embedded_)
        {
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
            return;
        }

        // 独立窗口：按客户区尺寸反推外框尺寸，保证交换缓冲与渲染区域一致。
        RECT frame{0, 0, (std::max)(view.width, 0), (std::max)(view.height, 0)};
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
        const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
        if (!AdjustWindowRectEx(&frame, style, FALSE, ex_style) && !closed_)
            fail("AdjustWindowRectEx");
        const bool show = visible && view.width > 0 && view.height > 0;
        const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        const int outer_width = (std::max)(static_cast<int>(frame.right - frame.left), 1);
        const int outer_height = (std::max)(static_cast<int>(frame.bottom - frame.top), 1);
        if (!SetWindowPos(hwnd_, nullptr, view.x, view.y, outer_width, outer_height, flags) && !closed_)
            fail("SetWindowPos");
    }

    // 仅独立窗口生效。
    void set_title(const std::string& utf8)
    {
        if (!standalone_ || closed_ || !hwnd_)
            return;
        SetWindowTextW(hwnd_, utf8_to_wide(utf8).c_str());
    }

    // 请求键盘焦点。独立窗口同时尝试切到前台。
    void focus()
    {
        if (!hwnd_ || closed_ || carrier_offscreen())
            return;
        if (standalone_)
            SetForegroundWindow(hwnd_);
        if (IsWindowVisible(hwnd_))
            SetFocus(hwnd_);
    }

    // 更新窗口内使用的系统光标；空句柄表示隐藏光标。
    void set_cursor(HCURSOR cursor)
    {
        cursor_ = cursor;
        if (hwnd_ && !closed_ && cursor_)
            SetCursor(cursor_);
    }

private:
    [[nodiscard]] bool carrier_offscreen() const noexcept { return !embedded_ && !standalone_; }

    [[noreturn]] static void fail(const char* operation, DWORD error = GetLastError())
    {
        throw std::system_error(static_cast<int>(error), std::system_category(), operation);
    }

    static std::wstring utf8_to_wide(const std::string& text)
    {
        if (text.empty())
            return {};
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (length <= 0)
            return {};
        std::wstring result(static_cast<std::size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    static std::string wide_to_utf8(const std::wstring& text)
    {
        if (text.empty())
            return {};
        const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        if (length <= 0)
            return {};
        std::string result(static_cast<std::size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
        return result;
    }

    static int current_modifiers()
    {
        return ((GetKeyState(VK_SHIFT) < 0) ? 1 : 0) | ((GetKeyState(VK_CONTROL) < 0) ? 2 : 0) |
               ((GetKeyState(VK_MENU) < 0) ? 4 : 0) |
               ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? 8 : 0);
    }

    // 将 Win32 虚拟键映射为 GLFW 兼容键码。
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
        // 嵌入窗口只显示 view 的 clip 区域，鼠标坐标需要补回该区域相对完整视图的偏移。
        x_ = (embedded_ ? static_cast<double>(clip_.x) : 0.0) + static_cast<short>(LOWORD(lp));
        y_ = (embedded_ ? static_cast<double>(clip_.y) : 0.0) + static_cast<short>(HIWORD(lp));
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
        (void)wp;
        if (events_.mouse_button)
            events_.mouse_button(index, down ? 1 : 0, x_, y_, current_modifiers());
        if (!buttons_ && hwnd_ && GetCapture() == hwnd_)
            ReleaseCapture();
    }

    void drop_files(HDROP drop)
    {
        POINT point{};
        DragQueryPoint(drop, &point);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        std::vector<std::string> paths;
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i)
        {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            if (length == 0)
                continue;
            std::wstring path(length + 1, L'\0');
            const UINT copied = DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()));
            if (copied == 0)
                continue;
            path.resize(copied);
            paths.push_back(wide_to_utf8(path));
        }
        DragFinish(drop);
        if (!events_.drop)
            return;
        std::vector<const char*> pointers;
        pointers.reserve(paths.size());
        for (const auto& path : paths)
            pointers.push_back(path.c_str());
        events_.drop(static_cast<int>(pointers.size()), pointers.data(),
                     static_cast<double>(point.x) + (embedded_ ? clip_.x : 0),
                     static_cast<double>(point.y) + (embedded_ ? clip_.y : 0));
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
            if (events_.close_request)
                events_.close_request();
            else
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
        if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT)
        {
            if (cursor_)
                SetCursor(cursor_);
            else
                SetCursor(nullptr);
            return TRUE;
        }
        if (msg == WM_DROPFILES)
        {
            drop_files(reinterpret_cast<HDROP>(wp));
            return 0;
        }
        if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
        {
            if (!closed_ && events_.focus)
                events_.focus(msg == WM_SETFOCUS);
            return 0;
        }
        if (msg == WM_CHAR)
        {
            const auto unit = static_cast<std::uint16_t>(wp);
            if (unit >= 0xD800 && unit <= 0xDBFF)
            {
                high_surrogate_ = unit;
                return 0;
            }
            unsigned int codepoint = unit;
            if (unit >= 0xDC00 && unit <= 0xDFFF && high_surrogate_ >= 0xD800 && high_surrogate_ <= 0xDBFF)
                codepoint = 0x10000u + ((static_cast<unsigned int>(high_surrogate_) - 0xD800u) << 10) + (unit - 0xDC00u);
            high_surrogate_ = 0;
            if (!closed_ && events_.character)
                events_.character(codepoint);
            return 0;
        }
        if (closed_ || carrier_offscreen())
            return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg)
        {
        case WM_MOUSEMOVE:
        {
            if (!mouse_tracking_)
            {
                TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd_, 0};
                if (TrackMouseEvent(&tracking))
                    mouse_tracking_ = true;
            }
            if (!mouse_inside_)
            {
                mouse_inside_ = true;
                if (events_.cursor_enter)
                    events_.cursor_enter(true);
            }
            position(lp);
            if (events_.cursor_pos)
                events_.cursor_pos(x_, y_);
            return 0;
        }
        case WM_MOUSELEAVE:
            mouse_tracking_ = false;
            if (mouse_inside_)
            {
                mouse_inside_ = false;
                if (events_.cursor_enter)
                    events_.cursor_enter(false);
            }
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
                events_.scroll(msg == WM_MOUSEHWHEEL ? step : 0.0, msg == WM_MOUSEWHEEL ? step : 0.0, current_modifiers());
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
                events_.key(code, scan, action, current_modifiers());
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
    const bool standalone_;
    HINSTANCE instance_ = GetModuleHandleW(nullptr);
    std::wstring class_name_;
    ATOM atom_ = 0;
    HWND hwnd_ = nullptr;
    HCURSOR cursor_ = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    bool closed_ = false;
    rect clip_{};
    int buttons_ = 0;
    double x_ = 0;
    double y_ = 0;
    bool mouse_tracking_ = false;
    bool mouse_inside_ = false;
    std::uint16_t high_surrogate_ = 0;
};
}
