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
    identityQueryHookContext.store(context, std::memory_order_release);
    identityQueryHook.store(hook, std::memory_order_release);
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
