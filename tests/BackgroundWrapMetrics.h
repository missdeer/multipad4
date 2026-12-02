#pragma once
#include <cstdint>

namespace backgroundWrapMetrics {
inline uint64_t queued = 0, copiedBytes = 0, committed = 0, discarded = 0;
inline void Reset() { queued = copiedBytes = committed = discarded = 0; }
struct Completion {
    bool accepted = false;
    ~Completion() { if (!accepted) ++discarded; }
};
}
