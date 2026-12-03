    friend void RunSearchRetirementTests(MainFrame& frame);
    friend void RunFileSearchWakeupTests(MainFrame& frame);
    friend void RunFileSearchWakeupBenchmark(MainFrame& frame, const wchar_t* output);
    std::function<void()> beforeOpenSearchLaunch;
