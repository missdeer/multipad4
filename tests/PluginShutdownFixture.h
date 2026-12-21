#pragma once
#include <windows.h>

class PluginHost;
struct PluginShutdownState
{
    static constexpr LONG dialogCount = 3;
    PluginHost* host = nullptr;
    bool (*reenter)(PluginHost&) = nullptr;
    LONG shutdown = 0;
    LONG observerShutdown = 0;
    LONG paneDestroyed = 0, dialogDestroyed = 0, proxyDestroyed = 0, secondProxyDestroyed = 0;
    bool nestedShutdownPassed = false;
    bool cleanedBeforeFrameDestroy = false;
    volatile LONG returnedAfterShutdown = 0;
};
