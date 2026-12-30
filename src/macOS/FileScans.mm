#import "Bridge.h"
#include "hwy/highway.h"
#include "SimdText.h"

namespace hn = hwy::HWY_NAMESPACE;

// Match EditorDocument::Load for mixed input. Keep the native LF default
// for a new document or a file without any line terminators.
int MPAnalyzeEOL(const uint8_t* bytes, size_t length, size_t* lines)
{
    const auto text = length ? std::string_view(reinterpret_cast<const char*>(bytes), length) : std::string_view{};
    const auto result = simd::AnalyzeLineEndings(text);
    *lines = result.totalLineCount;
    int mode = SC_EOL_CRLF;
    for (int i : {SC_EOL_CR, SC_EOL_LF})
    {
        if (result.linesCount[i] > result.linesCount[mode])
        {
            mode = i;
        }
    }
    return *lines > 1 ? mode : SC_EOL_LF;
}

// Preserve FileText's BOM-less heuristic. Positive means more zero bytes
// at odd offsets (little endian), negative means more at even offsets.
int MPZeroByteBalance(const void* data, size_t length)
{
    const auto* p = static_cast<const uint8_t*>(data);
    const hn::ScalableTag<uint8_t> d;
    const size_t lanes = hn::Lanes(d);
    int balance = 0;
    while (length >= 2 * lanes)
    {
        hn::Vec<decltype(d)> even, odd;
        hn::LoadInterleaved2(d, p, even, odd);
        balance += static_cast<int>(hn::CountTrue(d, hn::Eq(odd, hn::Zero(d))));
        balance -= static_cast<int>(hn::CountTrue(d, hn::Eq(even, hn::Zero(d))));
        p += 2 * lanes;
        length -= 2 * lanes;
    }
    for (size_t i = 1; i < length; i += 2)
    {
        balance += (p[i] == 0) - (p[i - 1] == 0);
    }
    return balance;
}
