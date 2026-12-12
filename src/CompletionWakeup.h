#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>

// The UI invalidates under this lock before destroying its window.
struct CompletionWakeup
{
    inline static std::atomic<UINT_PTR> next{0};
    const UINT_PTR identity = ++next;
    std::mutex mutex;
    HWND window;
    UINT message;
    CompletionWakeup(HWND target, UINT notification) : window(target), message(notification)
    {
    }
    void Invalidate()
    {
        std::lock_guard guard(mutex);
        window = nullptr;
    }
    bool Notify()
    {
        std::lock_guard guard(mutex);
        return window && PostMessageW(window, message, identity, 0);
    }
};
