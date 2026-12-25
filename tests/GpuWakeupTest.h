#pragma once
#include <windows.h>

namespace gpuWakeupTest
{
enum class PaintResult
{
    None,
    Software,
    Default,
    Failed
};
inline HANDLE resume = nullptr;
inline unsigned requests = 0;
inline PaintResult painted = PaintResult::None;
inline bool failSoftware = false;
inline bool fullPaint = false;
inline unsigned popupFallbacks = 0;
bool WaitForProbeAndCheckTarget() noexcept;
} // namespace gpuWakeupTest
