#pragma once
#include "FileIO.h"
#include <windows.h>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace files::testing {
// Test-only A/D/B switch; production executables never compile this experiment.
inline thread_local int bufferedPipeline = 0;
inline thread_local bool failPipelineAllocation = false, shortPipelineRead = false;
class BufferedPipeline {
    HANDLE file = INVALID_HANDLE_VALUE, event = nullptr;
    OVERLAPPED operation{};
    std::thread producer;
    std::mutex mutex;
    std::condition_variable changed;
    bool stopping = false, requested = false, finished = false, pending = false;
    DWORD error = 0, transferred = 0;
    unsigned long long nextOffset = 0;
    size_t nextCount = 0;
    DWORD requestedCount = 0;
    std::string current, next;
    const bool overlapped;

    void ReadSync() noexcept {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait(lock, [&] { return requested || stopping; });
            if (stopping) return;
            lock.unlock();
            LARGE_INTEGER position{};
            position.QuadPart = nextOffset;
            DWORD count = 0;
            DWORD failure = 0;
            if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN) ||
                !ReadFile(file, next.data(), requestedCount, &count, nullptr))
                failure = GetLastError();
            lock.lock();
            transferred = count;
            error = failure;
            requested = false;
            finished = true;
            changed.notify_one();
        }
    }
    void Finish() {
        if (!pending) return;
        if (overlapped) {
            if (!GetOverlappedResult(file, &operation, &transferred, TRUE)) error = GetLastError();
        } else {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return finished; });
        }
        pending = false;
        if (error || transferred != nextCount) throw std::runtime_error("Pipeline short or failed read.");
    }

  public:
    BufferedPipeline(HANDLE source, bool asynchronous) : overlapped(asynchronous) {
        file = ReOpenFile(source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                          FILE_FLAG_SEQUENTIAL_SCAN | (overlapped ? FILE_FLAG_OVERLAPPED : 0));
        if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot reopen pipeline source.");
        try {
            if (overlapped) {
                event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                if (!event) throw std::runtime_error("Cannot create pipeline event.");
            } else {
                producer = std::thread([this] { ReadSync(); });
            }
        } catch (...) {
            CloseHandle(file);
            throw;
        }
    }
    ~BufferedPipeline() {
        // Retire the request before either buffer or OVERLAPPED storage is freed.
        if (overlapped && pending) CancelIoEx(file, &operation);
        try {
            Finish();
        } catch (...) {
        }
        if (producer.joinable()) {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            changed.notify_one();
            producer.join();
        }
        if (event) CloseHandle(event);
        CloseHandle(file);
    }
    BufferedPipeline(const BufferedPipeline&) = delete;
    BufferedPipeline& operator=(const BufferedPipeline&) = delete;
    void Prefetch(unsigned long long offset, size_t count) {
        Finish();
        if (std::exchange(failPipelineAllocation, false)) throw std::bad_alloc();
        next.resize(count);
        nextOffset = offset;
        nextCount = count;
        transferred = error = 0;
        if (!count) return;
        pending = true;
        const auto requestCount = static_cast<DWORD>(count - (std::exchange(shortPipelineRead, false) ? 1 : 0));
        if (overlapped) {
            ResetEvent(event);
            operation = {};
            operation.hEvent = event;
            operation.Offset = static_cast<DWORD>(offset);
            operation.OffsetHigh = static_cast<DWORD>(offset >> 32);
            if (!ReadFile(file, next.data(), requestCount, nullptr, &operation) && GetLastError() != ERROR_IO_PENDING) {
                error = GetLastError();
                pending = false;
                throw std::runtime_error("Cannot start pipeline read.");
            }
        } else {
            {
                std::lock_guard lock(mutex);
                requestedCount = requestCount;
                finished = false;
                requested = true;
            }
            changed.notify_one();
        }
    }
    std::string_view View(unsigned long long offset, size_t count) {
        if (!pending || offset != nextOffset || count != nextCount) Prefetch(offset, count);
        Finish();
        current.swap(next);
        return current;
    }
    void Reset() { Finish(); }
};
} // namespace files::testing
