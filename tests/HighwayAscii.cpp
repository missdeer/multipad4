#include "HighwayAscii.h"

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "HighwayAscii.cpp"
#include "hwy/foreach_target.h"
#include "hwy/highway.h"

HWY_BEFORE_NAMESPACE();
namespace simd::HWY_NAMESPACE
{
namespace hn = hwy::HWY_NAMESPACE;

static bool ScanAsciiPrototype(const uint8_t* bytes, size_t size)
{
    const hn::ScalableTag<uint8_t> d;
    const size_t lanes = hn::Lanes(d);
    const auto limit = hn::Set(d, 127);
    while (size >= lanes)
    {
        if (!hn::AllFalse(d, hn::Gt(hn::LoadU(d, bytes), limit)))
        {
            return false;
        }
        bytes += lanes;
        size -= lanes;
    }
    for (size_t i = 0; i < size; ++i)
    {
        if (bytes[i] > 127)
        {
            return false;
        }
    }
    return true;
}
} // namespace simd::HWY_NAMESPACE
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
#include "SimdText.h"
#include "Corpus.h"
#include "hwy/per_target.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace simd
{
namespace
{
HWY_EXPORT(ScanAsciiPrototype);
bool IsAsciiHighway(std::string_view text)
{
    return HWY_DYNAMIC_DISPATCH(ScanAsciiPrototype)(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

using Clock = std::chrono::steady_clock;
using Nanoseconds = std::chrono::duration<double, std::nano>;

void LogTargets(const char* label, int64_t mask)
{
    std::cerr << label;
    for (; mask; mask &= mask - 1)
    {
        std::cerr << ' ' << hwy::TargetName(mask & -mask);
    }
    std::cerr << '\n';
}

auto ProbeTargets()
{
    const auto start = Clock::now();
    const bool empty = IsAsciiHighway({});
    const auto elapsed = Nanoseconds(Clock::now() - start);
    const auto chosen = hwy::DispatchedTarget();
    const auto supported = hwy::SupportedTargets();
    LogTargets("Generated", HWY_TARGETS);
    LogTargets("CPU/OS", supported);
    LogTargets("Skipped (unsupported CPU/OS)", HWY_TARGETS & ~supported);
    std::cerr << "Selected " << hwy::TargetName(chosen) << ", first empty scan (ns) " << elapsed.count() << '\n';
    const auto targets = hwy::SupportedAndGeneratedTargets();
    if (!empty || targets.empty() || chosen != targets.front())
    {
        throw std::runtime_error("Unexpected Highway ASCII dispatch");
    }
    return targets;
}
} // namespace

void CheckHighwayAscii(std::string_view text, bool expected)
{
    static const auto targets = ProbeTargets();
    for (const auto target : targets)
    {
        hwy::SetSupportedTargetsForTest(target);
        if (IsAsciiHighway(text) != expected || hwy::DispatchedTarget() != target)
        {
            throw std::runtime_error(std::string("Highway ASCII mismatch on ") + hwy::TargetName(target));
        }
    }
    hwy::SetSupportedTargetsForTest(0);
}

void BenchmarkHighwayAscii()
{
    ProbeTargets();
    std::cout << "bytes,corpus,sample,highway,ns\n";
    for (size_t size : {0, 7, 15, 16, 17, 31, 32, 33, 63, 64, 65, 128, 4096, 1048576, 16777216})
    {
        for (int kind = 0; kind < 3; ++kind)
        {
            const auto text = Corpus(size, kind);
            const bool expected = std::all_of(text.begin(), text.end(),
                                              [](unsigned char c)
                                              {
                                                  return c < 128;
                                              });
            // Mixed and random corpora reject in the first few bytes even at 16 MiB.
            const size_t repeats = expected && size >= 1048576 ? 8 : 8192;
            for (int sample = 0; sample < 9; ++sample)
            {
                for (int order = 0; order < 2; ++order)
                {
                    const bool candidate = (sample + order) % 2 != 0;
                    const auto scan = candidate ? IsAsciiHighway : IsAscii;
                    size_t matches = 0;
                    const auto start = Clock::now();
                    for (size_t repeat = 0; repeat < repeats; ++repeat)
                    {
                        matches += scan(text);
                    }
                    const auto elapsed = Nanoseconds(Clock::now() - start);
                    if (matches != (expected ? repeats : 0))
                    {
                        throw std::runtime_error("ASCII benchmark result differs from scalar reference");
                    }
                    std::cout << size << ',' << kind << ',' << sample << ',' << candidate << ','
                              << elapsed.count() / repeats << '\n';
                }
            }
        }
    }
}
} // namespace simd
#endif
