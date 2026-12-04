    void FailForTest();
    static size_t RegistrySizeForTest(HWND owner);
    using IdentityQueryHook = void (*)(void* context, const std::filesystem::path& path);
    static void SetIdentityQueryHookForTest(IdentityQueryHook hook, void* context = nullptr);
    void SimulateOverflowForTest(void (*duringLostEvents)(void*) = nullptr, void* context = nullptr);
