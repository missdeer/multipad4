#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <source_location>
#include <string_view>
#include "Scintilla.h"
#include "GpuWakeupTest.h"

char* EditMapTextCase(int, const char*, size_t&, unsigned int) noexcept
{
    std::abort();
}

static void Require(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "GPU wakeup regression at line %u (requests %u, painted %d)\n", where.line(),
                     gpuWakeupTest::requests, static_cast<int>(gpuWakeupTest::painted));
        std::exit(1);
    }
}

static HWND CreateEditor(int technology, const char* text)
{
    HWND editor = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP, 0, 0, 640, 360, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    Require(editor != nullptr);
    SendMessageW(editor, SCI_SETTECHNOLOGY, technology, 0);
    Require(SendMessageW(editor, SCI_GETTECHNOLOGY, 0, 0) == technology);
    SendMessageW(editor, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text));
    return editor;
}

static gpuWakeupTest::PaintResult Paint(HWND editor)
{
    gpuWakeupTest::painted = gpuWakeupTest::PaintResult::None;
    HDC dc = GetDC(editor);
    Require(dc != nullptr);
    SendMessageW(editor, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    ReleaseDC(editor, dc);
    return gpuWakeupTest::painted;
}

static void CheckPopupFallback(HWND editor, UINT show, UINT cancel, const char* text)
{
    using namespace gpuWakeupTest;
    popupFallbacks = 0;
    SendMessageW(editor, show, 0, reinterpret_cast<LPARAM>(text));
    const auto redraw = [](HWND window, LPARAM owner) -> BOOL
    {
        if (GetWindow(window, GW_OWNER) == reinterpret_cast<HWND>(owner))
        {
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        }
        return TRUE;
    };
    EnumThreadWindows(GetCurrentThreadId(), redraw, reinterpret_cast<LPARAM>(editor));
    Require(popupFallbacks != 0);
    SendMessageW(editor, cancel, 0, 0);
}

int main(int argc, char** argv)
{
    using namespace gpuWakeupTest;
    const std::string_view scenario = argc > 1 ? argv[1] : "";
    Require(Scintilla_RegisterClasses(GetModuleHandleW(nullptr)) != 0);
    if (scenario == "--fallback")
    {
        failSoftware = true;
        HWND fallback = CreateEditor(SC_TECHNOLOGY_DIRECTWRITE, "fallback");
        Require(Paint(fallback) == PaintResult::Default);
        failSoftware = false;
        HWND next = CreateEditor(SC_TECHNOLOGY_DIRECTWRITEDC, "normal");
        Require(Paint(next) == PaintResult::Default && requests == 0);
        Require(DestroyWindow(fallback) && DestroyWindow(next));
        Scintilla_ReleaseResources();
        return 0;
    }
    if (scenario == "--no-worker")
    {
        failWork = true;
        HWND editor = CreateEditor(SC_TECHNOLOGY_DIRECTWRITE, "no thread pool");
        Require(Paint(editor) == PaintResult::Software && requests == 0);
        Require(Paint(editor) == PaintResult::Default && requests == 0);
        Require(DestroyWindow(editor));
        Scintilla_ReleaseResources();
        return 0;
    }
    resume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Require(resume != nullptr);
    HWND gdi = CreateEditor(SC_TECHNOLOGY_DEFAULT, "GDI");
    Require(Paint(gdi) == PaintResult::None && requests == 0);
    HWND first = CreateEditor(SC_TECHNOLOGY_DIRECTWRITE, "close before completion");
    abandonPaint = true;
    Require(Paint(first) == PaintResult::None && requests == 0);
    abandonPaint = false;
    Require(Paint(first) == PaintResult::Software && requests == 1);
    if (scenario == "--early-default")
    {
        failSoftwareBind = true;
        HWND second = CreateEditor(SC_TECHNOLOGY_DIRECTWRITEDC, "default before worker");
        Require(Paint(second) == PaintResult::Default);
        Require(DestroyWindow(first));
        Require(SetEvent(resume));
        Require(!WaitForProbeAndCheckTarget());
        Require(DestroyWindow(second) && DestroyWindow(gdi));
        Scintilla_ReleaseResources();
        CloseHandle(resume);
        return 0;
    }
    if (scenario == "--close" || scenario == "--gdi")
    {
        if (scenario == "--close")
        {
            Require(DestroyWindow(first));
            Require(SetEvent(resume));
        }
        else
        {
            Require(SetEvent(resume));
            Require(WaitForProbeAndCheckTarget());
            SendMessageW(first, SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DEFAULT, 0);
            Require(!WaitForProbeAndCheckTarget());
            Require(DestroyWindow(first));
        }
        Require(!WaitForProbeAndCheckTarget());
        Require(DestroyWindow(gdi));
        Scintilla_ReleaseResources();
        CloseHandle(resume);
        return 0;
    }
    failSoftware = true;
    CheckPopupFallback(first, SCI_AUTOCSHOW, SCI_AUTOCCANCEL, "alpha beta");
    CheckPopupFallback(first, SCI_CALLTIPSHOW, SCI_CALLTIPCANCEL, "function()");
    failSoftware = false;
    HWND second = CreateEditor(SC_TECHNOLOGY_DIRECTWRITEDC, "keep");
    HWND third = CreateEditor(SC_TECHNOLOGY_DIRECT_WRITE_1, "WARP");
    HWND retry = CreateEditor(SC_TECHNOLOGY_DIRECT_WRITE_1, "failed hardware handoff");
    Require(Paint(retry) == PaintResult::Software);
    HWND other = CreateEditor(SC_TECHNOLOGY_DIRECTWRITERETAIN, "switch");
    Require(Paint(second) == PaintResult::Software && Paint(third) == PaintResult::Software &&
            Paint(other) == PaintResult::Software && requests == 1);
    Require(DestroyWindow(first));
    SendMessageW(other, SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DEFAULT, 0);
    SendMessageW(second, SCI_SETSEL, 1, 3);
    Require(SetEvent(resume));
    const auto deadline = GetTickCount64() + 10000;
    while (Paint(second) == PaintResult::Software && GetTickCount64() < deadline)
    {
        Sleep(1);
    }
    Require(painted == PaintResult::Default);
    // A partial update must repaint the entire new swap chain on the first hardware frame.
    RECT caret{10, 10, 12, 28};
    ValidateRect(third, nullptr);
    InvalidateRect(third, &caret, FALSE);
    painted = PaintResult::None;
    fullPaint = false;
    SendMessageW(third, WM_PAINT, 0, 0);
    Require(painted == PaintResult::Default && fullPaint);
    failSwapChain = true;
    Require(Paint(retry) == PaintResult::Software);
    failSwapChain = false;
    Require(Paint(retry) == PaintResult::Software);
    Require(SendMessageW(second, SCI_GETANCHOR, 0, 0) == 1);
    Require(SendMessageW(second, SCI_GETCURRENTPOS, 0, 0) == 3);
    Require(SendMessageW(other, SCI_GETTECHNOLOGY, 0, 0) == SC_TECHNOLOGY_DEFAULT && Paint(other) == PaintResult::None);
    HWND late = CreateEditor(SC_TECHNOLOGY_DIRECTWRITE, "normal");
    Require(Paint(late) == PaintResult::Default && requests == 1);
    for (HWND editor : {gdi, second, third, retry, other, late})
    {
        Require(DestroyWindow(editor));
    }
    Scintilla_ReleaseResources();
    CloseHandle(resume);
}
