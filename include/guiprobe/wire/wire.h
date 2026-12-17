#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace guiprobe::wire
{
enum class kind : std::uint16_t
{
    request = 1,
    response = 2,
    binary = 4
};

inline constexpr std::size_t header_size = 24;
inline constexpr std::uint16_t protocol_version = 1;
inline constexpr std::uint64_t json_limit = 64 * 1024;
inline constexpr std::uint64_t binary_limit = 128ULL * 1024 * 1024;

struct frame_header
{
    kind type = kind::request;
    std::uint64_t id = 0;
    std::uint64_t size = 0;
};

struct frame_error : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

namespace detail
{
inline void put_u16(std::array<std::uint8_t, header_size>& out, std::size_t offset, std::uint16_t value)
{
    out[offset] = static_cast<std::uint8_t>(value);
    out[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

inline void put_u64(std::array<std::uint8_t, header_size>& out, std::size_t offset, std::uint64_t value)
{
    for (std::size_t i = 0; i < 8; ++i)
        out[offset + i] = static_cast<std::uint8_t>(value >> (i * 8));
}

inline std::uint16_t load_u16(const std::array<std::uint8_t, header_size>& in, std::size_t offset)
{
    return static_cast<std::uint16_t>(in[offset] | (in[offset + 1] << 8));
}

inline std::uint64_t load_u64(const std::array<std::uint8_t, header_size>& in, std::size_t offset)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(in[offset + i]) << (i * 8);
    return value;
}

inline void validate(kind type, std::uint64_t id, std::uint64_t size)
{
    if (type != kind::request && type != kind::response && type != kind::binary)
        throw frame_error("unknown message type");
    if (id == 0)
        throw frame_error("message id must not be zero");
    const auto limit = type == kind::binary ? binary_limit : json_limit;
    if (size == 0 || size > limit)
        throw frame_error("message size is out of range");
}
}

// All integers are little-endian. The header is followed by exactly `size` payload bytes.
[[nodiscard]] inline std::array<std::uint8_t, header_size> encode(kind type, std::uint64_t id, std::uint64_t size)
{
    detail::validate(type, id, size);
    std::array<std::uint8_t, header_size> out{'G', 'P', 'R', 'B'};
    detail::put_u16(out, 4, protocol_version);
    detail::put_u16(out, 6, static_cast<std::uint16_t>(type));
    detail::put_u64(out, 8, id);
    detail::put_u64(out, 16, size);
    return out;
}

[[nodiscard]] inline frame_header decode(const std::array<std::uint8_t, header_size>& in)
{
    if (in[0] != 'G' || in[1] != 'P' || in[2] != 'R' || in[3] != 'B')
        throw frame_error("invalid message magic");
    if (detail::load_u16(in, 4) != protocol_version)
        throw frame_error("unsupported message version");
    const auto type = static_cast<kind>(detail::load_u16(in, 6));
    const auto id = detail::load_u64(in, 8);
    const auto size = detail::load_u64(in, 16);
    detail::validate(type, id, size);
    return {type, id, size};
}
}

