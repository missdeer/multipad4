#include "Layout.h"
#include <windows.h>
#include "Scintilla.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <exception>
#include <string>
#include <string_view>

template <bool Highway> HWY_NOINLINE auto CalledWidths(const layout::Positions& positions)
{
    return Highway ? simd::fixed::Widths(positions) : layout::OriginalWidths(positions);
}

// The probe only queries coordinates.
char* EditMapTextCase(int, const char*, size_t&, UINT) noexcept
{
    std::terminate();
}

int main()
{
    const auto instance = GetModuleHandleW(nullptr);
    if (!Scintilla_RegisterClasses(instance))
    {
        return 1;
    }
    std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window(
        CreateWindowExW(0, L"Scintilla", L"", WS_POPUP, 0, 0, 4096, 600, nullptr, nullptr, instance, nullptr),
        DestroyWindow);
    if (!window)
    {
        return 1;
    }
    const auto send = [&](UINT message, WPARAM w = 0, LPARAM l = 0)
    {
        return SendMessageW(window.get(), message, w, l);
    };
    send(SCI_SETCODEPAGE, SC_CP_UTF8);
    send(SCI_SETLAYOUTCACHE, SC_CACHE_NONE);
    send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
    send(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
    send(SCI_STYLECLEARALL);
    std::cout << "operation,size,round,hwy,ns,x,runs,fonts,fills\n";
    using Clock = std::chrono::steady_clock;
    using namespace layout;
    for (const size_t length : {7, 16, 31, 127, 128, 129, 143, 255, 256, 257})
    {
        // Even SC_CACHE_NONE keeps one caret slot and one other line. Alternate two non-caret lines.
        const std::string line(length, 'x');
        std::string text;
        text.append(1, '\n').append(line).append(1, '\n').append(line);
        probe = {};
        send(SCI_STYLECLEARALL);
        send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
        send(SCI_GOTOPOS, 0);
        const auto expected = send(SCI_POINTXFROMPOSITION, 0, length + 1);
        if (expected <= 0 || probe.fonts == 0 || OriginalWidths(probe.measured) != simd::fixed::Widths(probe.measured))
        {
            std::cerr << "Invalid font measurements " << length << ' ' << expected << ' ' << probe.fonts << '\n';
            return 1;
        }
        if (length == 16)
        {
            const Positions* volatile measured = &probe.measured;
            for (const bool call : {false, true})
            {
                for (int round = 0; round < 11; ++round)
                {
                    for (int order = 0; order < 2; ++order)
                    {
                        const bool hwy = (round + order) % 2;
                        constexpr int count = 32768;
                        const auto start = Clock::now();
                        int sum = 0;
                        for (int iteration = 0; iteration < count; ++iteration)
                        {
                            const auto [lo, hi] =
                                call ? (hwy ? CalledWidths<true>(*measured) : CalledWidths<false>(*measured))
                                     : (hwy ? simd::fixed::Widths(*measured) : OriginalWidths(*measured));
                            sum += hi - lo < 0.000001 * lo;
                        }
                        const auto ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / count;
                        if (sum != count)
                        {
                            std::cerr << "Expected a monospaced font\n";
                            return 1;
                        }
                        std::cout << (call ? "widths_call" : "widths") << ",99," << round << ',' << hwy << ',' << ns
                                  << ',' << expected << ",0,0,0\n";
                    }
                }
            }
        }
        for (const std::string_view operation : {"position", "refresh", "fill"})
        {
            const bool refresh = operation == "refresh";
            const bool fill = operation == "fill";
            if (fill && length > 32)
            {
                continue;
            }
            const int count = refresh ? 32 : 1024;
            for (int round = 0; round < 11; ++round)
            {
                for (int order = 0; order < 2; ++order)
                {
                    const bool hwy = (round + order) % 2;
                    probe = {!hwy && operation == "position", !hwy && refresh, !hwy && fill, length};
                    const auto start = Clock::now();
                    LRESULT sum = 0;
                    for (int iteration = 0; iteration < count; ++iteration)
                    {
                        if (refresh)
                        {
                            send(SCI_STYLECLEARALL);
                        }
                        sum += send(SCI_POINTXFROMPOSITION, 0, iteration % 2 ? length + 1 : text.size());
                    }
                    const auto ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / count;
                    if (sum != expected * count || probe.runs < static_cast<size_t>(count) ||
                        (fill && probe.fills < static_cast<size_t>(count)) || (refresh && !probe.fonts))
                    {
                        std::cerr << "Invalid layout " << length << ' ' << sum << ' ' << expected << ' ' << probe.runs
                                  << ' ' << probe.fonts << '\n';
                        return 1;
                    }
                    std::cout << operation << ',' << length << ',' << round << ',' << hwy << ',' << ns << ','
                              << expected << ',' << probe.runs << ',' << probe.fonts << ',' << probe.fills << '\n';
                }
            }
        }
    }
}
