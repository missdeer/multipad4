#pragma once
#include <atomic>
#include <chrono>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>
#include <sys/mman.h>
#include <dispatch/dispatch.h>

namespace Scintilla::Internal
{
inline constexpr int CocoaPointsPerInch = 72;
using NativeMutex = std::mutex;
template <class T> using LockGuard = std::lock_guard<T>;
using IdleDeadline = std::chrono::steady_clock::time_point;
inline bool WaitableTimerExpired(IdleDeadline deadline) noexcept
{
    return std::chrono::steady_clock::now() >= deadline;
}
template <class Worker> void ParallelLayout(Worker* worker, size_t count)
{
    // C++ exceptions must not escape a libdispatch callback. Wait for all
    // workers before unwinding the stack that owns the document snapshot.
    struct Jobs
    {
        Worker* worker;
        std::vector<std::exception_ptr> errors;
    } jobs{worker, std::vector<std::exception_ptr>(count)};
    dispatch_apply_f(count, DISPATCH_APPLY_AUTO, &jobs,
                     [](void* context, size_t index)
                     {
                         auto& jobs = *static_cast<Jobs*>(context);
                         try
                         {
                             jobs.worker->DoWork();
                         }
                         catch (...)
                         {
                             jobs.errors[index] = std::current_exception();
                         }
                     });
    for (const auto& error : jobs.errors)
    {
        if (error)
        {
            std::rethrow_exception(error);
        }
    }
}
} // namespace Scintilla::Internal
