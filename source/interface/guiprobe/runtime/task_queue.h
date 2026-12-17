#pragma once

#include "../platform/handle.h"

#include <tbb/concurrent_queue.h>

#include <atomic>
#include <functional>
#include <system_error>
#include <utility>

namespace guiprobe::runtime_detail
{
using callback = std::function<void()>;

// 线程安全任务队列，用 Win32 事件唤醒等待线程。
// 每次取出一批任务执行，投递产生的新任务留给下一轮。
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
        if (!task || !open_.load(std::memory_order_acquire))
            return;
        pending_.push(std::move(task));
        SetEvent(signal_.get());
    }

    void drain()
    {
        callback task;
        for (int i = 0; i < 256 && pending_.try_pop(task); ++i)
            task();
        if (!pending_.empty())
            SetEvent(signal_.get());
    }

    void close()
    {
        open_.store(false, std::memory_order_release);
        callback discarded;
        while (pending_.try_pop(discarded))
        {
        }
        wake();
    }

private:
    handle signal_;
    std::atomic_bool open_{true};
    tbb::concurrent_queue<callback> pending_;
};
}

