#pragma once
#include <atomic>
#include <cstdint>

namespace layoutMetrics {
inline bool enabled = false;
inline std::atomic<uint64_t> copied{0}, styled{0}, cleared{0}, measured{0}, allocated{0};
inline void Count(std::atomic<uint64_t>& counter, uint64_t bytes) noexcept {
    if (enabled) counter.fetch_add(bytes, std::memory_order_relaxed);
}
}
