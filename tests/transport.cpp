#include "check.h"

#include <guiprobe/transport/io.h>
#include <guiprobe/transport/registry.h>

#include <chrono>
#include <iostream>
#include <string>

int main()
{
    try
    {
        CHECK(guiprobe::registry::pipe_name("s_demo") == L"\\\\.\\pipe\\guiprobe-s_demo");
        const std::string first = guiprobe::registry::new_session_id();
        const std::string second = guiprobe::registry::new_session_id();
        CHECK(first.rfind("s_", 0) == 0);
        CHECK(first.size() == 18);
        CHECK(first != second);

        {
            guiprobe::registry::registration record("GuiProbeTest");
            const auto& info = record.info();
            CHECK(info.application == "GuiProbeTest");
            CHECK(info.pid == GetCurrentProcessId());
            CHECK(info.process_start != 0);
            CHECK(!info.started_at.empty());

            const auto instances = guiprobe::registry::list_instances();
            bool found = false;
            for (const auto& item : instances)
            {
                if (item.session_id == info.session_id)
                {
                    found = true;
                    CHECK(item.application == "GuiProbeTest");
                    CHECK(item.pid == info.pid);
                    CHECK(item.process_start == info.process_start);
                }
            }
            CHECK(found);
        }

        for (const auto& item : guiprobe::registry::list_instances())
            CHECK(item.application != "GuiProbeTest");

        // A buffer round-trip through the framing helpers only needs the header encoding here.
        const auto header = guiprobe::wire::encode(guiprobe::wire::kind::request, 3, 1);
        CHECK(header[0] == 'G' && header[1] == 'P' && header[2] == 'R' && header[3] == 'B');
        std::cout << "transport checks passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "transport test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
