namespace testing {
inline std::atomic<unsigned long long> queueWaitNs{0}, publishCalls{0}, workerNs{0}, enumerateNs{0}, openNs{0};
inline std::atomic<unsigned long long> readNs{0}, validationNs{0}, decodeNs{0}, consumerNs{0}, pageFaults{0};
inline std::atomic<long long> lastWorkerEndNs{0};
inline std::atomic<size_t> activeWorkers{0}, peakWorkers{0}, peakQueueBytes{0}, peakQueueCount{0};
using VerifyHook = void (*)(void* context, const std::filesystem::path& path);
inline std::mutex verifyHookMutex;
inline VerifyHook verifyHook = nullptr;
inline void* verifyHookContext = nullptr;
} // namespace testing
