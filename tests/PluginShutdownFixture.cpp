#include "PluginShutdownFixture.h"
#include <commctrl.h>
#include "PluginInterface.h"

namespace {
HWND owner = nullptr;
PluginShutdownState* state = nullptr;
LRESULT CALLBACK Subclass(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    const LRESULT result = DefSubclassProc(window, message, w, l);
    // This store prevents a tail call from concealing a return into an unloaded DLL.
    if (message == WM_CLOSE) state->returnedAfterShutdown = state->shutdown;
    return result;
}
} // namespace

extern "C" __declspec(dllexport) BOOL __cdecl Install(HWND window, PluginShutdownState* shared) {
    owner = window;
    state = shared;
    return SetWindowSubclass(window, Subclass, 1, 0);
}
extern "C" __declspec(dllexport) void __cdecl Notify(SCNotification* notification) {
    if (notification->nmhdr.code != NPPN_SHUTDOWN) return;
    ++state->shutdown;
    RemoveWindowSubclass(owner, Subclass, 1);
}
