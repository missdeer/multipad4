#pragma once
#include <windows.h>

namespace gpuWakeupTest
{
enum class PaintResult
{
    None,
    Software,
    Default
};
inline HANDLE resume = nullptr;
inline unsigned requests = 0;
inline PaintResult painted = PaintResult::None;
inline bool failSoftware = false;
inline bool failSoftwareBind = false;
inline bool failWork = false;
inline bool failSwapChain = false;
inline bool abandonPaint = false;
inline bool fullPaint = false;
inline unsigned popupFallbacks = 0;
bool WaitForProbeAndCheckTarget() noexcept;
} // namespace gpuWakeupTest
