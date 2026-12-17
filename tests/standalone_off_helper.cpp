#include <guiprobe/runtime_visualizer.h>

namespace standalone_test
{
int frame_sum(const guiprobe::runtime_visualizer::frame_target& target)
{
    return target.width + target.height;
}
}

