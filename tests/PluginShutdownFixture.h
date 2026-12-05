#pragma once
#include <windows.h>

struct PluginShutdownState {
    LONG shutdown = 0;
    volatile LONG returnedAfterShutdown = 0;
};
