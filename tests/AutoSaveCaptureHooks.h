#pragma once
#include <atomic>
#include <filesystem>
#include <chrono>
#include <functional>
namespace autosavetest {
inline bool baselineCapture = false;
inline size_t rangeCopies = 0, captureCopies = 0, captureSlices = 0;
using WriteGate = void (*)(const std::filesystem::path&, bool);
inline std::atomic<WriteGate> beforeWrite = nullptr;
inline bool completionExperiment = false;
inline bool measureCompletion = false;
inline std::function<void()> notifyCompletion;
inline std::chrono::steady_clock::time_point writeFinished;
inline std::chrono::steady_clock::time_point applied;
inline size_t workTimerCount = 0;
} // namespace autosavetest
