#pragma once

#include "../platform/handle.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace guiprobe::registry
{
struct instance
{
    std::string session_id;
    std::string application;
    std::uint32_t pid = 0;
    std::uint64_t process_start = 0;
    std::string started_at;
};

// Returns \\.\pipe\guiprobe-<session_id>.
[[nodiscard]] std::wstring pipe_name(const std::string& session_id);
[[nodiscard]] std::string new_session_id();
[[nodiscard]] std::filesystem::path instance_directory();
[[nodiscard]] std::vector<instance> list_instances();

// Writes the instance file on construction and removes it on destruction.
class registration
{
public:
    registration(std::string application);
    ~registration();

    registration(const registration&) = delete;
    registration& operator=(const registration&) = delete;

    [[nodiscard]] const instance& info() const noexcept { return info_; }
    [[nodiscard]] const std::string& session_id() const noexcept { return info_.session_id; }

private:
    instance info_;
    std::filesystem::path file_;
    bool active_ = false;
};
}

#include "registry.inl"
