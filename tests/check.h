#pragma once

#include <stdexcept>
#include <string>

namespace test_check
{
inline void expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

template <typename exception_t, typename fn>
void expect_throw(fn&& call, const char* message)
{
    try
    {
        call();
    }
    catch (const exception_t&)
    {
        return;
    }
    throw std::runtime_error(message);
}
}

#define CHECK(condition) test_check::expect((condition), #condition)
#define CHECK_THROWS(exception_type, call) test_check::expect_throw<exception_type>([&] { (void)(call); }, #call)
