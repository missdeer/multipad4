#pragma once
#include <windows.h>
#include <array>
#include <string>
#include <string_view>

enum class Operation {
    Ascii,
    Eol,
    Characters,
    Columns,
    Utf16,
    Indent,
    Utf8Baseline,
    Utf8Dispatch,
    Find,
    ReverseFind,
    FoldFind,
    Base64,
    Base64Url,
    Decode,
    Hex,
    Html,
    Wide,
    Swap,
    Interleave,
    Blend
};
struct Result {
    std::array<size_t, 5> values{};
    std::string bytes;
    bool operator==(const Result&) const = default;
};
using Run = Result (*)(Operation, std::string_view, bool, HBITMAP);
Result RunSse(Operation operation, std::string_view text, bool verify, HBITMAP bitmap);
Result RunAvx(Operation operation, std::string_view text, bool verify, HBITMAP bitmap);
