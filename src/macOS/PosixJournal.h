#pragma once
#include <cerrno>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>

namespace large
{
namespace
{
// pread has no shared seek position, so independent sessions can borrow the
// same descriptor for the lifetime of the piece tree snapshot.
using JournalHandle = int;
constexpr JournalHandle NoReader = -1;
struct JournalSession
{
    JournalHandle file = NoReader;
};

inline void ReadAt(int fd, Position offset, size_t count, char* out)
{
    while (count)
    {
        const auto n = pread(fd, out, count, offset);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            throw std::runtime_error("pread");
        }
        count -= n;
        offset += n;
        out += n;
    }
}

class Journal
{
    std::mutex mutex;
    FILE* file = std::tmpfile();
    Position size = 0;

  public:
    Journal()
    {
        if (!file)
        {
            throw std::runtime_error("tmpfile");
        }
    }
    ~Journal()
    {
        std::fclose(file);
    }
    int ReadHandle() const
    {
        return fileno(file);
    }
    Position Append(std::string_view bytes)
    {
        std::lock_guard lock(mutex);
        Position cursor = size;
        while (!bytes.empty())
        {
            const auto n = pwrite(ReadHandle(), bytes.data(), bytes.size(), cursor);
            if (n < 0 && errno == EINTR)
            {
                continue;
            }
            if (n <= 0)
            {
                throw std::runtime_error("pwrite");
            }
            bytes.remove_prefix(n);
            cursor += n;
        }
        const auto start = size;
        size = cursor;
        return start;
    }
    void ReadInto(Position offset, size_t count, char* out, int = NoReader) const
    {
        ReadAt(ReadHandle(), offset, count, out);
    }
    std::string Read(Position offset, size_t count, int = NoReader) const
    {
        std::string result(count, '\0');
        ReadInto(offset, count, result.data());
        return result;
    }
};
} // namespace
} // namespace large
