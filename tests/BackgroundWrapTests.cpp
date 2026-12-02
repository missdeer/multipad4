#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#include <source_location>
#include "Scintilla.h"
#include "BackgroundWrapMetrics.h"

char* EditMapTextCase(int, const char*, size_t&, unsigned int) noexcept { std::terminate(); }
static void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Background wrap regression at line " + std::to_string(where.line()));
}
static constexpr UINT Job = 0x8300, Pending = 0x8301, Idle = 5001;
static double Ms(auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); }
static double Cpu() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](FILETIME time) { return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10000;
}
int main(int argc, char**) {
    try {
        Require(Scintilla_RegisterClasses(GetModuleHandleW(nullptr)) != 0);
        const bool benchmark = argc > 1;
        std::string text;
        for (int line = 0; line < 4000; ++line) text += "alpha beta gamma delta epsilon zeta eta theta 中文 😀\n";
        for (int technology : {SC_TECHNOLOGY_DEFAULT, SC_TECHNOLOGY_DIRECTWRITE}) {
            const auto create = [&] {
                HWND window = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP, 0, 0, 640, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                Require(window != nullptr);
                SendMessageW(window, SCI_SETTECHNOLOGY, technology, 0);
                SendMessageW(window, SCI_SETCODEPAGE, SC_CP_UTF8, 0);
                SendMessageW(window, SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
                SendMessageW(window, SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
                SendMessageW(window, SCI_STYLECLEARALL, 0, 0);
                SendMessageW(window, SCI_SETWRAPMODE, SC_WRAP_WORD, 0);
                SendMessageW(window, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
                SendMessageW(window, SCI_SETLEXER, 0, 0);
                SendMessageW(window, SCI_STYLESETSIZE, 1, 18);
                SendMessageW(window, SCI_STARTSTYLING, 1000, 0);
                SendMessageW(window, SCI_SETSTYLING, 3000, 1);
                SendMessageW(window, SCI_ANNOTATIONSETTEXT, 200, reinterpret_cast<LPARAM>("note\nsecond"));
                return window;
            };
            HWND window = create();
            backgroundWrapMetrics::Reset();
            const auto send = [window](UINT message, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(window, message, w, l); };
            const auto tick = [&] { send(Idle, GetTickCount() - 100, 1); };
            const auto drain = [&] {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                do {
                    tick();
                    if (!send(Pending) && !send(Job)) return;
                    Sleep(1);
                } while (std::chrono::steady_clock::now() < deadline);
                std::fprintf(stderr, "drain timeout job=%lld pending=%lld first=%lld failed=%lld gen=%lld jobgen=%lld\n", send(Job), send(Pending), send(0x8302), send(0x8303), send(0x8304), send(0x8305));
                Require(false);
            };
            if (benchmark) {
                const auto beginning = std::chrono::steady_clock::now();
                const double cpuStart = Cpu();
                for (int round = 0; round < 80; ++round) {
                    const auto start = std::chrono::steady_clock::now();
                    tick();
                    const double idleMs = Ms(std::chrono::steady_clock::now() - start);
                    const auto inputStart = std::chrono::steady_clock::now();
                    send(SCI_SETEMPTYSELECTION, 0);
                    if (round % 8 == 0) send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("x"));
                    if (round % 16 == 0) SetWindowPos(window, nullptr, 0, 0, (round % 32) ? 640 : 620, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                    const double inputMs = Ms(std::chrono::steady_clock::now() - inputStart);
                    PROCESS_MEMORY_COUNTERS memory{};
                    GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
                    std::printf("%d,%d,%.6f,%.6f,%lld,%zu\n", technology, round, idleMs, inputMs, static_cast<long long>(send(Job)), memory.PeakPagefileUsage);
                    Sleep(1);
                }
                if (send(Pending) || send(Job)) drain();
                for (int pass = 0; pass < 64; ++pass) send(SCI_ENSUREVISIBLE, 4000);
                const double completion = Ms(std::chrono::steady_clock::now() - beginning);
                const double cpuUsed = Cpu() - cpuStart;
                const auto closeStart = std::chrono::steady_clock::now();
                DestroyWindow(window);
                std::printf("summary,%d,%.6f,%.6f,%.6f,%llu,%llu,%llu,%llu\n", technology, completion, cpuUsed, Ms(std::chrono::steady_clock::now() - closeStart), backgroundWrapMetrics::queued, backgroundWrapMetrics::copiedBytes, backgroundWrapMetrics::committed, backgroundWrapMetrics::discarded);
                const HWND small = create();
                SendMessageW(small, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("ordinary small text\nsecond line"));
                for (int round = 0; round < 40; ++round) {
                    const auto start = std::chrono::steady_clock::now();
                    SendMessageW(small, Idle, GetTickCount() - 100, 1);
                    std::printf("small,%d,%d,%.6f\n", technology, round, Ms(std::chrono::steady_clock::now() - start));
                }
                Require(SendMessageW(small, Job, 0, 0) == 0);
                DestroyWindow(small);
                continue;
            }
            for (int pass = 0; pass < 20 && !send(Job); ++pass) tick();
            Require(send(Job) != 0);
            send(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_STANDARD);
            drain();
            Require(backgroundWrapMetrics::committed > 0);
            for (int line = 0; line < 4000; ++line) Require(send(SCI_VISIBLEFROMDOCLINE, line + 1) - send(SCI_VISIBLEFROMDOCLINE, line) == send(SCI_WRAPCOUNT, line) + send(SCI_ANNOTATIONGETLINES, line));
            send(SCI_SETWRAPMODE, SC_WRAP_NONE);
            send(SCI_SETWRAPMODE, SC_WRAP_WORD);
            for (int pass = 0; pass < 20 && !send(Job); ++pass) tick();
            Require(send(Job) != 0);
            send(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_HIDDEN);
            drain();
            for (int line = 0; line < 4000; ++line) Require(send(SCI_VISIBLEFROMDOCLINE, line + 1) - send(SCI_VISIBLEFROMDOCLINE, line) == send(SCI_WRAPCOUNT, line));
            send(SCI_SETWRAPMODE, SC_WRAP_NONE);
            send(SCI_SETWRAPMODE, SC_WRAP_WORD);
            for (int pass = 0; pass < 20 && !send(Job); ++pass) tick();
            for (int action = 0; action < 7; ++action) {
                if (action == 0) { send(SCI_INSERTTEXT, 300, reinterpret_cast<LPARAM>("x\n")); send(SCI_UNDO); send(SCI_REDO); }
                else if (action == 1) { send(SCI_STYLESETSIZE, STYLE_DEFAULT, 13); send(SCI_STYLECLEARALL); }
                else if (action == 2) send(SCI_SETZOOM, 150);
                else if (action == 3) { SetWindowPos(window, nullptr, 0, 0, 320, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
                else if (action == 4) { send(SCI_SETLEXER, 0); send(SCI_COLOURISE, 0, -1); }
                else if (action == 5) { send(SCI_GOTOLINE, 2000); }
                else { send(SCI_SETTABWIDTH, 3); send(SCI_ANNOTATIONSETTEXT, 200, reinterpret_cast<LPARAM>("note\nsecond")); send(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_STANDARD); }
                tick();
            }
            drain();
            std::vector<LRESULT> wrapped;
            const auto count = send(SCI_GETLINECOUNT);
            for (int line = 0; line < count; ++line) {
                wrapped.push_back(send(SCI_WRAPCOUNT, line));
                Require(send(SCI_VISIBLEFROMDOCLINE, line + 1) - send(SCI_VISIBLEFROMDOCLINE, line) == wrapped.back() + send(SCI_ANNOTATIONGETLINES, line));
            }
            // Rewrap synchronously from the same document/configuration as an exact oracle.
            send(SCI_SETWRAPMODE, SC_WRAP_NONE);
            send(SCI_SETWRAPMODE, SC_WRAP_WORD);
            for (int pass = 0; pass < 64; ++pass) send(SCI_ENSUREVISIBLE, count);
            for (int line = 0; line < count; ++line) Require(send(SCI_WRAPCOUNT, line) == wrapped[line]);
            const HWND peer = create();
            SendMessageW(peer, SCI_SETDOCPOINTER, 0, send(SCI_GETDOCPOINTER));
            SendMessageW(peer, Idle, GetTickCount() - 100, 1);
            SendMessageW(peer, Idle, GetTickCount() - 100, 1);
            send(SCI_INSERTTEXT, 500, reinterpret_cast<LPARAM>("changed"));
            DestroyWindow(peer);
            send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            for (int pass = 0; pass < 20 && !send(Job); ++pass) tick();
            Require(send(Job) != 0);
            send(SCI_SETDOCPOINTER, 0, 0);
            drain();
            Require(send(SCI_GETLENGTH) == 0);
            DestroyWindow(window);
            window = create();
            for (int pass = 0; pass < 20 && !SendMessageW(window, Job, 0, 0); ++pass) SendMessageW(window, Idle, GetTickCount() - 100, 1);
            Require(SendMessageW(window, Job, 0, 0) != 0);
            const auto closeStart = std::chrono::steady_clock::now();
            DestroyWindow(window);
            std::printf("active_close,%d,%.6f\n", technology, Ms(std::chrono::steady_clock::now() - closeStart));
        }
        Scintilla_ReleaseResources();
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
