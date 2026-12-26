#include "SimdText.h"
#include "highway/Storage.h"
#include "highway/Ascii.h"
#include "SimdGraphics.h"
#include "../Corpus.h"
#include "hwy/per_target.h"
#include "hwy/targets.h"
#include <chrono>
#include <cstring>
#include <memory>
#include <span>
#include <iostream>
#include <stdexcept>
#include <algorithm>
#define simd before
#include "before/SimdText.h"
#include "before/SimdGraphics.h"
#include "before/SimdUtf8.h"
#undef simd
#include "Original.inc"

template <typename F> HWY_NOINLINE auto Call(const F& operation)
{
    return operation();
}

int main()
{
    using Clock = std::chrono::steady_clock;
    using Latency = std::chrono::duration<double, std::nano>;
    for (uint32_t i = 0; i < 256; ++i)
    {
        const auto colour = 0x01010101u * i;
        if (before::ColorFromColourAlpha(Scintilla::Internal::ColourRGBA(colour)) != simd::fixed::Normalized(colour))
        {
            throw std::runtime_error("D2D normalization changed");
        }
    }
    std::cout << "name,size,round,hwy,ns\n";
    auto probe = Corpus(128, 1);
    const auto start = Clock::now();
    if (!simd::IsValidUtf8(probe))
    {
        return 1;
    }
    const auto elapsed = Latency(Clock::now() - start);
    std::cerr << hwy::TargetName(hwy::DispatchedTarget()) << '\n';
    std::cout << "dispatch,128,0,1," << elapsed.count() << '\n';
    for (size_t n : {7, 16, 31, 64, 127, 128, 129, 143, 255, 256, 257, 4096, 1048576, 16777216})
    {
        const auto ascii = Corpus(n, 0);
        auto mixed = Corpus(n, 1);
        if (simd::IsAscii(mixed))
        {
            mixed.replace(0, 2, "\xc2\xa2");
        }
        if (simd::IsAscii(mixed) || !simd::IsValidUtf8(mixed))
        {
            throw std::runtime_error("Expected mixed UTF-8");
        }
        std::string utf16(n, 'a');
        for (size_t i = 1; i < n; i += 2)
        {
            utf16[i] = 0;
        }
        const auto measure = [&](const char* name, auto a, auto b, size_t count = 0, std::span<std::byte> buffer = {})
        {
            const size_t repeat = count ? count : std::clamp<size_t>(4194304 / n, 2, 32768);
            const std::vector<std::byte> initial(buffer.begin(), buffer.end());
            const auto reset = [&]
            {
                std::copy(initial.begin(), initial.end(), buffer.begin());
            };
            const size_t want = a();
            const std::vector<std::byte> reference(buffer.begin(), buffer.end());
            reset();
            if (want != static_cast<size_t>(b()) || !std::ranges::equal(reference, buffer))
            {
                throw std::runtime_error(name);
            }
            for (int sample = 0; sample < 11; ++sample)
            {
                for (int order = 0; order < 2; ++order)
                {
                    const bool candidate = (sample + order) % 2;
                    size_t sum = 0;
                    reset();
                    const auto begin = Clock::now();
                    if (candidate)
                    {
                        for (size_t i = 0; i < repeat; ++i)
                        {
                            sum += b();
                        }
                    }
                    else
                    {
                        for (size_t i = 0; i < repeat; ++i)
                        {
                            sum += a();
                        }
                    }
                    const auto time = Latency(Clock::now() - begin);
                    if (sum != want * repeat)
                    {
                        throw std::runtime_error(name);
                    }
                    std::cout << name << ',' << n << ',' << sample << ',' << candidate << ',' << time.count() / repeat
                              << '\n';
                }
            }
            reset();
        };
        if (n <= 1048576)
        {
            const char* volatile source = ascii.data();
            auto input = [&]
            {
                return std::string_view(source, n);
            };
            measure("position_ascii",
                    [&]
                    {
                        return before::AllGraphicASCII(input());
                    },
                    [&]
                    {
                        return simd::LayoutAscii(input());
                    });
            auto rejected = ascii;
            rejected[0] = '\x80';
            source = rejected.data();
            measure("position_reject",
                    [&]
                    {
                        return before::AllGraphicASCII(input());
                    },
                    [&]
                    {
                        return simd::LayoutAscii(input());
                    },
                    32768);
        }
        if (n == 143 || n == 255 || n == 256 || n == 257)
        {
            continue;
        }
#define MEASURE(name, op, ...)                                                                                         \
    measure(name,                                                                                                      \
            [&]                                                                                                        \
            {                                                                                                          \
                return before::op;                                                                                     \
            },                                                                                                         \
            [&]                                                                                                        \
            {                                                                                                          \
                return simd::op;                                                                                       \
            } __VA_OPT__(, )                                                                                           \
            __VA_ARGS__)
        MEASURE("ascii", IsAscii(ascii));
        MEASURE("reject", IsAscii(mixed), 32768);
        MEASURE("eol", AnalyzeLineEndings(ascii, 0).totalLineCount);
        MEASURE("utf8", IsValidUtf8(mixed));
        MEASURE("plain", IsValidUtf8(ascii));
        measure("baseline_to_dispatch",
                [&]
                {
                    return before::IsValidUtf8BaselineForTest(mixed);
                },
                [&]
                {
                    return simd::IsValidUtf8(mixed);
                });
        MEASURE("metrics", MeasureUtf8(mixed, 3, 5).column);
        MEASURE("chars", MeasureUtf8(mixed, 0, 0).characters);
        if (n <= 1048576)
        {
            MEASURE("indent", DetectIndentation(ascii));
        }
        if (n <= 4096 && n % 2 == 0)
        {
            MEASURE("utf16", DetectUtf16(utf16));
        }
        if (n <= 4096)
        {
            std::wstring tag(n, L'x');
            MEASURE("narrow", NarrowAsciiTag(tag).back() == 'x');
        }
        if (n == 7)
        {
            MEASURE("contrast", VerifyContrast(RGB(35, 65, 84), RGB(61, 89, 15)));
        }
        if (n <= 1048576)
        {
            const char* volatile source = ascii.data();
            auto input = [&]
            {
                return std::string_view(source, n);
            };
            measure("units",
                    [&]
                    {
                        return before::CountUtf16CodeUnits(input());
                    },
                    [&]
                    {
                        return simd::CountUtf16CodeUnits(input());
                    });
            // Repeat short scans across the same independent call boundary on both sides.
            const auto shortScan = [&](const char* name, auto oldScan, auto newScan, std::span<std::byte> buffer = {})
            {
                measure(name, oldScan, newScan, 0, buffer);
                if (n <= 31)
                {
                    measure((std::string(name) + "_call").c_str(),
                            [&]
                            {
                                return Call(oldScan);
                            },
                            [&]
                            {
                                return Call(newScan);
                            },
                            0, buffer);
                }
            };
            shortScan("words",
                      [&]
                      {
                          return before::Words(source, n);
                      },
                      [&]
                      {
                          return simd::WordCount(source, n);
                      });
            measure("candidate",
                    [&]
                    {
                        return before::Candidate(input());
                    },
                    [&]
                    {
                        return simd::GetScanners().replacement(input(), 'z', false);
                    });
            const auto link = simd::GetScanners().link;
            const auto skip = [&](bool original)
            {
                const auto* text = source;
                if (!original)
                {
                    return link(text, n);
                }
                size_t i = before::Link(text, n);
                while (i + 1 < n && !(text[i] == ':' && text[i + 1] == '/') && !(text[i] == 'w' && text[i + 1] == 'w'))
                {
                    ++i;
                }
                return i;
            };
            shortScan("link",
                      [&]
                      {
                          return skip(true);
                      },
                      [&]
                      {
                          return skip(false);
                      });
            std::vector<double> positions(n);
            volatile double width = 3.125;
            shortScan("position_fill",
                      [&]
                      {
                          before::Positions(positions.data(), n, width);
                          return positions.back() == 3.125 * n;
                      },
                      [&]
                      {
                          simd::MeasurePositions(positions.data(), n, width);
                          return positions.back() == 3.125 * n;
                      },
                      std::as_writable_bytes(std::span(positions)));
            std::string mutableText(ascii);
            measure("fold",
                    [&]
                    {
                        before::FoldAscii(mutableText);
                        return mutableText.back() == '2';
                    },
                    [&]
                    {
                        simd::FoldAscii(mutableText.data(), n);
                        return mutableText.back() == '2';
                    },
                    0, std::as_writable_bytes(std::span(mutableText)));
            std::wstring wide(ascii.begin(), ascii.end());
            measure("swap",
                    [&]
                    {
                        before::Swap(wide.data(), static_cast<int>(n));
                        return wide.front() != 0;
                    },
                    [&]
                    {
                        simd::SwapUtf16(wide.data(), n);
                        return wide.front() != 0;
                    },
                    0, std::as_writable_bytes(std::span(wide)));
            std::vector<uint32_t> ends;
            for (unsigned unit : {1u, 2u})
            {
                const auto bytes =
                    unit == 1 ? input() : std::string_view(reinterpret_cast<const char*>(wide.data()), 2 * n);
                measure(unit == 1 ? "index" : "index_wide",
                        [&]
                        {
                            ends.clear();
                            before::Index(bytes, unit, true, ends);
                            return ends.size();
                        },
                        [&]
                        {
                            ends.clear();
                            simd::IndexLines(bytes, unit, true, ends);
                            return ends.size();
                        });
            }
            const std::string spaces(n, ' ');
            const char* volatile indent = spaces.data();
            measure("indent_prefix",
                    [&]
                    {
                        return before::Indent(std::string_view(indent, n));
                    },
                    [&]
                    {
                        return simd::IndentationBytes(std::string_view(indent, n));
                    });
            std::vector<uint32_t> rgba(n, 0x937bafc0), bgra(n);
            auto* out = reinterpret_cast<uint8_t*>(bgra.data());
            const auto* in = reinterpret_cast<const uint8_t*>(rgba.data());
            measure("xpm",
                    [&]
                    {
                        before::Xpm(out, in, n);
                        return bgra.back();
                    },
                    [&]
                    {
                        simd::Premultiply(out, in, n);
                        return bgra.back();
                    },
                    0, std::as_writable_bytes(std::span(bgra)));
        }
        if (n == 16)
        {
            using namespace Scintilla::Internal;
            namespace fixed = simd::fixed;
            volatile uint32_t colour = 0x833298af;
            const ColourRGBA back(0x93571214u);
            measure("mix",
                    [&]
                    {
                        return before::MixAlpha(back, ColourRGBA(colour)).AsInteger();
                    },
                    [&]
                    {
                        return fixed::Mix(colour, back.AsInteger(), 0x83);
                    });
            measure("gradient",
                    [&]
                    {
                        return before::Proportional(ColourRGBA(colour), back, 0.375);
                    },
                    [&]
                    {
                        return fixed::Gradient(colour, back.AsInteger(), 0.375f);
                    });
            measure("normalize",
                    [&]
                    {
                        return std::bit_cast<uint32_t>(before::ColorFromColourAlpha(ColourRGBA(colour))[0]);
                    },
                    [&]
                    {
                        return std::bit_cast<uint32_t>(fixed::Normalized(colour)[0]);
                    });
            volatile double x = 43.875;
            const auto point = [&]
            {
                const double value = x;
                return Point(value, value * 2);
            };
            const auto rectangle = [&]
            {
                const double value = x;
                return PRectangle(value, value * 2, value * 3, value * 4);
            };
            const auto pointBits = [](POINT value)
            {
                return std::bit_cast<uint64_t>(value);
            };
            const auto rectangleSum = [](RECT value)
            {
                return value.left + value.top + value.right + value.bottom;
            };
            const auto bounds = [&]
            {
                const auto v = static_cast<LONG>(x);
                return RECT{v, v + 1, v + 2, v + 3};
            };
            const auto width = [](PRectangle value)
            {
                return value.left + value.top + value.right + value.bottom;
            };
            measure("point",
                    [&]
                    {
                        return pointBits(before::POINTFromPointEx(point()));
                    },
                    [&]
                    {
                        return pointBits(fixed::Coordinates<POINT, int32_t, double>(point()));
                    });
            measure("rect",
                    [&]
                    {
                        return rectangleSum(before::RectFromPRectangleEx(rectangle()));
                    },
                    [&]
                    {
                        return rectangleSum(fixed::Coordinates<RECT, int32_t, double>(rectangle()));
                    });
            measure("expand_rect",
                    [&]
                    {
                        return static_cast<size_t>(width(before::PRectangleFromRectEx(bounds())));
                    },
                    [&]
                    {
                        return static_cast<size_t>(width(fixed::Coordinates<PRectangle, double, int32_t>(bounds())));
                    });
            const std::array<uint8_t, 16> classes{3, 1, 2, 0, 3, 0, 2, 1, 2, 1, 3, 0, 3, 2, 0, 3};
            const uint8_t* volatile source = classes.data();
            measure("dbcs_mask",
                    [&]
                    {
                        const auto input = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source));
                        return _mm_movemask_epi8(_mm_cmpeq_epi8(input, _mm_set1_epi8(3)));
                    },
                    [&]
                    {
                        return fixed::WordMask(source, 3);
                    });
            // Mirror ViewStyle's variance test on the 99 printable ASCII and kerning positions.
            std::array<double, 99> values{};
            for (size_t i = 0; i < values.size(); ++i)
            {
                values[i] = (i + 1) * 3.125;
            }
            volatile double firstWidth = values[0];
            const auto monospace = [](std::pair<double, double> range)
            {
                return range.second - range.first < 0.000001 * range.first;
            };
            measure("widths",
                    [&]
                    {
                        values[0] = firstWidth;
                        return monospace(before::Widths(values));
                    },
                    [&]
                    {
                        values[0] = firstWidth;
                        return monospace(fixed::Widths(values));
                    });
            uint16_t mapping[32768]{};
            measure("dbcs_map",
                    [&]
                    {
                        before::FoldingMap(mapping);
                        return mapping[colour % 32768];
                    },
                    [&]
                    {
                        simd::InitFoldingMap(mapping, std::size(mapping));
                        return mapping[colour % 32768];
                    },
                    512, std::as_writable_bytes(std::span(mapping)));
        }
        if (n == 31 || n == 4096 || n == 1048576)
        {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = static_cast<LONG>(n);
            info.bmiHeader.biHeight = 1;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* pixels = nullptr;
            const auto bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            if (!bitmap)
            {
                throw std::runtime_error("CreateDIBSection");
            }
            const std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> owner(bitmap, DeleteObject);
            std::memset(pixels, 120, n * 4);
            const std::span bitmapBytes(static_cast<std::byte*>(pixels), n * 4);
            MEASURE("blend", BitmapAlphaBlend(bitmap, RGB(13, 64, 91), 153), 0, bitmapBytes);
            MEASURE("merge", BitmapMergeAlpha(bitmap, RGB(13, 64, 91)), 0, bitmapBytes);
        }
    }
}
