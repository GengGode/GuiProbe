#include "check.h"

#include <guiprobe/capture/png.h>

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

int main()
{
    try
    {
        const std::vector<std::uint8_t> pixels{
            255, 0, 0, 255,
            0, 255, 0, 128,
            0, 0, 255, 0,
            17, 34, 51, 255,
        };
        const auto encoded = guiprobe::encode_png(pixels, 2, 2);
        const auto decoded = guiprobe::decode_png(encoded, 2, 2);
        CHECK(decoded == pixels);

        CHECK_THROWS(std::runtime_error, guiprobe::encode_png(std::span<const std::uint8_t>(pixels.data(), 8), 2, 2));
        CHECK_THROWS(std::length_error, guiprobe::encode_png(pixels, 0, 2));
        CHECK_THROWS(std::runtime_error, guiprobe::decode_png(std::span<const std::uint8_t>(encoded.data(), encoded.size() - 20), 2, 2));
        CHECK_THROWS(std::runtime_error, guiprobe::decode_png(encoded, 1, 2));

        auto corrupt = encoded;
        corrupt[10] ^= 0xff;
        CHECK_THROWS(std::runtime_error, guiprobe::decode_png(corrupt, 2, 2));
        std::cout << "png checks passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "png test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
