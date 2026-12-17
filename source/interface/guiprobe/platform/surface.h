#pragma once

#include "handle.h"
#include "window.h"

#include <glad/glad.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace guiprobe::platform
{
namespace surface_detail
{
[[noreturn]] inline void win32_error(const char* operation, DWORD code = GetLastError())
{
    throw std::system_error(static_cast<int>(code), std::system_category(), operation);
}

inline void check_gl(const char* operation)
{
    const GLenum error = glGetError();
    if (error == GL_NO_ERROR)
        return;
    while (glGetError() != GL_NO_ERROR)
    {
    }
    const std::string message = std::string(operation) + " failed (OpenGL error " + std::to_string(error) + ")";
    if (error == GL_OUT_OF_MEMORY)
        throw std::length_error(message);
    throw std::runtime_error(message);
}

inline GLint integer(GLenum name)
{
    GLint value = 0;
    glGetIntegerv(name, &value);
    return value;
}

inline void* gl_proc(const char* name)
{
    const PROC proc = wglGetProcAddress(name);
    const auto value = std::bit_cast<std::uintptr_t>(proc);
    if (value > 3 && value != UINTPTR_MAX)
        return reinterpret_cast<void*>(proc);
    static const HMODULE module = GetModuleHandleW(L"opengl32.dll");
    return module ? reinterpret_cast<void*>(GetProcAddress(module, name)) : nullptr;
}

struct window_dc
{
    HWND window;
    HDC dc;

    explicit window_dc(HWND hwnd) : window(hwnd), dc(hwnd ? GetDC(hwnd) : nullptr)
    {
        if (!dc)
            win32_error("GetDC");
    }

    window_dc(const window_dc&) = delete;
    window_dc& operator=(const window_dc&) = delete;
    ~window_dc() { ReleaseDC(window, dc); }
};

struct context
{
    HGLRC value = nullptr;

    context() = default;
    context(const context&) = delete;
    context& operator=(const context&) = delete;

    ~context()
    {
        if (value)
        {
            if (wglGetCurrentContext() == value)
                wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(value);
        }
    }

    void open(HDC dc)
    {
        if (wglGetCurrentContext())
            throw std::runtime_error("the rendering thread already has a current WGL context");

        HGLRC legacy = wglCreateContext(dc);
        if (!legacy)
            win32_error("wglCreateContext");
        if (!wglMakeCurrent(dc, legacy))
            win32_error("wglMakeCurrent");

        using create_context_fn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
        const auto create_context = reinterpret_cast<create_context_fn>(gl_proc("wglCreateContextAttribsARB"));
        if (!create_context)
        {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(legacy);
            throw std::runtime_error("GL_UNAVAILABLE: WGL_ARB_create_context is not supported");
        }

        constexpr int major_version = 0x2091;
        constexpr int minor_version = 0x2092;
        constexpr int profile_mask = 0x9126;
        constexpr int core_profile = 1;
        const int attributes[] = {major_version, 4, minor_version, 3, profile_mask, core_profile, 0};
        value = create_context(dc, nullptr, attributes);
        const DWORD code = GetLastError();
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(legacy);
        if (!value)
        {
            if (LOWORD(code) == 0x2095 || LOWORD(code) == 0x2096)
                throw std::runtime_error("GL_UNAVAILABLE: OpenGL 4.3 Core is not supported by the driver");
            win32_error("wglCreateContextAttribsARB", code);
        }
        if (!wglMakeCurrent(dc, value))
            win32_error("wglMakeCurrent");

        static std::once_flag loaded;
        std::call_once(loaded, [] {
            if (GLAD_GL_VERSION_4_3)
                return;
            if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(gl_proc)) || !GLAD_GL_VERSION_4_3)
                throw std::runtime_error("GL_UNAVAILABLE: failed to load OpenGL 4.3 functions");
        });
        GLint major = 0;
        GLint minor = 0;
        GLint profile = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
        check_gl("query OpenGL version");
        if (major < 4 || (major == 4 && minor < 3) || (profile & GL_CONTEXT_CORE_PROFILE_BIT) == 0)
            throw std::runtime_error("GL_UNAVAILABLE: an OpenGL 4.3 Core context is required");
    }
};

