    friend class FileWakeupProbe;
    friend void RunSearchRetirementTests(MainFrame& frame);
    friend void RunFileSearchWakeupTests(MainFrame& frame, const wchar_t* output);
    friend void RunFileSearchWakeupBenchmark(MainFrame& frame, const wchar_t* output);
    friend void RunFileReplaceWakeupBenchmark(MainFrame& frame, const wchar_t* output);
    friend void RunFileReplaceWakeupTests(MainFrame& frame, const wchar_t* output);
    bool HasPendingReplacement() const {
        return replaceWalk != nullptr || !replaceTasks.empty() || !deferredOpens.empty();
    }
    std::function<void()> afterOpenSearchSlice;
    std::function<void()> beforeOpenSearchLaunch;
    std::function<void(const std::filesystem::path&)> beforeReplacePrepare;
    std::function<void(const std::filesystem::path&)> onReplaceCommitLaunch;
