#pragma once
namespace literalSearchMetrics {
inline thread_local unsigned long long calls = 0, preparations = 0, copiedBytes = 0;
inline void Reset() noexcept { calls = preparations = copiedBytes = 0; }
}
