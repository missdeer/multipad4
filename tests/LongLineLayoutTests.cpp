#include <windows.h>
#include <psapi.h>
#include "Scintilla.h"
#include "SciLexer.h"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <source_location>
#include "LayoutMetrics.h"
#include "QAArtifacts.h"

// Layout tests do not dispatch the host's text case conversion command.
char* EditMapTextCase(int, const char*, size_t&, UINT) noexcept { std::terminate(); }

static void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Long-line layout regression at line " + std::to_string(where.line()));
}

static double ProcessCpuMilliseconds() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    Require(GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) != 0);
    const auto ticks = [](FILETIME value) {
        return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
    };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10000;
}

int main(int argc, char** argv) {
    try {
        Require(Scintilla_RegisterClasses(GetModuleHandleW(nullptr)) != 0);
        const bool metrics = argc > 1 && std::string(argv[1]) == "--metrics";
        const bool sample = argc > 1 && std::string(argv[1]) == "--sample";
        const bool capture = argc > 1 && std::string(argv[1]) == "--capture";
        if (capture) qaArtifactDirectory = std::filesystem::path("tmp") / "issue-133-layout" / std::filesystem::path(argv[0]).stem();
        layoutMetrics::enabled = metrics;
        const HWND window = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP,
            0, 0, 1000, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(window != nullptr);
        const auto send = [window](UINT message, WPARAM w = 0, LPARAM l = 0) {
            return SendMessageW(window, message, w, l);
        };
        send(SCI_SETCODEPAGE, SC_CP_UTF8);
        send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
        send(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
        send(SCI_STYLECLEARALL);
        if (capture) ShowWindow(window, SW_SHOWNOACTIVATE);
        const auto checkFreshLayout = [&] {
            const auto length = send(SCI_GETLENGTH);
            std::string text(static_cast<size_t>(length) + 1, '\0');
            send(SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
            const auto coordinates = [&] {
                send(SCI_SETXOFFSET, 0);
                std::vector<LRESULT> result;
                for (auto pos : {LRESULT(0), LRESULT(1), std::min<LRESULT>(length, 65535), length / 2, length}) {
                    if (pos > 0 && pos < length) pos = send(SCI_POSITIONAFTER, pos);
                    result.push_back(send(SCI_POINTXFROMPOSITION, 0, pos));
                    result.push_back(send(SCI_POINTYFROMPOSITION, 0, pos));
                }
                return result;
            };
            const auto cached = coordinates();
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            Require(cached == coordinates());
        };
        const HDC dc = GetDC(window);
        const auto printPage = [&] {
            Sci_RangeToFormatFull print{};
            print.hdc = dc;
            print.hdcTarget = dc;
            print.rc = {0, 0, 1000, 600};
            print.rcPage = print.rc;
            print.chrg = {0, send(SCI_GETLENGTH)};
            const auto end = send(SCI_FORMATRANGEFULL, 0, reinterpret_cast<LPARAM>(&print));
            Require(end > 0);
            send(SCI_FORMATRANGEFULL, 0, 0);
            return end;
        };
        puts("bytes,round,first_paint_ms,insert_paint_ms,middle_ms,end_ms,cpu_ms,peak_private_bytes,peak_working_set,middle_x,end_x");
        for (const size_t length : {size_t(128), size_t(1 << 20), size_t(8 << 20), size_t(32 << 20)}) {
            const int round = 0;
            const std::string text(length, 'a');
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            send(SCI_SETSEL, 0, 0);
            send(SCI_SETXOFFSET, 0);
            const auto timed = [&](const char* phase, auto action) {
                layoutMetrics::copied = layoutMetrics::styled = layoutMetrics::cleared = layoutMetrics::measured = layoutMetrics::allocated = 0;
                const auto start = std::chrono::steady_clock::now();
                action();
                const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                if (metrics) {
                    PROCESS_MEMORY_COUNTERS_EX memory{};
                    Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) != 0);
                    printf("work,%zu,%s,copy=%llu,style=%llu,clear=%llu,measure=%llu,allocate=%llu,working_set=%zu,private_bytes=%zu\n", length, phase,
                    static_cast<unsigned long long>(layoutMetrics::copied.load()), static_cast<unsigned long long>(layoutMetrics::styled.load()),
                    static_cast<unsigned long long>(layoutMetrics::cleared.load()), static_cast<unsigned long long>(layoutMetrics::measured.load()),
                    static_cast<unsigned long long>(layoutMetrics::allocated.load()), memory.WorkingSetSize, memory.PrivateUsage);
                }
                return elapsed;
            };
            const double cpuStart = ProcessCpuMilliseconds();
            const double paint = timed("paint", [&] { SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT); });
            if (capture && length == (32u << 20)) CaptureQAWindow(window, L"front");
            const double insert = timed("insert", [&] {
                send(WM_CHAR, 'b', 1);
                SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
            });
            LRESULT middleX = 0, endX = 0;
            const double middle = timed("middle", [&] { middleX = send(SCI_POINTXFROMPOSITION, 0, length / 2); });
            const double end = timed("end", [&] { endX = send(SCI_POINTXFROMPOSITION, 0, length); });
            const double cpu = ProcessCpuMilliseconds() - cpuStart;
            Require(middleX > 0 && endX >= middleX);
            if (capture && length == (32u << 20)) {
                send(SCI_GOTOPOS, length / 2);
                CaptureQAWindow(window, L"middle");
                send(SCI_GOTOPOS, length);
                CaptureQAWindow(window, L"end");
                send(SCI_GOTOPOS, 1);
            }
            Require(send(SCI_GETLENGTH) == static_cast<LRESULT>(length + 1));
            send(SCI_UNDO);
            Require(send(SCI_GETLENGTH) == static_cast<LRESULT>(length));
            send(SCI_REDO);
            Require(send(SCI_GETLENGTH) == static_cast<LRESULT>(length + 1));
            PROCESS_MEMORY_COUNTERS_EX memory{};
            Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) != 0);
            printf("%zu,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%zu,%zu,%lld,%lld\n", length, round, paint, insert, middle, end, cpu,
                memory.PeakPagefileUsage, memory.PeakWorkingSetSize,
                static_cast<long long>(middleX), static_cast<long long>(endX));
            std::array<char, 65537> buffer;
            for (size_t offset = 0; offset < length + 1;) {
                const size_t count = std::min(buffer.size() - 1, length + 1 - offset);
                Sci_TextRangeFull range{{static_cast<Sci_Position>(offset), static_cast<Sci_Position>(offset + count)}, buffer.data()};
                Require(send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range)) == static_cast<LRESULT>(count));
                const size_t first = offset == 0 ? 1 : 0;
                if (offset == 0) Require(buffer[0] == 'b');
                Require(std::all_of(buffer.begin() + first, buffer.begin() + count, [](char ch) { return ch == 'a'; }));
                offset += count;
            }
        }
        if (sample) {
            ReleaseDC(window, dc);
            DestroyWindow(window);
            Scintilla_ReleaseResources();
            return 0;
        }
        send(SCI_SETLEXER, SCLEX_CONTAINER);
        const std::string horizontal(256 * 1024, 'a');
        for (const int cache : {SC_CACHE_NONE, SC_CACHE_CARET, SC_CACHE_PAGE, SC_CACHE_DOCUMENT}) {
            send(SCI_SETLAYOUTCACHE, cache);
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(horizontal.c_str()));
            send(SCI_POINTXFROMPOSITION, 0, horizontal.size());
            send(SCI_INSERTTEXT, horizontal.size()/2, reinterpret_cast<LPARAM>("\tZ"));
            checkFreshLayout();
        }
        send(SCI_STYLESETFONT, 1, reinterpret_cast<LPARAM>("Arial"));
        send(SCI_STYLESETSIZE, 1, 24);
        const std::string multipleLines = "header\n" + horizontal;
        for (const int cache : {SC_CACHE_PAGE, SC_CACHE_DOCUMENT}) {
            send(SCI_SETLAYOUTCACHE, cache);
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(multipleLines.c_str()));
            send(SCI_POINTXFROMPOSITION, 0, multipleLines.size());
            send(SCI_INSERTTEXT, 100007, reinterpret_cast<LPARAM>("x"));
            const auto length = send(SCI_GETLENGTH);
            send(SCI_STARTSTYLING, 0);
            send(SCI_SETSTYLING, length, 1);
            Require(send(SCI_GETSTYLEINDEXAT, 0) == 1);
            const auto cachedX = send(SCI_POINTXFROMPOSITION, 0, length);
            std::string text(static_cast<size_t>(length) + 1, '\0');
            send(SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            send(SCI_STARTSTYLING, 0);
            send(SCI_SETSTYLING, length, 1);
            Require(cachedX == send(SCI_POINTXFROMPOSITION, 0, length));
        }
        send(SCI_STYLECLEARALL);
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(horizontal.c_str()));
        send(SCI_SETSCROLLWIDTH, 3000000);
        send(SCI_SETXOFFSET, 700000);
        SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const auto characterWidth = send(SCI_TEXTWIDTH, 0, reinterpret_cast<LPARAM>("a"));
        Require(characterWidth > 0);
        const auto target = (send(SCI_GETXOFFSET) + 200) / characterWidth;
        const auto targetX = send(SCI_POINTXFROMPOSITION, 0, target);
        Require(targetX > 0 && targetX < 1000);
        Require(send(SCI_POSITIONFROMPOINTCLOSE, targetX, 5) == target);
        send(SCI_SETSEL, target, target);
        send(WM_KEYDOWN, VK_RIGHT, 1);
        Require(send(SCI_GETCURRENTPOS) == target + 1);
        if (capture) CaptureQAWindow(window, L"horizontal-hit-test");
        send(SCI_SETXOFFSET, 0);
        const auto longPrintEnd = printPage();
        Require(longPrintEnd < send(SCI_GETLENGTH));
        printf("print_long_end,%lld\n", static_cast<long long>(longPrintEnd));
        for (const std::string unit : {std::string("\tASCII "), std::string("中文 日本語 😀 é ﬃ العربية ")}) {
            std::string text;
            for (int n = 0; n < 2000; ++n) text += unit;
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            for (const int wrap : {SC_WRAP_NONE, SC_WRAP_WORD}) {
                send(SCI_SETWRAPMODE, wrap);
                SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                unsigned long long hash = 1469598103934665603ULL;
                for (size_t pos = 0; pos < text.size();) {
                    const auto x = send(SCI_POINTXFROMPOSITION, 0, pos);
                    const auto y = send(SCI_POINTYFROMPOSITION, 0, pos);
                    hash = (hash ^ static_cast<unsigned long long>(x)) * 1099511628211ULL;
                    hash = (hash ^ static_cast<unsigned long long>(y)) * 1099511628211ULL;
                    pos = static_cast<size_t>(send(SCI_POSITIONAFTER, pos));
                }
                printf("coordinates,%zu,%d,%llu\n", text.size(), wrap, hash);
            }
        }
        send(SCI_SETWRAPMODE, SC_WRAP_NONE);
        SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        std::string edited;
        for (int n = 0; n < 30000; ++n) edited += "office\t中文 😀 é abcdefghijklmnopqrstuvwxyz ";
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(edited.c_str()));
        checkFreshLayout();
        for (const size_t offset : {size_t(0), size_t(65530), edited.size() / 2, edited.size() - 8}) {
            const auto pos = send(SCI_POSITIONAFTER, offset);
            send(SCI_POINTXFROMPOSITION, 0, send(SCI_GETLENGTH));
            send(SCI_INSERTTEXT, pos, reinterpret_cast<LPARAM>("\tZ😀"));
            checkFreshLayout();
            send(SCI_DELETERANGE, pos, 6);
            checkFreshLayout();
        }
        for (const int tabWidth : {3, 8}) {
            send(SCI_SETTABWIDTH, tabWidth);
            for (const int zoom : {100, 150}) {
                send(SCI_SETZOOM, zoom);
                checkFreshLayout();
            }
        }
        const HWND second = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP,
            0, 0, 1000, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(second != nullptr);
        const auto sendSecond = [second](UINT message, WPARAM w = 0, LPARAM l = 0) {
            return SendMessageW(second, message, w, l);
        };
        sendSecond(SCI_SETDOCPOINTER, 0, send(SCI_GETDOCPOINTER));
        sendSecond(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
        sendSecond(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
        sendSecond(SCI_STYLECLEARALL);
        sendSecond(SCI_SETZOOM, send(SCI_GETZOOM));
        sendSecond(SCI_SETTABWIDTH, send(SCI_GETTABWIDTH));
        SendMessageW(second, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const auto compareViews = [&] {
            const auto end = send(SCI_GETLENGTH);
            Require(sendSecond(SCI_GETLENGTH) == end);
            const auto secondWidth = sendSecond(SCI_POINTXFROMPOSITION, 0, end) - sendSecond(SCI_POINTXFROMPOSITION, 0, 0);
            const auto firstWidth = send(SCI_POINTXFROMPOSITION, 0, end) - send(SCI_POINTXFROMPOSITION, 0, 0);
            Require(secondWidth == firstWidth);
        };
        compareViews();
        send(SCI_INSERTTEXT, 70000, reinterpret_cast<LPARAM>("\tshared-view"));
        compareViews();
        send(SCI_UNDO);
        compareViews();
        DestroyWindow(second);
        send(SCI_STYLESETFONT, 1, reinterpret_cast<LPARAM>("Times New Roman"));
        send(SCI_STYLESETSIZE, 1, 13);
        const auto styledLength = send(SCI_GETLENGTH);
        send(SCI_POINTXFROMPOSITION, 0, styledLength);
        send(SCI_STARTSTYLING, 70000);
        send(SCI_SETSTYLING, 1000, 1);
        const auto styledX = send(SCI_POINTXFROMPOSITION, 0, styledLength);
        std::string styledText(static_cast<size_t>(styledLength) + 1, '\0');
        send(SCI_GETTEXT, styledText.size(), reinterpret_cast<LPARAM>(styledText.data()));
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(styledText.c_str()));
        send(SCI_STARTSTYLING, 70000);
        send(SCI_SETSTYLING, 1000, 1);
        Require(styledX == send(SCI_POINTXFROMPOSITION, 0, styledLength));
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(styledText.c_str()));
        for (const char* font : {"Consolas", "Arial"}) {
            send(SCI_STYLESETFONT, 0, reinterpret_cast<LPARAM>(font));
            send(SCI_STYLESETSIZE, 0, 14);
            checkFreshLayout();
        }
        send(SCI_SETCODEPAGE, 932);
        std::string dbcsText;
        for (int n = 0; n < 10000; ++n) dbcsText += "\x82\xa0\x82\xa2\tASCII ";
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(dbcsText.c_str()));
        checkFreshLayout();
        send(SCI_INSERTTEXT, send(SCI_POSITIONAFTER, 65535), reinterpret_cast<LPARAM>("\x82\xa0"));
        checkFreshLayout();
        send(SCI_SETCODEPAGE, SC_CP_UTF8);
        const std::string eolText = std::string(70000, 'a') + "\r\ntail\r\n";
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(eolText.c_str()));
        send(SCI_STYLESETBACK, 1, RGB(230, 240, 255));
        send(SCI_STYLESETBACK, 2, RGB(255, 240, 225));
        send(SCI_STYLESETEOLFILLED, 1, 1);
        send(SCI_STYLESETEOLFILLED, 2, 1);
        send(SCI_STARTSTYLING, 70000);
        send(SCI_SETSTYLING, 1, 1);
        send(SCI_SETSTYLING, 1, 2);
        send(SCI_GOTOPOS, 70000);
        for (const bool viewEol : {false, true}) {
            send(SCI_SETVIEWEOL, viewEol);
            SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
            printf("eol,%d,%lld,%lld\n", viewEol,
                static_cast<long long>(send(SCI_POINTXFROMPOSITION, 0, 70000)),
                static_cast<long long>(send(SCI_POINTXFROMPOSITION, 0, 70001)));
            if (capture) CaptureQAWindow(window, viewEol ? L"eol-visible" : L"eol-hidden");
        }
        send(SCI_SETVIEWEOL, 0);
        send(SCI_SETXOFFSET, 0);
        send(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE);
        send(SCI_SETBIDIRECTIONAL, SC_BIDIRECTIONAL_L2R);
        Require(send(SCI_GETTECHNOLOGY) == SC_TECHNOLOGY_DIRECTWRITE);
        std::string bidiText = "abc العربية 中文 é ﬃ\t";
        for (int n = 0; n < 17000; ++n) bidiText += "😀";
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bidiText.c_str()));
        const auto bidiEndX = send(SCI_POINTXFROMPOSITION, 0, bidiText.size());
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bidiText.c_str()));
        Require(bidiEndX == send(SCI_POINTXFROMPOSITION, 0, bidiText.size()));
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("abc العربية 中文 😀 é ﬃ\tabc العربية"));
        checkFreshLayout();
        if (capture) CaptureQAWindow(window, L"unicode-bidi");
        send(SCI_SETBIDIRECTIONAL, SC_BIDIRECTIONAL_DISABLED);
        send(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DEFAULT);
        printf("print_end,%lld\n", static_cast<long long>(printPage()));
        ReleaseDC(window, dc);
        DestroyWindow(window);
        Scintilla_ReleaseResources();
        return 0;
    } catch (const std::exception& error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
