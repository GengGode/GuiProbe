#include "check.h"

#include <guiprobe/wire/wire.h>

#include <array>
#include <cstdint>
#include <iostream>

using guiprobe::wire::kind;

int main()
{
    try
    {
        const auto header = guiprobe::wire::encode(kind::request, 7, 42);
        const auto decoded = guiprobe::wire::decode(header);
        CHECK(decoded.type == kind::request);
        CHECK(decoded.id == 7);
        CHECK(decoded.size == 42);

        auto bad = header;
        bad[0] = 'X';
        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::decode(bad));

        bad = header;
        bad[4] = 2;
        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::decode(bad));

        bad = header;
        bad[6] = 3;
        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::decode(bad));

        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::encode(kind::response, 0, 1));
        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::encode(kind::response, 1, 0));
        CHECK_THROWS(guiprobe::wire::frame_error, guiprobe::wire::encode(kind::response, 1, guiprobe::wire::json_limit + 1));
        CHECK(guiprobe::wire::encode(kind::binary, 1, guiprobe::wire::binary_limit).size() == guiprobe::wire::header_size);
        std::cout << "wire checks passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "wire test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