struct target
{
    GLuint framebuffer = 0;
    GLuint texture = 0;
    GLuint depth = 0;
    int width = 0;
    int height = 0;

    target() = default;
    target(const target&) = delete;
    target& operator=(const target&) = delete;

    target(target&& other) noexcept
    {
        swap(other);
    }

    target& operator=(target&& other) noexcept
    {
        if (this != &other)
        {
            release();
            swap(other);
        }
        return *this;
    }

    ~target() { release(); }

    void swap(target& other) noexcept
    {
        std::swap(framebuffer, other.framebuffer);
        std::swap(texture, other.texture);
        std::swap(depth, other.depth);
        std::swap(width, other.width);
        std::swap(height, other.height);
    }

    void release() noexcept
    {
        if (framebuffer)
            glDeleteFramebuffers(1, &framebuffer);
        if (depth)
            glDeleteRenderbuffers(1, &depth);
        if (texture)
            glDeleteTextures(1, &texture);
        framebuffer = 0;
        depth = 0;
        texture = 0;
    }
};
}

// Called once on the event thread after the CS_OWNDC carrier window is created.
inline void prepare_pixel_format(HWND window)
{
    using namespace surface_detail;
    const window_dc device(window);
    constexpr DWORD flags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = flags;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    const int format = ChoosePixelFormat(device.dc, &pfd);
    if (!format)
        win32_error("ChoosePixelFormat");
    if (!SetPixelFormat(device.dc, format, &pfd))
        win32_error("SetPixelFormat");
}

