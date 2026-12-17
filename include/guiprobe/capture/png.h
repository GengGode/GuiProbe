#pragma once

#include "../wire/wire.h"

#include <png.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace guiprobe
{
namespace png_detail
{
inline constexpr int max_dimension = 8192;
inline constexpr std::int64_t max_pixels = 33'554'432;

inline std::size_t checked_size(std::int64_t width, std::int64_t height)
{
    if (width <= 0 || height <= 0 || width > max_dimension || height > max_dimension || width * height > max_pixels)
        throw std::length_error("PNG dimensions are out of range");
    const auto pixels = static_cast<std::size_t>(width * height);
    if (pixels > std::numeric_limits<std::size_t>::max() / 4)
        throw std::length_error("PNG pixel buffer is too large");
    return pixels * 4;
}

inline void validate_header(std::span<const std::uint8_t> input)
{
    if (input.size() < 33 || png_sig_cmp(input.data(), 0, 8) != 0)
        throw std::runtime_error("invalid PNG signature");
    if (png_get_uint_32(input.data() + 8) != 13 || std::memcmp(input.data() + 12, "IHDR", 4) != 0)
        throw std::runtime_error("invalid PNG IHDR chunk");
    const auto width = png_get_uint_32(input.data() + 16);
    const auto height = png_get_uint_32(input.data() + 20);
    checked_size(width, height);
    if (input[24] != 8)
        throw std::runtime_error("PNG must use 8-bit channels");
    if (input[25] != 6)
        throw std::runtime_error("PNG must be RGBA");
    if (input[28] != 0)
        throw std::runtime_error("interlaced PNG is not supported");
}
}

// Encodes tightly packed, top-left-origin RGBA8 pixels. The returned buffer owns the PNG.
[[nodiscard]] inline std::vector<std::uint8_t> encode_png(std::span<const std::uint8_t> rgba, int width, int height) try
{
    const auto expected = png_detail::checked_size(width, height);
    if (rgba.size() != expected)
        throw std::runtime_error("RGBA buffer size does not match the image size");

    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(width);
    image.height = static_cast<png_uint_32>(height);
    image.format = PNG_FORMAT_RGBA;
    png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
    if (size > wire::binary_limit)
        throw std::length_error("encoded PNG exceeds the transfer limit");

    std::vector<std::uint8_t> output(size);
    if (!png_image_write_to_memory(&image, output.data(), &size, 0, rgba.data(), 0, nullptr))
        throw std::runtime_error(std::string("PNG encoding failed: ") + image.message);
    output.resize(size);
    return output;
}
catch (const std::bad_alloc&)
{
    throw std::length_error("not enough memory for PNG encoding");
}

// Decodes a non-interlaced RGBA8 PNG and validates its dimensions. Output rows are top-down.
[[nodiscard]] inline std::vector<std::uint8_t> decode_png(std::span<const std::uint8_t> input, int width, int height) try
{
    const auto expected = png_detail::checked_size(width, height);
    png_detail::validate_header(input);
    if (png_get_uint_32(input.data() + 16) != static_cast<png_uint_32>(width)
        || png_get_uint_32(input.data() + 20) != static_cast<png_uint_32>(height))
        throw std::runtime_error("PNG dimensions do not match");
    if (input.size() > wire::binary_limit)
        throw std::length_error("PNG exceeds the transfer limit");

    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(width);
    image.height = static_cast<png_uint_32>(height);
    image.format = PNG_FORMAT_RGBA;
    if (!png_image_begin_read_from_memory(&image, input.data(), input.size()))
        throw std::runtime_error(std::string("PNG decoding failed: ") + image.message);

    std::vector<std::uint8_t> rgba(expected);
    if (!png_image_finish_read(&image, nullptr, rgba.data(), 0, nullptr))
    {
        const std::string message = image.message;
        png_image_free(&image);
        throw std::runtime_error("PNG decoding failed: " + message);
    }
    png_image_free(&image);
    return rgba;
}
catch (const std::bad_alloc&)
{
    throw std::length_error("not enough memory for PNG decoding");
}
}

