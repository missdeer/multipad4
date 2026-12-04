{
    files::testing::VerifyHook hook = nullptr;
    void* context = nullptr;
    {
        std::lock_guard hookGuard(files::testing::verifyHookMutex);
        hook = files::testing::verifyHook;
        context = files::testing::verifyHookContext;
    }
    if (hook) hook(context, *path);
}
