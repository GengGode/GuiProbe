#pragma once

#include "../platform/handle.h"

#include <functional>
#include <mutex>
#include <system_error>
#include <utility>
#include <vector>

namespace guiprobe::runtime_detail
{
using callback = std::function<void()>;

// Tasks posted from inside a running task are executed on the next drain round.
class task_queue
{
public:
    task_queue() : signal_(CreateEventW(nullptr, FALSE, FALSE, nullptr))
    {
        if (!signal_)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateEventW");
    }

    [[nodiscard]] HANDLE event() const noexcept { return signal_.get(); }
    void wake() { SetEvent(signal_.get()); }

    void post(callback task)
    {
        if (!task)
            return;
        std::lock_guard lock(mutex_);
        if (!open_)
            return;
        pending_.push_back(std::move(task));
        SetEvent(signal_.get());
    }

    void drain()
    {
        std::vector<callback> batch;
        {
            std::lock_guard lock(mutex_);
            batch.swap(pending_);
        }
        for (auto& task : batch)
            task();
    }

    void close()
    {
        std::vector<callback> discarded;
        {
            std::lock_guard lock(mutex_);
            open_ = false;
            discarded.swap(pending_);
        }
        wake();
    }

private:
    handle signal_;
    std::mutex mutex_;
    bool open_ = true;
    std::vector<callback> pending_;
};
}

