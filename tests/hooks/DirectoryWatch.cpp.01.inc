void DirectoryWatch::FailForTest() {
    if (!state) return;
    {
        std::lock_guard lock(state->mutex);
        CancelIoEx(state->directory, &state->overlapped);
    }
    WaitForThreadpoolIoCallbacks(state->io, FALSE);
    std::lock_guard lock(state->mutex);
    state->error = ERROR_ACCESS_DENIED;
}
size_t DirectoryWatch::RegistrySizeForTest(HWND owner) {
    const auto found = State::registry.find(owner);
    return found == State::registry.end() ? 0 : found->second.size();
}
void DirectoryWatch::SetIdentityQueryHookForTest(IdentityQueryHook hook, void* context) {
    std::unique_lock lock(identityQueryHookMutex);
    identityQueryHook = nullptr;
    identityQueryHookContext = nullptr;
    identityQueryHookIdle.wait(lock, [] { return activeIdentityQueryHooks == 0; });
    identityQueryHook = hook;
    identityQueryHookContext = context;
}
void DirectoryWatch::SimulateOverflowForTest(void (*duringLostEvents)(void*), void* context) {
    if (!state) return;
    {
        std::lock_guard lock(state->mutex);
        CancelIoEx(state->directory, &state->overlapped);
    }
    WaitForThreadpoolIoCallbacks(state->io, FALSE);
    if (duringLostEvents) duringLostEvents(context);
    State::Complete(nullptr, state.get(), nullptr, ERROR_NOTIFY_ENUM_DIR, 0, nullptr);
}
