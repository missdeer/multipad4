// Adapted from notepad4 Edit.cpp / EditEncoding.cpp (see THIRD_PARTY.md).
// This file contains code from Notepad4; see 3rdparty/notepad4/License.txt.
#include "SimdText.h"
#include <windows.h>

namespace simd
{
const std::array<bool, 128>& AsciiWordTable() noexcept
{
    static const std::array<bool, 128> table = []
    {
        std::array<bool, 128> result{};
        for (wchar_t c = 0; c < 128; ++c)
        {
            WORD type = 0;
            result[static_cast<size_t>(c)] =
                c == L'_' || (GetStringTypeW(CT_CTYPE1, &c, 1, &type) != FALSE && (type & (C1_ALPHA | C1_DIGIT)) != 0);
        }
        return result;
    }();
    return table;
}
bool IsWordCodeUnit(wchar_t c) noexcept
{
    if (c < 128)
    {
        return AsciiWordTable()[static_cast<size_t>(c)];
    }
    WORD type = 0;
    return GetStringTypeW(CT_CTYPE1, &c, 1, &type) != FALSE && (type & (C1_ALPHA | C1_DIGIT)) != 0;
}
} // namespace simd
