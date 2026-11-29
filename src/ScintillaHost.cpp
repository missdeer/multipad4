// Host services required by the notepad4 Scintilla fork (not upstream Scintilla).
#include <windows.h>
#include <cstddef>
HANDLE g_hDefaultHeap = GetProcessHeap();
UINT g_uSystemDPI = USER_DEFAULT_SCREEN_DPI;
UINT g_DarkModeStatus = 0; // The host currently uses the native light completion-list theme.
WCHAR defaultTextFontName[LF_FACESIZE] = L"Consolas";
unsigned int dwUrlThreshold = 256;
