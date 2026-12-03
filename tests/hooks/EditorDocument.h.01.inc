struct LoadTestHooks {
    inline static int failAddDataOnChunk = 0;
    inline static int failAddDataStatus = SC_STATUS_BADALLOC;
    inline static bool corruptLoadedLength = false;
    inline static bool failConvertToDocument = false;
    inline static bool failConfigureLexer = false;
    inline static uint64_t configureLexerCalls = 0;
    inline static uint64_t stagingWindowCreations = 0;
    inline static uint64_t loaderCreations = 0;
    inline static uint64_t documentAllocations = 0;
    static void ResetCounters() noexcept {
        configureLexerCalls = 0;
        stagingWindowCreations = 0;
        loaderCreations = 0;
        documentAllocations = 0;
    }
    static void ResetFaults() noexcept {
        failAddDataOnChunk = 0;
        failAddDataStatus = SC_STATUS_BADALLOC;
        corruptLoadedLength = false;
        failConvertToDocument = false;
        failConfigureLexer = false;
    }
};
