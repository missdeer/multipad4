enum class SeekStrategy { Baseline, ILoader, DualDocument };
struct NotificationTestHooks {
    inline static bool enabled = true;
    inline static bool measuring = false;
    inline static size_t timers = 0, notifications = 0;
    inline static std::chrono::steady_clock::time_point finished;
    inline static std::chrono::steady_clock::time_point applied;
};
bool TaskPendingForTest() const {
    return pendingAction.has_value() || worker.Valid();
}
struct SeekTestHooks {
    inline static SeekStrategy strategy = SeekStrategy::DualDocument;
    inline static bool failSeekDecode = false;
    inline static bool failSeekLoad = false;
    inline static uint64_t seekCalls = 0;
    static void ResetCounters() noexcept { seekCalls = 0; }
    static void ResetFaults() noexcept {
        failSeekDecode = false;
        failSeekLoad = false;
    }
};
