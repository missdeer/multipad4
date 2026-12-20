#pragma once
#include <functional>
#include <utility>

// UI-thread callbacks are invoked synchronously and need no worker drain.
template <class Signature> class ScopedTestHook
{
    std::function<Signature>& hook;

  public:
    ScopedTestHook(std::function<Signature>& slot, auto callback) : hook(slot)
    {
        hook = std::move(callback);
    }
    ScopedTestHook(const ScopedTestHook&) = delete;
    ScopedTestHook& operator=(const ScopedTestHook&) = delete;
    ~ScopedTestHook()
    {
        hook = nullptr;
    }
};
