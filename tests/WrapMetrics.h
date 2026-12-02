#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace wrapMetrics {
inline bool enabled = false;
inline std::atomic<uint64_t> attempts{}, claims{}, lines{}, cacheLocks{}, lockWait{}, poolSetup{}, poolWait{}, longestWorker{};
inline uint64_t Now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline void Count(std::atomic<uint64_t>& value, uint64_t count = 1) { if (enabled) value.fetch_add(count, std::memory_order_relaxed); }
inline void Reset() { attempts = claims = lines = cacheLocks = lockWait = poolSetup = poolWait = longestWorker = 0; }
struct Worker {
    uint64_t start = enabled ? Now() : 0;
    ~Worker() {
        if (!start) return;
        const uint64_t time = Now() - start;
        uint64_t previous = longestWorker.load(std::memory_order_relaxed);
        while (previous < time && !longestWorker.compare_exchange_weak(previous, time, std::memory_order_relaxed)) {}
    }
};
template<class Mutex> struct Lock {
    Mutex& mutex;
    explicit Lock(Mutex& value) : mutex(value) {
        const uint64_t start = enabled ? Now() : 0;
        mutex.lock();
        if (start) { Count(cacheLocks); Count(lockWait, Now() - start); }
    }
    ~Lock() { mutex.unlock(); }
};
}
