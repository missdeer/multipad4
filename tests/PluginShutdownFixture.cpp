#include "PluginShutdownFixture.h"
#include <commctrl.h>
#include "PluginInterface.h"

namespace
{
PluginShutdownState* state = nullptr;
LRESULT CALLBACK Subclass(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (message == WM_DESTROY)
    {
        state->cleanedBeforeFrameDestroy = state->paneDestroyed == 1 &&
                                           state->dialogDestroyed == PluginShutdownState::dialogCount &&
                                           state->proxyDestroyed == 1 && state->secondProxyDestroyed == 1;
        RemoveWindowSubclass(window, Subclass, 1);
    }
    const LRESULT result = DefSubclassProc(window, message, w, l);
    // This store prevents a tail call from concealing a return into an unloaded DLL.
    if (message == WM_CLOSE)
    {
        state->returnedAfterShutdown = state->shutdown;
    }
    return result;
}
} // namespace

extern "C" __declspec(dllexport) BOOL __cdecl Install(HWND window, PluginShutdownState* shared)
{
    state = shared;
    return SetWindowSubclass(window, Subclass, 1, 0);
}
extern "C" __declspec(dllexport) void __cdecl Notify(SCNotification* notification)
{
    if (notification->nmhdr.code != NPPN_SHUTDOWN)
    {
        return;
    }
    if (++state->shutdown == 1)
    {
        state->nestedShutdownPassed = state->reenter(*state->host);
    }
}
extern "C" __declspec(dllexport) void __cdecl Observe(SCNotification* notification)
{
    if (notification->nmhdr.code == NPPN_SHUTDOWN)
    {
        ++state->observerShutdown;
    }
}
