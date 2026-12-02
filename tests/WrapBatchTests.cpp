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
#include "WrapMetrics.h"
#include "LayoutMetrics.h"

char* EditMapTextCase(int, const char*, size_t&, unsigned int) noexcept { std::terminate(); }
static void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Wrap batching regression at line " + std::to_string(where.line()));
}
static double CpuMilliseconds() {
    FILETIME created{}, exited{}, kernel{}, user{};
    Require(GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) != 0);
    const auto ticks = [](FILETIME value) { return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10000;
}

int main(int argc, char** argv) {
    try {
        Require(Scintilla_RegisterClasses(GetModuleHandleW(nullptr)) != 0);
        const bool benchmark = argc > 1;
        const bool metrics = benchmark && std::string(argv[1]).starts_with("--metrics");
        const bool focused = benchmark && (std::string(argv[1]) == "--focused" || std::string(argv[1]) == "--metrics-focused");
        for (int technology : {SC_TECHNOLOGY_DEFAULT, SC_TECHNOLOGY_DIRECTWRITE}) {
            for (int scenario = 0; scenario < 5; ++scenario) {
                if (focused && scenario == 1) continue;
                std::string text;
                const int count = scenario == 3 ? 20 : (scenario == 4 ? 1000 : 20000);
                for (int line = 0; line < count; ++line) {
                    if (scenario == 0 || scenario == 3) text += "short line\n";
                    else if (scenario == 4) {
                        for (int word = 0; word < 100; ++word) text += "alpha beta gamma delta ";
                        text += "\n";
                    }
                    else if (scenario == 1) text += "alpha beta gamma delta epsilon zeta eta theta iota kappa 中文 😀\n";
                    else if (line % 997 == 0) text += std::string(20000, 'a') + "\n";
                    else text += "mixed short\tline words words words words 中文\n";
                }
                for (int cache : {SC_CACHE_PAGE, SC_CACHE_DOCUMENT}) {
                    const HWND window = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP, 0, 0, 640, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                    Require(window != nullptr);
                    const auto send = [window](UINT message, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(window, message, w, l); };
                    send(SCI_SETTECHNOLOGY, technology);
                    send(SCI_SETCODEPAGE, SC_CP_UTF8);
                    send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
                    send(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
                    send(SCI_STYLECLEARALL);
                    send(SCI_SETLAYOUTCACHE, cache);
                    send(SCI_SETWRAPMODE, SC_WRAP_WORD);
                    unsigned long long expected = 0;
                    for (int round = 0; round < (benchmark ? 7 : 2); ++round) {
                        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
                        for (int line = 0; line < count; line += 197) send(SCI_ANNOTATIONSETTEXT, line, reinterpret_cast<LPARAM>("note\nsecond"));
                        send(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_STANDARD);
                        const auto wrapAll = [&] {
                            // Existing EnsureVisible dispatches bounded wrapping; repeat past the initial adaptive budget.
                            for (int pass = 0; pass < 64; ++pass) send(SCI_ENSUREVISIBLE, count);
                        };
                        const double cpu = CpuMilliseconds();
                        wrapMetrics::Reset();
                        wrapMetrics::enabled = metrics;
                        layoutMetrics::measured = 0;
                        layoutMetrics::enabled = metrics;
                        const auto start = std::chrono::steady_clock::now();
                        wrapAll();
                        const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                        const double usedCpu = CpuMilliseconds() - cpu;
                        wrapMetrics::enabled = false;
                        layoutMetrics::enabled = false;
                        if (metrics) std::printf("work,%d,%d,%d,%d,attempts=%llu,claims=%llu,line_visits=%llu,locks=%llu,lock_wait_ns=%llu,pool_setup_ns=%llu,pool_wait_ns=%llu,longest_worker_ns=%llu\n", technology, scenario, cache, round,
                            wrapMetrics::attempts.load(), wrapMetrics::claims.load(), wrapMetrics::lines.load(), wrapMetrics::cacheLocks.load(), wrapMetrics::lockWait.load(), wrapMetrics::poolSetup.load(), wrapMetrics::poolWait.load(), wrapMetrics::longestWorker.load());
                        if (metrics) std::printf("measured_bytes,%llu\n", layoutMetrics::measured.load());
                        unsigned long long hash = 1469598103934665603ULL;
                        for (int line = 0; line < count; ++line) {
                            const auto wrapped = send(SCI_WRAPCOUNT, line);
                            const auto height = send(SCI_VISIBLEFROMDOCLINE, line + 1) - send(SCI_VISIBLEFROMDOCLINE, line);
                            Require(height == wrapped + send(SCI_ANNOTATIONGETLINES, line));
                            hash = (hash ^ static_cast<unsigned long long>(wrapped)) * 1099511628211ULL;
                            hash = (hash ^ static_cast<unsigned long long>(height)) * 1099511628211ULL;
                        }
                        if (round == 0) expected = hash;
                        else Require(hash == expected);
                        PROCESS_MEMORY_COUNTERS memory{};
                        Require(GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)) != 0);
                        std::printf("%d,%d,%d,%d,%.6f,%.6f,%zu,%llu\n", technology, scenario, cache, round, elapsed, usedCpu, memory.PeakPagefileUsage, hash);
                        if (!benchmark) {
                            send(SCI_SETFIRSTVISIBLELINE, send(SCI_VISIBLEFROMDOCLINE, std::min(123, count / 2)));
                            const auto anchor = send(SCI_DOCLINEFROMVISIBLE, send(SCI_GETFIRSTVISIBLELINE));
                            for (int width : {320, 960, 640}) {
                                SetWindowPos(window, nullptr, 0, 0, width, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                                wrapAll();
                                Require(send(SCI_DOCLINEFROMVISIBLE, send(SCI_GETFIRSTVISIBLELINE)) == anchor);
                            }
                        }
                    }
                    DestroyWindow(window);
                }
            }
        }
        Scintilla_ReleaseResources();
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