// Owns a private OpenGL 4.3 Core context and its offscreen color/depth target.
// All members are used on the rendering thread. The carrier window must outlive the surface.
class surface
{
public:
    explicit surface(HWND window) try : device_(window)
    {
        using namespace surface_detail;
        context_.open(device_.dc);
        GLint viewport[2]{};
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, viewport);
        const GLint limit = (std::min)({integer(GL_MAX_TEXTURE_SIZE), integer(GL_MAX_RENDERBUFFER_SIZE), 8192});
        max_width_ = (std::min)({limit, viewport[0], integer(GL_MAX_FRAMEBUFFER_WIDTH)});
        max_height_ = (std::min)({limit, viewport[1], integer(GL_MAX_FRAMEBUFFER_HEIGHT)});
        check_gl("query render target limits");
    }
    catch (const std::bad_alloc&)
    {
        throw std::length_error("not enough memory to create the rendering surface");
    }

    surface(const surface&) = delete;
    surface& operator=(const surface&) = delete;

    void resize(int width, int height)
    {
        using namespace surface_detail;
        if (width <= 0 || height <= 0)
            throw std::invalid_argument("surface size must be positive");
        if (width > max_width_ || height > max_height_ || width > 33'554'432 / height)
            throw std::length_error("surface size exceeds the driver or memory limit");
        if (width == frame_.width && height == frame_.height)
            return;

        struct binding_guard
        {
            GLint framebuffer = 0;
            GLint texture = 0;
            GLint renderbuffer = 0;

            binding_guard()
            {
                glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
                glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
            }

            ~binding_guard()
            {
                glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(framebuffer));
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
                glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(renderbuffer));
            }
        };

        surface_detail::target next;
        {
            // Restore the caller's bindings before the previous target is released.
            const binding_guard saved;
            glGenTextures(1, &next.texture);
            glBindTexture(GL_TEXTURE_2D, next.texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            check_gl("allocate RGBA8 color attachment");

            glGenRenderbuffers(1, &next.depth);
            glBindRenderbuffer(GL_RENDERBUFFER, next.depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
            check_gl("allocate 24-bit depth attachment");

            glGenFramebuffers(1, &next.framebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, next.framebuffer);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, next.texture, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, next.depth);
            const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            check_gl("create offscreen framebuffer");
            if (status != GL_FRAMEBUFFER_COMPLETE)
                throw std::runtime_error("offscreen framebuffer is incomplete (status " + std::to_string(status) + ")");
        }
        next.width = width;
        next.height = height;
        frame_ = std::move(next);
    }

    [[nodiscard]] unsigned int framebuffer() const noexcept { return frame_.framebuffer; }
    [[nodiscard]] int width() const noexcept { return frame_.width; }
    [[nodiscard]] int height() const noexcept { return frame_.height; }

    void bind()
    {
        require_target();
        glBindFramebuffer(GL_FRAMEBUFFER, frame_.framebuffer);
        glViewport(0, 0, frame_.width, frame_.height);
        surface_detail::check_gl("bind render target");
    }

    // Returns top-left-origin, tightly packed RGBA8 pixels for the complete target.
    [[nodiscard]] std::vector<std::uint8_t> read_rgba()
    {
        using namespace surface_detail;
        require_target();
        const std::size_t stride = static_cast<std::size_t>(frame_.width) * 4;
        std::vector<std::uint8_t> pixels;
        try
        {
            pixels.resize(stride * static_cast<std::size_t>(frame_.height));
        }
        catch (const std::bad_alloc&)
        {
            throw std::length_error("not enough memory to read back the frame");
        }

        GLint previous_read_framebuffer = 0;
        GLint previous_pack_buffer = 0;
        GLint previous_alignment = 0;
        GLint previous_row_length = 0;
        GLint previous_skip_rows = 0;
        GLint previous_skip_pixels = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous_read_framebuffer);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previous_pack_buffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &previous_alignment);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &previous_row_length);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &previous_skip_rows);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &previous_skip_pixels);

        glBindFramebuffer(GL_READ_FRAMEBUFFER, frame_.framebuffer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glPixelStorei(GL_PACK_SKIP_ROWS, 0);
        glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
        glReadPixels(0, 0, frame_.width, frame_.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previous_read_framebuffer));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previous_pack_buffer));
        glPixelStorei(GL_PACK_ALIGNMENT, previous_alignment);
        glPixelStorei(GL_PACK_ROW_LENGTH, previous_row_length);
        glPixelStorei(GL_PACK_SKIP_ROWS, previous_skip_rows);
        glPixelStorei(GL_PACK_SKIP_PIXELS, previous_skip_pixels);
        check_gl("read back RGBA8 pixels");

        for (std::size_t top = 0, bottom = pixels.size() - stride; top < bottom; top += stride, bottom -= stride)
            std::swap_ranges(pixels.begin() + static_cast<std::ptrdiff_t>(top),
                             pixels.begin() + static_cast<std::ptrdiff_t>(top + stride),
                             pixels.begin() + static_cast<std::ptrdiff_t>(bottom));
        for (std::size_t i = 3; i < pixels.size(); i += 4)
            pixels[i] = 255;
        return pixels;
    }

    // Copies the visible part `(x, y, width, height)` of the complete view to the window back buffer.
    void present(int x, int y, int width, int height)
    {
        using namespace surface_detail;
        require_target();
        const int left = std::clamp(x, 0, frame_.width);
        const int top = std::clamp(y, 0, frame_.height);
        const int right = static_cast<int>(std::clamp<long long>(static_cast<long long>(x) + width, left, frame_.width));
        const int bottom = static_cast<int>(std::clamp<long long>(static_cast<long long>(y) + height, top, frame_.height));
        if (right <= left || bottom <= top)
            return;

        GLint previous_draw_framebuffer = 0;
        GLint previous_read_framebuffer = 0;
        GLint previous_draw_buffer = 0;
        const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous_draw_framebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous_read_framebuffer);
        glGetIntegerv(GL_DRAW_BUFFER, &previous_draw_buffer);

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, frame_.framebuffer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glDrawBuffer(GL_BACK);
        if (scissor)
            glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(left, frame_.height - bottom, right, frame_.height - top,
                          0, 0, right - left, bottom - top, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (scissor)
            glEnable(GL_SCISSOR_TEST);
        glDrawBuffer(static_cast<GLenum>(previous_draw_buffer));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previous_draw_framebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previous_read_framebuffer));
        check_gl("present the visible view area");
        if (!SwapBuffers(device_.dc))
            win32_error("SwapBuffers");
    }

private:
    surface_detail::window_dc device_;
    surface_detail::context context_;
    surface_detail::target frame_;
    int max_width_ = 0;
    int max_height_ = 0;

    void require_target() const
    {
        if (!frame_.framebuffer)
            throw std::logic_error("surface size has not been set");
    }
};
}
