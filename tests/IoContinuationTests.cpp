#include "../plugins/LSPClient/IoContinuation.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <new>
#include <semaphore>
#include <thread>

namespace {
std::atomic<size_t> allocations{0}, allocationBytes{0}, liveAllocations{0};
}
void* operator new(size_t size) {
    void* result = std::malloc(size ? size : 1);
    if (!result) throw std::bad_alloc();
    ++allocations;
    allocationBytes += size;
    ++liveAllocations;
    return result;
}
void operator delete(void* value) noexcept {
    if (value) --liveAllocations;
    std::free(value);
}
void operator delete(void* value, size_t) noexcept {
    ::operator delete(value);
}

namespace {
struct Lifetime {
    int& live;
    explicit Lifetime(int& value) : live(value) { ++live; }
    ~Lifetime() { --live; }
};
lsp::IoContinuation Loop(int& count, int& live) {
    Lifetime lifetime(live);
    while (true) {
        ++count;
        co_await std::suspend_always{};
    }
}
lsp::IoContinuation Ready(int& count) {
    for (int i = 0; i < 100000; ++i) {
        co_await std::suspend_never{};
        ++count;
    }
}
using Clock = std::chrono::steady_clock;
double Ns(Clock::time_point start, int count) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / count;
}
// Model the production direction gate: completion may queue a worker during submission,
// but that worker cannot resume until await_suspend and the submitting worker return.
struct EarlyCompletion {
    std::binary_semaphore& entered;
    std::binary_semaphore& callback;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<>) const noexcept {
        entered.release();
        callback.acquire();
    }
    void await_resume() const noexcept {}
};
lsp::IoContinuation Race(std::binary_semaphore& entered, std::binary_semaphore& callback, int& count, int& live) {
    Lifetime lifetime(live);
    co_await EarlyCompletion{entered, callback};
    ++count;
}
} // namespace

int main() {
    const size_t initialLive = liveAllocations;
    int count = 0, live = 0;
    const size_t beforeCount = allocations, beforeBytes = allocationBytes;
    {
        auto task = Loop(count, live);
        assert(count == 0 && live == 0);
        std::cout << "frame_allocations," << allocations - beforeCount << "\nframe_bytes,"
                  << allocationBytes - beforeBytes << '\n';
        task.Resume();
        assert(count == 1 && live == 1);
        const auto start = Clock::now();
        for (int i = 0; i < 1000000; ++i)
            task.Resume();
        std::cout << "suspend_resume_ns," << Ns(start, 1000000) << '\n';
        assert(count == 1000001);
    }
    assert(live == 0);
    for (int i = 0; i < 10000; ++i) {
        auto abandoned = Loop(count, live);
        if (i % 2) abandoned.Resume();
    }
    assert(live == 0);
    count = 0;
    {
        auto task = Ready(count);
        const auto start = Clock::now();
        task.Resume();
        std::cout << "ready_await_ns," << Ns(start, 100000) << '\n';
        assert(count == 100000);
    }
    const auto creation = Clock::now();
    for (int i = 0; i < 100000; ++i) {
        auto task = Loop(count, live);
    }
    std::cout << "create_destroy_ns," << Ns(creation, 100000) << '\n';
    for (bool cancel : {false, true}) {
        for (int i = 0; i < 100; ++i) {
            std::mutex gate;
            std::binary_semaphore entered(0), callback(0);
            count = 0;
            auto task = Race(entered, callback, count, live);
            std::thread submitting([&] {
                std::lock_guard lock(gate);
                task.Resume();
            });
            entered.acquire();
            std::thread completing([&] {
                callback.release();
                std::lock_guard lock(gate);
                if (!cancel) task.Resume();
            });
            submitting.join();
            completing.join();
            assert(count == (cancel ? 0 : 1));
        }
        assert(live == 0);
    }
    count = 0;
    {
        auto task = Loop(count, live);
        std::binary_semaphore request(0), done(0);
        std::thread worker([&] {
            for (int i = 0; i < 10000; ++i) {
                request.acquire();
                task.Resume();
                done.release();
            }
        });
        const auto start = Clock::now();
        for (int i = 0; i < 10000; ++i) {
            request.release();
            done.acquire();
        }
        worker.join();
        std::cout << "cross_thread_roundtrip_ns," << Ns(start, 10000) << '\n';
        assert(count == 10000);
    }
    assert(live == 0 && liveAllocations == initialLive);
    std::cout << "lifetime_interleavings,passed\n";
}
