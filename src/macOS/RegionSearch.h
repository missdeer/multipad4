#pragma once
#include "LazyDocument.h"
#include <string>
#include <vector>

namespace large
{
struct Span
{
    Position start, size;
};
struct Matches
{
    size_t count = 0;
    std::vector<Span> hits;
};
// Start is a native byte offset. Directions -1 and 1 select the last
// preceding or first following match, 0 scans the complete snapshot.
Matches ScanRegions(Document& doc, unsigned unit, bool little, const std::wstring& expression,
                    const std::wstring* replacement, bool sensitive, int direction, Position start, size_t limit,
                    const std::atomic<bool>& cancel, const std::function<void(Span)>& consume);
} // namespace large
