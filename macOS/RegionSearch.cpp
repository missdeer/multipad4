#include "RegionSearch.h"
#include <array>
#include <regex>
#include <iterator>
#define BOOST_REGEX_STANDALONE
#include <boost/regex.hpp>

namespace large
{
namespace
{
// Regex iterators walk Unicode scalars. Positions, captures, and edits use
// native byte offsets into the same immutable piece-tree snapshot.
class Reader
{
    static constexpr Position block = 64 * 1024;
    Document::ReadSession session;
    struct Page
    {
        Position number = UINT64_MAX;
        std::string bytes;
    };
    std::array<Page, 4> pages;
    const std::atomic<bool>& cancelled;
    const bool little;
    uint8_t byte(Position p)
    {
        if (p >= length)
        {
            throw std::runtime_error("invalid character offset");
        }
        const auto number = p / block;
        auto& page = pages[number % pages.size()];
        if (page.number != number)
        {
            page.bytes = session.Read(number * block, block);
            page.number = number;
        }
        return page.bytes.at(p % block);
    }
    unsigned code(Position p)
    {
        return width == 1 ? byte(p) : little ? byte(p) | byte(p + 1) << 8 : byte(p) << 8 | byte(p + 1);
    }

  public:
    const unsigned width;
    const Position length;
    Reader(Document::Snapshot snapshot, unsigned unit, bool little, const std::atomic<bool>& stop)
        : session(snapshot), cancelled(stop), little(little), width(unit), length(Document::Size(snapshot))
    {
    }
    void check() const
    {
        if (cancelled.load(std::memory_order_relaxed))
        {
            throw std::runtime_error("cancelled");
        }
    }
    std::pair<wchar_t, unsigned> next(Position p)
    {
        check();
        unsigned value = code(p);
        if (width == 2)
        {
            if (value < 0xd800 || value > 0xdfff)
            {
                return {value, 2};
            }
            const auto low = code(p + 2);
            if (value > 0xdbff || low < 0xdc00 || low > 0xdfff)
            {
                throw std::runtime_error("UTF-16");
            }
            return {0x10000 + ((value - 0xd800) << 10) + low - 0xdc00, 4};
        }
        if (value < 128)
        {
            return {value, 1};
        }
        if (value < 0xc2 || value > 0xf4)
        {
            throw std::runtime_error("UTF-8");
        }
        const unsigned size = value < 0xe0 ? 2 : value < 0xf0 ? 3 : 4;
        value &= 0x7f >> size;
        for (unsigned i = 1; i < size; ++i)
        {
            const auto tail = byte(p + i);
            if ((tail & 0xc0) != 0x80)
            {
                throw std::runtime_error("UTF-8");
            }
            value = (value << 6) | (tail & 63);
        }
        if ((size == 3 && value < 0x800) || (size == 4 && value < 0x10000) || (value >= 0xd800 && value <= 0xdfff) ||
            value > 0x10ffff)
        {
            throw std::runtime_error("UTF-8");
        }
        return {value, size};
    }
    Position previous(Position p)
    {
        check();
        auto i = p - width;
        if (width == 2)
        {
            if (code(i) >= 0xdc00 && code(i) <= 0xdfff)
            {
                i -= 2;
            }
        }
        else
        {
            while (i && (byte(i) & 0xc0) == 0x80)
            {
                --i;
            }
        }
        return i;
    }
    std::string encode(std::wstring_view text) const
    {
        std::string out;
        auto word = [&](unsigned value)
        {
            out.push_back(static_cast<char>(little ? value : value >> 8));
            out.push_back(static_cast<char>(little ? value >> 8 : value));
        };
        for (unsigned ch : text)
        {
            if (width == 2)
            {
                if (ch < 65536)
                {
                    word(ch);
                }
                else
                {
                    word(0xd800 + ((ch - 65536) >> 10));
                    word(0xdc00 + (ch & 1023));
                }
            }
            else if (ch < 128)
            {
                out.push_back(ch);
            }
            else
            {
                if (ch < 2048)
                {
                    out.push_back(0xc0 | (ch >> 6));
                }
                else
                {
                    if (ch < 65536)
                    {
                        out.push_back(0xe0 | (ch >> 12));
                    }
                    else
                    {
                        out.push_back(0xf0 | (ch >> 18));
                        out.push_back(0x80 | ((ch >> 12) & 63));
                    }
                    out.push_back(0x80 | ((ch >> 6) & 63));
                }
                out.push_back(0x80 | (ch & 63));
            }
        }
        return out;
    }
};
struct Cursor
{
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = wchar_t;
    using reference = wchar_t;
    using pointer = const wchar_t*;
    using difference_type = ptrdiff_t;
    Reader* source = nullptr;
    Position position = 0;
    bool operator==(const Cursor&) const = default;
    wchar_t operator*() const
    {
        return source->next(position).first;
    }
    Cursor& operator++()
    {
        position += source->next(position).second;
        return *this;
    }
    Cursor& operator--()
    {
        position = source->previous(position);
        return *this;
    }
    Cursor operator++(int)
    {
        const auto old = *this;
        ++*this;
        return old;
    }
    Cursor operator--(int)
    {
        const auto old = *this;
        --*this;
        return old;
    }
};
} // namespace

Matches ScanRegions(Document& doc, unsigned unit, bool little, const std::wstring& expression,
                    const std::wstring* replacement, bool sensitive, int direction, Position start, size_t limit,
                    const std::atomic<bool>& cancel, const std::function<void(Span)>& consume)
{
    Reader reader(doc.Capture(), unit, little, cancel);
    using Regex = boost::basic_regex<wchar_t, std::regex_traits<wchar_t>>;
    auto flags = Regex::ECMAScript;
    Regex re;
    re.imbue(std::locale("en_US.UTF-8"));
    re.assign(expression, sensitive ? flags : flags | Regex::icase);
    const Cursor first{&reader, 0}, end{&reader, reader.length};
    Cursor current = first;
    if (direction > 0)
    {
        current.position = std::min(start, reader.length);
    }
    int64_t shift = 0;
    Matches result;
    bool editing = false;
    try
    {
        while (current.position <= reader.length)
        {
            reader.check();
            auto options = boost::regex_constants::match_not_dot_newline;
            if (current.position)
            {
                options |= boost::regex_constants::match_prev_avail | boost::regex_constants::match_not_bob;
            }
            boost::match_results<Cursor> match;
            if (!boost::regex_search(current, end, match, re, options, first))
            {
                break;
            }
            const auto pos = match[0].first.position;
            const auto stop = match[0].second.position;
            if (direction < 0 && (stop > start || pos >= start))
            {
                break;
            }
            ++result.count;
            if (direction == 0 && consume)
            {
                consume({pos, stop - pos});
            }
            if (direction < 0)
            {
                result.hits.clear();
            }
            if (result.hits.size() < limit)
            {
                result.hits.push_back({pos, stop - pos});
            }
            if (direction > 0)
            {
                break;
            }
            if (replacement)
            {
                if (!editing)
                {
                    doc.Begin({pos, pos});
                    editing = true;
                }
                std::wstring expanded;
                for (size_t i = 0; i < replacement->size(); ++i)
                {
                    const auto ch = (*replacement)[i];
                    if ((ch == L'$' || ch == L'\\') && i + 1 < replacement->size())
                    {
                        const auto next = (*replacement)[++i];
                        if (next >= L'0' && next <= L'9')
                        {
                            const auto& group = match[next - L'0'];
                            if (group.matched)
                            {
                                expanded.append(group.first, group.second);
                            }
                        }
                        else
                        {
                            expanded.push_back(next);
                        }
                    }
                    else
                    {
                        expanded.push_back(ch);
                    }
                }
                const auto native = reader.encode(expanded);
                doc.Replace(pos + shift, stop - pos, native);
                shift += int64_t(native.size()) - int64_t(stop - pos);
            }
            current = match[0].second;
            if (pos == stop)
            {
                if (current == end)
                {
                    break;
                }
                ++current;
            }
        }
        if (editing)
        {
            doc.End({0, 0});
        }
    }
    catch (...)
    {
        if (editing)
        {
            doc.Abort();
        }
        throw;
    }
    return result;
}
} // namespace large
