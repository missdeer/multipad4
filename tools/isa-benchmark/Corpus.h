#pragma once
#include <string>
#include <string_view>

inline std::string Corpus(size_t size, int kind)
{
    const std::string_view pattern =
        kind == 0 ? "    Mixed ASCII\t<tags>&\"'\r\nnext\rline\n" : "\t中文😀 <tags>&\"'\r\n    next\n";
    std::string text;
    text.reserve(size);
    if (kind == 2)
    {
        unsigned value = 0x12345678;
        while (text.size() < size)
        {
            value = value * 1664525u + 1013904223u;
            text += static_cast<char>(value >> 24);
        }
    }
    else
    {
        const bool hasTarget = size >= 16;
        if (kind == 1 && hasTarget)
        {
            text = "Target42";
        }
        const size_t bodySize = kind == 0 && hasTarget ? size - 8 : size;
        while (text.size() + pattern.size() <= bodySize)
        {
            text += pattern;
        }
        text.append(bodySize - text.size(), 'x');
        if (kind == 0 && hasTarget)
        {
            text += "Target42";
        }
    }
    return text;
}
