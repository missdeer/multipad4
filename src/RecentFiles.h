#pragma once

#include <cstddef>
#include <vector>

namespace recent
{
enum class Change
{
    Keep,
    Record,
    Remove
};

enum class OpenResult
{
    Opened,
    Missing,
    Failed
};

constexpr Change AfterOpen(bool fromRecent, OpenResult result)
{
    if (result == OpenResult::Opened)
    {
        return Change::Record;
    }
    return fromRecent && result == OpenResult::Missing ? Change::Remove : Change::Keep;
}

// Match the selected path, not a menu index that may have changed while opening.
template <class Path, class Equal>
std::vector<Path> Updated(const std::vector<Path>& paths, const Path& path, Change change, std::size_t limit,
                          Equal equal)
{
    if (change == Change::Keep)
    {
        return paths;
    }
    std::vector<Path> next;
    next.reserve(limit);
    if (change == Change::Record && limit)
    {
        next.push_back(path);
    }
    for (const auto& old : paths)
    {
        if (next.size() == limit)
        {
            break;
        }
        if (old != Path{} && !equal(old, path))
        {
            next.push_back(old);
        }
    }
    return next;
}
} // namespace recent
