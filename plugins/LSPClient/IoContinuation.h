#pragma once
#include <coroutine>
#include <exception>
#include <utility>

namespace lsp
{
// Owned by the transport direction until both I/O and worker callbacks have drained.
class IoContinuation
{
  public:
    struct promise_type
    {
        IoContinuation get_return_object() noexcept
        {
            return IoContinuation{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_always initial_suspend() const noexcept
        {
            return {};
        }
        std::suspend_always final_suspend() const noexcept
        {
            return {};
        }
        void return_void() const noexcept
        {
        }
        void unhandled_exception() const noexcept
        {
            std::terminate();
        }
    };

    IoContinuation() = default;
    IoContinuation(const IoContinuation&) = delete;
    IoContinuation& operator=(const IoContinuation&) = delete;
    IoContinuation(IoContinuation&& other) noexcept : handle(std::exchange(other.handle, {}))
    {
    }
    IoContinuation& operator=(IoContinuation&& other) noexcept
    {
        if (this != &other)
        {
            if (handle)
            {
                handle.destroy();
            }
            handle = std::exchange(other.handle, {});
        }
        return *this;
    }
    ~IoContinuation()
    {
        if (handle)
        {
            handle.destroy();
        }
    }
    void Resume() const
    {
        handle.resume();
    }

  private:
    explicit IoContinuation(std::coroutine_handle<promise_type> value) noexcept : handle(value)
    {
    }
    std::coroutine_handle<promise_type> handle{};
};
} // namespace lsp
