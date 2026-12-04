namespace testing {
using VerifyHook = void (*)(void* context, const std::filesystem::path& path);
inline std::mutex verifyHookMutex;
inline VerifyHook verifyHook = nullptr;
inline void* verifyHookContext = nullptr;
} // namespace testing
