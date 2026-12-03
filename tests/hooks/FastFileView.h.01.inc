enum class SeekStrategy { Baseline, ILoader, DualDocument };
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
