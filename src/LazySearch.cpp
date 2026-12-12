#include "LazySearch.h"
#include "SimdText.h"
#include <emmintrin.h>
#include <windows.h>
#include <locale>
#define BOOST_REGEX_STANDALONE
#include <boost/regex.hpp>
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include "ThreadPool.h"
#include "SearchWork.h"
#include <exception>
#include <iterator>
#include <stdexcept>
namespace large
{
namespace
{
constexpr Position CacheBytes = 64 * 1024;
#ifdef MULTIPAD4_REGEX_ITERATOR_TEST
#include "../tests/hooks/LazySearch.cpp.01.inc"
#endif
void FoldAscii(std::string& text)
{
    size_t at = 0;
    const auto lower = _mm_set1_epi8('A' - 1), upper = _mm_set1_epi8('Z' + 1), bit = _mm_set1_epi8(32);
    for (; at + 16 <= text.size(); at += 16)
    {
        const auto value = _mm_loadu_si128(reinterpret_cast<const __m128i*>(text.data() + at));
        const auto letters = _mm_and_si128(_mm_cmpgt_epi8(value, lower), _mm_cmpgt_epi8(upper, value));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(text.data() + at),
                         _mm_or_si128(value, _mm_and_si128(letters, bit)));
    }
    for (; at < text.size(); ++at)
    {
        auto& c = text[at];
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
}
files::Encoding Plain(files::Encoding value)
{
    if (value == files::Encoding::Utf8Bom)
    {
        return files::Encoding::Utf8;
    }
    if (value == files::Encoding::Utf16LE)
    {
        return files::Encoding::Utf16LEPlain;
    }
    if (value == files::Encoding::Utf16BE)
    {
        return files::Encoding::Utf16BEPlain;
    }
    return value;
}
struct Reader
{
    Document::Snapshot snapshot;
    files::Encoding encoding;
    const std::atomic<bool>* cancel;
    std::unique_ptr<work::ReadCancellation> readCancellation;
    mutable std::unique_ptr<Document::ReadSession> session;
    std::string Read(Position offset, size_t count) const
    {
        return session ? session->Read(offset, count) : Document::Read(snapshot, offset, count);
    }
    struct Cache
    {
        Position begin = 0;
        std::string bytes;
        unsigned long long stamp = 0;
    };
    mutable std::array<Cache, 4> cache;
    mutable unsigned long long clock = 0, visits = 0;
    mutable size_t hot = 0;
    mutable std::map<Position, Position> checkpoints{{0, 0}};
    mutable std::map<Position, std::vector<Position>> boundaries;
    unsigned width = 1, codePage = CP_UTF8;
    bool utf8 = true, little = true, dbcs = false;
    files::DbcsLeadTable leadTable;
    struct Character
    {
        wchar_t value[2]{};
        unsigned units = 1, bytes = 1;
    };
    void BindEncoding(files::Encoding codec)
    {
        encoding = Plain(codec);
        width = encoding == files::Encoding::Utf16LEPlain || encoding == files::Encoding::Utf16BEPlain ? 2 : 1;
        little = encoding != files::Encoding::Utf16BEPlain;
        codePage = files::CodePage(encoding);
        utf8 = width == 1 && codePage == CP_UTF8;
        if (width == 1 && !utf8)
        {
            leadTable.Bind(codePage);
            dbcs = leadTable.maxCharSize > 1;
        }
        else
        {
            leadTable.Invalidate();
            dbcs = false;
        }
        checkpoints = {{0, 0}};
        boundaries.clear();
    }
    Reader(Document::Snapshot value, files::Encoding codec, const std::atomic<bool>* stop, bool independent = false)
        : snapshot(std::move(value)), encoding(Plain(codec)), cancel(stop),
          readCancellation(std::make_unique<work::ReadCancellation>(stop))
    {
        if (independent)
        {
            session = std::make_unique<Document::ReadSession>(snapshot);
        }
        BindEncoding(codec);
    }
    bool SupportsMapping() const
    {
        // Lead-byte tables cannot describe stateful or other variable-width encodings (including ISCII).
        return !files::IsStatefulCodePage(codePage) && (leadTable.isGb18030 || leadTable.maxCharSize == 1 ||
                                                        (leadTable.maxCharSize == 2 && leadTable.hasLeadBytes));
    }
    void CheckMapping() const
    {
        if (!SupportsMapping())
        {
            throw std::runtime_error("Unsupported code-page mapping in search input.");
        }
    }
    void Check() const
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
        {
            throw std::runtime_error("Search cancelled.");
        }
    }
    Position Size() const
    {
        return Document::Size(snapshot);
    }
    Position Align(Position position) const
    {
        position = (std::min)(position, Size());
        if (width == 2)
        {
            position += position % 2;
            if (position < Size() && position && Unit(position) >= 0xDC00 && Unit(position) <= 0xDFFF &&
                Unit(position - 2) >= 0xD800 && Unit(position - 2) <= 0xDBFF)
            {
                position += 2;
            }
        }
        else if (utf8)
        {
            while (position < Size() && (Byte(position) & 0xC0) == 0x80)
            {
                ++position;
            }
        }
        return position;
    }
    unsigned char Byte(Position position) const
    {
        if (position >= Size())
        {
            throw std::runtime_error("Search iterator out of bounds.");
        }
#ifndef MULTIPAD4_REGEX_ITERATOR_BASELINE
        const auto& recent = cache[hot];
        if (!recent.bytes.empty() && position >= recent.begin && position - recent.begin < recent.bytes.size())
        {
            cache[hot].stamp = ++clock;
            return static_cast<unsigned char>(recent.bytes[static_cast<size_t>(position - recent.begin)]);
        }
#endif
        for (auto& block : cache)
        {
            if (!block.bytes.empty() && position >= block.begin && position - block.begin < block.bytes.size())
            {
                block.stamp = ++clock;
                hot = static_cast<size_t>(&block - cache.data());
                return static_cast<unsigned char>(block.bytes[static_cast<size_t>(position - block.begin)]);
            }
        }
        Check();
        auto* slot = &*std::min_element(cache.begin(), cache.end(),
                                        [](const auto& a, const auto& b)
                                        {
                                            return a.stamp < b.stamp;
                                        });
        hot = static_cast<size_t>(slot - cache.data());
        slot->begin = position / CacheBytes * CacheBytes;
        slot->bytes = Read(slot->begin, static_cast<size_t>((std::min)(CacheBytes + 8, Size() - slot->begin)));
        slot->stamp = ++clock;
        return static_cast<unsigned char>(slot->bytes[static_cast<size_t>(position - slot->begin)]);
    }
    unsigned Unit(Position position) const
    {
        auto a = Byte(position), b = Byte(position + 1);
        return little ? a | (b << 8) : (a << 8) | b;
    }
    Character At(Position position) const
    {
#ifdef MULTIPAD4_REGEX_ITERATOR_TEST
#include "../tests/hooks/LazySearch.cpp.02.inc"
#endif
        if ((++visits & 1023) == 0)
        {
            Check();
        }
        Character result;
        if (width == 2)
        {
            result.value[0] = static_cast<wchar_t>(Unit(position));
            result.bytes = 2;
            return result;
        }
        auto first = Byte(position);
        if (first < 0x80 && (utf8 || leadTable.isAsciiCompatible))
        {
            result.value[0] = first;
            return result;
        }
        unsigned count = 1;
        if (utf8)
        {
            count = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC2 ? 2 : 1;
        }
        else if (leadTable.isGb18030 && first >= 0x81 && first <= 0xFE && position + 1 < Size())
        {
            auto next = Byte(position + 1);
            count = next >= 0x30 && next <= 0x39 ? 4 : 2;
        }
        else if (leadTable.leadBytes[first])
        {
            count = 2;
        }
        if (count > Size() - position)
        {
            throw std::runtime_error("Truncated encoded search input.");
        }
        char bytes[4]{};
        for (unsigned i = 0; i < count; ++i)
        {
            bytes[i] = static_cast<char>(Byte(position + i));
        }
        if (utf8)
        {
            simd::DecodedUtf8Char decoded{};
            if (!simd::DecodeUtf8Char(std::string_view(bytes, count), decoded))
            {
                throw std::runtime_error("Invalid encoded search input.");
            }
            result.value[0] = decoded.units[0];
            result.value[1] = decoded.units[1];
            result.units = decoded.unitCount;
            result.bytes = decoded.byteCount;
            return result;
        }
        auto units = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, bytes, count, result.value, 2);
        if (!units && GetLastError() == ERROR_INVALID_FLAGS)
        {
            units = MultiByteToWideChar(codePage, 0, bytes, count, result.value, 2);
        }
        if (!units)
        {
            throw std::runtime_error("Invalid encoded search input.");
        }
        result.units = units;
        result.bytes = count;
        return result;
    }
    Position Next(Position position, Character value) const
    {
        auto next = position + value.bytes;
        if (dbcs && next / CacheBytes != position / CacheBytes)
        {
            checkpoints[next / CacheBytes] = next;
        }
        return next;
    }
    Position Next(Position position) const
    {
        return position >= Size() ? Size() : Next(position, At(position));
    }
    Position Previous(Position position) const
    {
        if (!position)
        {
            return 0;
        }
        if (width == 2)
        {
            return position - 2;
        }
        if (utf8)
        {
            auto previous = position - 1;
            for (int i = 0; i < 3 && previous && (Byte(previous) & 0xC0) == 0x80; ++i)
            {
                --previous;
            }
            return previous;
        }
        if (!dbcs)
        {
            return position - 1;
        }
        auto block = (position - 1) / CacheBytes;
        auto found = boundaries.find(block);
        if (found == boundaries.end())
        {
            auto checkpoint = checkpoints.upper_bound(block);
            --checkpoint;
            auto current = checkpoint->second;
            while (current < block * CacheBytes)
            {
                auto next = Next(current);
                if (next >= block * CacheBytes)
                {
                    break;
                }
                current = next;
            }
            std::vector<Position> points;
            while (current < (std::min)(Size(), (block + 1) * CacheBytes))
            {
                points.push_back(current);
                current = Next(current);
            }
            if (boundaries.size() >= 4)
            {
                boundaries.erase(boundaries.begin());
            }
            found = boundaries.emplace(block, std::move(points)).first;
        }
        auto next = std::lower_bound(found->second.begin(), found->second.end(), position);
        if (next == found->second.begin())
        {
            throw std::runtime_error("Cannot resolve a search character boundary.");
        }
        return *--next;
    }
    Position Advance(Position position, bool backwards) const
    {
        if (backwards)
        {
            auto previous = Previous(position);
            if (width == 2 && previous && Unit(previous) >= 0xDC00 && Unit(previous) <= 0xDFFF &&
                Unit(previous - 2) >= 0xD800 && Unit(previous - 2) <= 0xDBFF)
            {
                previous -= 2;
            }
            return previous;
        }
        auto next = Next(position);
        if (width == 2 && next < Size() && Unit(position) >= 0xD800 && Unit(position) <= 0xDBFF &&
            Unit(next) >= 0xDC00 && Unit(next) <= 0xDFFF)
        {
            next += 2;
        }
        return next;
    }
    bool Word(Position position) const
    {
        if (position >= Size())
        {
            return false;
        }
        if (width == 1 && (utf8 || leadTable.isAsciiCompatible))
        {
            const auto first = Byte(position);
            if (first < 0x80)
            {
                if ((++visits & 1023) == 0)
                {
                    Check();
                }
                return simd::IsAsciiWordChar(first);
            }
        }
        return simd::IsWordCodeUnit(At(position).value[0]);
    }
    bool WordBefore(Position position) const
    {
        if (!position)
        {
            return false;
        }
        if (width == 1 && (utf8 || (!dbcs && leadTable.isAsciiCompatible)))
        {
            const auto prev = Byte(position - 1);
            if (prev < 0x80)
            {
                if ((++visits & 1023) == 0)
                {
                    Check();
                }
                return simd::IsAsciiWordChar(prev);
            }
        }
        return Word(Advance(position, true));
    }
};
struct Iterator
{
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = wchar_t;
    using difference_type = ptrdiff_t;
    using reference = wchar_t;
    using pointer = const wchar_t*;
    Reader* reader = nullptr;
    Position position = 0;
    unsigned part = 0;
#ifdef MULTIPAD4_REGEX_ITERATOR_BASELINE
#include "../tests/hooks/LazySearch.cpp.03.inc"
#else
    mutable Reader::Character current;
    mutable bool decoded = false;
    const Reader::Character& Current() const
    {
        if ((++reader->visits & 1023) == 0)
        {
            reader->Check();
        }
        if (!decoded)
        {
            current = reader->At(position);
            decoded = true;
        }
        return current;
    }
#endif
    wchar_t operator*() const
    {
        return Current().value[part];
    }
    Iterator& operator++()
    {
        const auto c = Current();
        if (part + 1 < c.units)
        {
            ++part;
        }
        else
        {
#ifdef MULTIPAD4_REGEX_ITERATOR_BASELINE
#include "../tests/hooks/LazySearch.cpp.04.inc"
#else
            position = reader->Next(position, c);
            decoded = false;
#endif
            part = 0;
        }
        return *this;
    }
    Iterator operator++(int)
    {
        auto copy = *this;
        ++*this;
        return copy;
    }
    Iterator& operator--()
    {
        if (part)
        {
            --part;
        }
        else
        {
            position = reader->Previous(position);
#ifndef MULTIPAD4_REGEX_ITERATOR_BASELINE
            decoded = false;
#endif
            part = Current().units - 1;
        }
        return *this;
    }
    Iterator operator--(int)
    {
        auto copy = *this;
        --*this;
        return copy;
    }
    bool operator==(const Iterator& other) const
    {
        return reader == other.reader && position == other.position && part == other.part;
    }
    bool operator!=(const Iterator& other) const
    {
        return !(*this == other);
    }
    unsigned CurrentUnit() const
    {
#ifdef MULTIPAD4_REGEX_ITERATOR_BASELINE
#include "../tests/hooks/LazySearch.cpp.05.inc"
#else
        return Current().value[0];
#endif
    }
    Position Start() const
    {
        if (reader->width == 2 && position && position < reader->Size() && CurrentUnit() >= 0xDC00 &&
            CurrentUnit() <= 0xDFFF && reader->Unit(position - 2) >= 0xD800 && reader->Unit(position - 2) <= 0xDBFF)
        {
            return position - 2;
        }
        return position;
    }
    Position End() const
    {
        if (part)
        {
            return position + Current().bytes;
        }
        if (reader->width == 2 && position && position < reader->Size() && CurrentUnit() >= 0xDC00 &&
            CurrentUnit() <= 0xDFFF && reader->Unit(position - 2) >= 0xD800 && reader->Unit(position - 2) <= 0xDBFF)
        {
            return position + 2;
        }
        return position;
    }
};
} // namespace
struct HitArchive::Impl
{
    struct Record
    {
        Position start, end, line, lineStart;
    };
    HANDLE file = INVALID_HANDLE_VALUE;
    std::vector<Record> pending;
    struct PageIndex
    {
        size_t first, count;
        Position end;
    };
    std::vector<PageIndex> pages;
    size_t cachedPage = SIZE_MAX;
    std::vector<Record> cachedRecords;
    size_t count = 0;
    bool retainOffsets;
    explicit Impl(bool retain) : retainOffsets(retain)
    {
    }
    void Open()
    {
        wchar_t directory[32768]{}, name[32768]{};
        if (!GetTempPathW(_countof(directory), directory) || !GetTempFileNameW(directory, L"MPQ", 0, name))
        {
            throw std::runtime_error("Cannot create search result archive.");
        }
        file = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            DeleteFileW(name);
            throw std::runtime_error("Cannot open search result archive.");
        }
    }
    ~Impl()
    {
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
    }
    void Flush()
    {
        if (pending.empty())
        {
            return;
        }
        if (file == INVALID_HANDLE_VALUE)
        {
            Open();
        }
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>((count - pending.size()) * sizeof(Record));
        DWORD written = 0;
        const auto bytes = static_cast<DWORD>(pending.size() * sizeof(Record));
        const auto needed = pages.size() + (pending.size() + 15) / 16;
        if (needed > pages.capacity())
        {
            pages.reserve((std::max)(needed, pages.capacity() * 2));
        }
        if (!SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) ||
            !WriteFile(file, pending.data(), bytes, &written, nullptr) || written != bytes)
        {
            throw std::runtime_error("Cannot write complete search result archive.");
        }
        const auto first = count - pending.size();
        for (size_t at = 0; at < pending.size(); at += 16)
        {
            const auto take = (std::min)(size_t(16), pending.size() - at);
            pages.push_back({first + at, take, pending[at + take - 1].end});
        }
        pending.clear();
    }
    void ReadRecords(size_t first, Record* records, size_t count) const
    {
#ifdef MULTIPAD4_ARCHIVE_BENCHMARK
#include "../tests/hooks/LazySearch.cpp.06.inc"
#endif
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(first * sizeof(Record));
        DWORD got = 0;
        const auto bytes = static_cast<DWORD>(count * sizeof(Record));
        if (!SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) || !ReadFile(file, records, bytes, &got, nullptr) ||
            got != bytes)
        {
            throw std::runtime_error("Cannot read search result page.");
        }
    }
};
HitArchive::HitArchive(bool retainOffsets) : impl(std::make_unique<Impl>(retainOffsets))
{
}
HitArchive::~HitArchive() = default;
void HitArchive::Append(const SearchHit& hit)
{
    if (impl->count >= static_cast<size_t>(LLONG_MAX) / sizeof(Impl::Record))
    {
        throw std::runtime_error("Too many search results.");
    }
    if (!impl->retainOffsets)
    {
        ++impl->count;
        return;
    }
    impl->pending.push_back({hit.start, hit.end, hit.line, hit.lineStart});
    ++impl->count;
    if (impl->pending.size() == 4096)
    {
        impl->Flush();
    }
}
void HitArchive::AppendArchive(const HitArchive& archive, const std::atomic<bool>* cancel)
{
    if (&archive == this || !impl->retainOffsets || !archive.impl->retainOffsets)
    {
        throw std::runtime_error("Invalid retained search archive merge.");
    }
    if (archive.Count() > static_cast<size_t>(LLONG_MAX) / sizeof(Impl::Record) - Count())
    {
        throw std::runtime_error("Too many search results.");
    }
    auto append = [&](const Impl::Record* data, size_t count)
    {
        while (count)
        {
            if (cancel && cancel->load(std::memory_order_relaxed))
            {
                throw std::runtime_error("Search cancelled.");
            }
            const auto take = (std::min)(count, size_t(4096) - impl->pending.size());
            impl->pending.insert(impl->pending.end(), data, data + take);
            impl->count += take;
            data += take;
            count -= take;
            if (impl->pending.size() == 4096)
            {
                impl->Flush();
            }
        }
    };
    std::vector<Impl::Record> records;
    const auto diskCount = archive.impl->count - archive.impl->pending.size();
    for (size_t at = 0; at < diskCount; at += 4096)
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
        {
            throw std::runtime_error("Search cancelled.");
        }
        records.resize((std::min)(size_t(4096), diskCount - at));
        archive.impl->ReadRecords(at, records.data(), records.size());
        append(records.data(), records.size());
    }
    append(archive.impl->pending.data(), archive.impl->pending.size());
}
size_t HitArchive::Count() const
{
    return impl->count;
}
bool HitArchive::RetainsOffsets() const
{
    return impl->retainOffsets;
}
void HitArchive::AddCount(size_t count)
{
    if (impl->retainOffsets || count > SIZE_MAX - impl->count)
    {
        throw std::runtime_error("Invalid count-only search merge.");
    }
    impl->count += count;
}
SearchHit HitArchive::At(size_t index) const
{
    if (!impl->retainOffsets)
    {
        throw std::runtime_error("Offsets are unavailable for a count-only search.");
    }
    if (index >= impl->count)
    {
        throw std::runtime_error("Invalid search result index.");
    }
    const size_t diskCount = impl->count - impl->pending.size();
    if (index >= diskCount)
    {
        const auto& record = impl->pending[index - diskCount];
        return {record.start, record.end, {}, record.line, record.lineStart};
    }
    if (impl->cachedPage < impl->pages.size())
    {
        const auto& cached = impl->pages[impl->cachedPage];
        if (index >= cached.first && index < cached.first + cached.count)
        {
            const auto& record = impl->cachedRecords[index - cached.first];
            return {record.start, record.end, {}, record.line, record.lineStart};
        }
    }
    auto page = std::upper_bound(impl->pages.begin(), impl->pages.end(), index,
                                 [](size_t value, const Impl::PageIndex& item)
                                 {
                                     return value < item.first;
                                 });
    --page;
    const auto pageIndex = static_cast<size_t>(page - impl->pages.begin());
    impl->cachedPage = SIZE_MAX;
    impl->cachedRecords.resize(page->count);
    impl->ReadRecords(page->first, impl->cachedRecords.data(), page->count);
    impl->cachedPage = pageIndex;
    const auto& record = impl->cachedRecords[index - page->first];
    return {record.start, record.end, {}, record.line, record.lineStart};
}
std::vector<SearchHit> HitArchive::Page(size_t first, size_t count) const
{
    if (!impl->retainOffsets)
    {
        throw std::runtime_error("Offsets are unavailable for a count-only search.");
    }
    if (first > impl->count)
    {
        throw std::runtime_error("Invalid search result page.");
    }
    count = (std::min)(count, impl->count - first);
    std::vector<SearchHit> output;
    output.reserve(count);
    // Small results remain bounded in memory; creating a temp file for every
    // matching (or empty) directory entry would dominate small-file searches.
    if (impl->file == INVALID_HANDLE_VALUE)
    {
        for (size_t i = first; i < first + count; ++i)
        {
            const auto& record = impl->pending[i];
            output.push_back({record.start, record.end, {}, record.line, record.lineStart});
        }
        return output;
    }
    impl->Flush();
    for (size_t index = 0; index < count;)
    {
        const auto take = (std::min)(size_t(4096), count - index);
        std::vector<Impl::Record> records(take);
        impl->ReadRecords(first + index, records.data(), take);
        for (const auto& record : records)
        {
            output.push_back({record.start, record.end, {}, record.line, record.lineStart});
        }
        index += take;
    }
    return output;
}
size_t HitArchive::FirstEndingAtOrAfter(Position position) const
{
    if (!impl->retainOffsets)
    {
        if (!Count())
        {
            return 0;
        }
        throw std::runtime_error("Offsets are unavailable for a count-only search.");
    }
    const auto page = std::lower_bound(impl->pages.begin(), impl->pages.end(), position,
                                       [](const auto& item, auto value)
                                       {
                                           return item.end < value;
                                       });
    if (page == impl->pages.end())
    {
        const auto hit = std::lower_bound(impl->pending.begin(), impl->pending.end(), position,
                                          [](const auto& item, auto value)
                                          {
                                              return item.end < value;
                                          });
        return impl->count - impl->pending.size() + static_cast<size_t>(hit - impl->pending.begin());
    }
    const auto index = static_cast<size_t>(page - impl->pages.begin());
    if (impl->cachedPage != index)
    {
        impl->cachedPage = SIZE_MAX;
        impl->cachedRecords.resize(page->count);
        impl->ReadRecords(page->first, impl->cachedRecords.data(), page->count);
        impl->cachedPage = index;
    }
    const auto hit = std::lower_bound(impl->cachedRecords.begin(), impl->cachedRecords.end(), position,
                                      [](const auto& item, auto value)
                                      {
                                          return item.end < value;
                                      });
    return page->first + static_cast<size_t>(hit - impl->cachedRecords.begin());
}
struct Search::Impl
{
    Reader reader;
    SearchOptions options;
    boost::wregex expression;
    std::string nativeNeedle;
    bool fastLiteral;
    bool fixedRegex = false;
    std::unique_ptr<HitArchive> reverseRegex;
    Position reverseLower = 0, reverseUpper = 0;
    std::string literalBytes;
    Position literalBegin = 0;
    std::wstring literalWide;
    std::vector<uint32_t> wideOffsets;
    bool literalAscii = false, asciiLiteral = false;
    std::string asciiNeedle, foldedBytes;
    Position LiteralOffset(size_t index) const
    {
        return literalBegin + (reader.width == 2 ? index * 2 : literalAscii ? index : wideOffsets[index]);
    }
    void EnsureWideOffsets()
    {
        if (!wideOffsets.empty() || reader.width == 2 || literalAscii)
        {
            return;
        }
        size_t byte = 0, character = 0;
        std::vector<uint32_t> offsets;
        offsets.swap(wideOffsets);
        offsets.resize(literalWide.size() + 1);
        while (byte < literalBytes.size())
        {
            if (character >= literalWide.size())
            {
                throw std::runtime_error("Invalid character mapping in search input.");
            }
            const auto c = static_cast<unsigned char>(literalBytes[byte]);
            const size_t width = reader.utf8 ? (c < 0x80   ? 1
                                                : c < 0xE0 ? 2
                                                : c < 0xF0 ? 3
                                                           : 4)
                                             : reader.leadTable.CharWidth(literalBytes, byte);
            offsets[character++] = static_cast<uint32_t>(byte);
            if (character < literalWide.size() && literalWide[character - 1] >= 0xD800 &&
                literalWide[character - 1] <= 0xDBFF && literalWide[character] >= 0xDC00 &&
                literalWide[character] <= 0xDFFF)
            {
                offsets[character++] = static_cast<uint32_t>(byte);
            }
            byte += width;
        }
        if (character != literalWide.size())
        {
            throw std::runtime_error("Invalid character mapping in search input.");
        }
        offsets.back() = static_cast<uint32_t>(literalBytes.size());
        wideOffsets = std::move(offsets);
    }
    size_t TailByteOffset(size_t targetWide)
    {
        if (!wideOffsets.empty() || reader.width == 2 || literalAscii)
        {
            return static_cast<size_t>(LiteralOffset(targetWide) - literalBegin);
        }
        if (targetWide >= literalWide.size())
        {
            return literalBytes.size();
        }
        if (targetWide == 0)
        {
            return 0;
        }
        if (reader.utf8)
        {
            size_t byte = literalBytes.size();
            size_t wide = literalWide.size();
            while (wide > targetWide && byte > 0)
            {
                --byte;
                while (byte > 0 && (static_cast<unsigned char>(literalBytes[byte]) & 0xC0) == 0x80)
                {
                    --byte;
                }
                --wide;
                if (wide > 0 && literalWide[wide] >= 0xDC00 && literalWide[wide] <= 0xDFFF &&
                    literalWide[wide - 1] >= 0xD800 && literalWide[wide - 1] <= 0xDBFF)
                {
                    --wide;
                }
            }
            return byte;
        }
        if (!files::IsStatefulCodePage(reader.codePage) && reader.codePage != 42)
        {
            size_t byte = 0, character = 0;
            while (byte < literalBytes.size() && character < targetWide)
            {
                const size_t width = reader.leadTable.CharWidth(literalBytes, byte);
                ++character;
                if (character < literalWide.size() && literalWide[character - 1] >= 0xD800 &&
                    literalWide[character - 1] <= 0xDBFF && literalWide[character] >= 0xDC00 &&
                    literalWide[character] <= 0xDFFF)
                {
                    ++character;
                }
                byte += width;
            }
            return byte;
        }
        EnsureWideOffsets();
        return wideOffsets[targetWide];
    }
    size_t WideIndexForByteOffset(size_t rel)
    {
        if (reader.width == 2)
        {
            return rel / 2;
        }
        if (literalAscii)
        {
            return rel;
        }
        if (rel == 0)
        {
            return 0;
        }
        if (rel >= literalBytes.size())
        {
            return literalWide.size();
        }
        if (wideOffsets.empty() && rel <= 64 &&
            (reader.utf8 || (!files::IsStatefulCodePage(reader.codePage) && reader.codePage != 42)))
        {
            size_t byte = 0, character = 0;
            while (byte < rel && byte < literalBytes.size())
            {
                const auto c = static_cast<unsigned char>(literalBytes[byte]);
                const size_t width = reader.utf8 ? (c < 0x80   ? 1
                                                    : c < 0xE0 ? 2
                                                    : c < 0xF0 ? 3
                                                               : 4)
                                                 : reader.leadTable.CharWidth(literalBytes, byte);
                ++character;
                if (character < literalWide.size() && literalWide[character - 1] >= 0xD800 &&
                    literalWide[character - 1] <= 0xDBFF && literalWide[character] >= 0xDC00 &&
                    literalWide[character] <= 0xDFFF)
                {
                    ++character;
                }
                byte += width;
            }
            return character;
        }
        EnsureWideOffsets();
        return static_cast<size_t>(std::lower_bound(wideOffsets.begin(), wideOffsets.end(), rel) - wideOffsets.begin());
    }
    void LoadLiteral(Position begin, Position end)
    {
        reader.Check();
        literalBegin = begin;
        const auto requested = (std::min)(end - begin, Position(1024 * 1024 + nativeNeedle.size() + 8));
        literalBytes = reader.Read(begin, static_cast<size_t>(requested));
        auto count = literalBytes.size();
        if (begin + count < end)
        {
            count -= 8;
            if (reader.utf8)
            {
                while (count && (static_cast<unsigned char>(literalBytes[count]) & 0xC0) == 0x80)
                {
                    --count;
                }
            }
            else if (reader.width == 2)
            {
                count -= count % 2;
                auto unit = static_cast<unsigned char>(literalBytes[count - 2]) |
                            (static_cast<unsigned char>(literalBytes[count - 1]) << 8);
                if (!reader.little)
                {
                    unit = (unit >> 8) | ((unit & 255) << 8);
                }
                if (unit >= 0xD800 && unit <= 0xDBFF)
                {
                    count -= 2;
                }
            }
            else if (reader.dbcs && (reader.leadTable.isGb18030 || reader.leadTable.hasLeadBytes))
            {
                if (!(reader.leadTable.isAsciiCompatible &&
                      simd::IsAscii(std::string_view(literalBytes.data(), count))))
                {
                    size_t position = 0;
                    while (position < count)
                    {
                        const size_t width = reader.leadTable.CharWidth(literalBytes, position);
                        if (position + width > count)
                        {
                            count = position;
                            break;
                        }
                        position += width;
                    }
                }
            }
        }
        literalBytes.resize(count);
        literalWide.clear();
        wideOffsets.clear();
        asciiLiteral = false;
        if (fastLiteral)
        {
            return;
        }
        const bool plainAscii = reader.width == 1 && (reader.utf8 || reader.leadTable.isAsciiCompatible);
        literalAscii = plainAscii && simd::IsAscii(literalBytes);
        if (literalAscii)
        {
            if (!asciiNeedle.empty())
            {
                asciiLiteral = true;
                foldedBytes = literalBytes;
                if (!options.matchCase)
                {
                    FoldAscii(foldedBytes);
                }
                return;
            }
            literalWide.resize(literalBytes.size());
            const auto* src = reinterpret_cast<const unsigned char*>(literalBytes.data());
            auto* dst = literalWide.data();
            for (size_t i = 0; i < literalBytes.size(); ++i)
            {
                dst[i] = src[i];
            }
            return;
        }
        if (reader.utf8)
        {
            if (!literalBytes.empty())
            {
                const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, literalBytes.data(),
                                                       static_cast<int>(literalBytes.size()), nullptr, 0);
                if (needed <= 0)
                {
                    throw files::InvalidByteSequence("Invalid UTF-8.");
                }
                literalWide.resize(static_cast<size_t>(needed));
                if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, literalBytes.data(),
                                         static_cast<int>(literalBytes.size()), literalWide.data(), needed))
                {
                    throw files::InvalidByteSequence("Invalid UTF-8.");
                }
            }
            return;
        }
        auto utf8 = files::Decode(literalBytes, reader.encoding, false).utf8;
        literalWide = files::FromUtf8(utf8);
        if (!plainAscii)
        {
            literalAscii =
                reader.width == 1 && literalWide.size() == literalBytes.size() && simd::IsAscii(literalBytes);
        }
    }
    std::optional<SearchHit> Literal(Position begin, Position end)
    {
        auto cursor = begin;
        for (;;)
        {
            reader.Check();
            if (literalBytes.empty() || cursor < literalBegin || cursor >= literalBegin + literalBytes.size())
            {
                LoadLiteral(cursor, end);
            }
            if (literalBytes.empty())
            {
                return {};
            }
            const auto cacheEnd = (std::min)(end, literalBegin + literalBytes.size());
            if (fastLiteral || asciiLiteral)
            {
                const auto& bytes = asciiLiteral ? foldedBytes : literalBytes;
                const auto& needle = asciiLiteral ? asciiNeedle : nativeNeedle;
                auto found = bytes.find(needle, static_cast<size_t>(cursor - literalBegin));
                while (found != std::string::npos)
                {
                    const auto start = literalBegin + found, finish = start + needle.size();
                    if (finish > end)
                    {
                        break;
                    }
                    if (start % reader.width == 0 &&
                        ((!options.wholeWord && !options.wordStart) || !reader.WordBefore(start)) &&
                        (!options.wholeWord || !reader.Word(finish)))
                    {
                        return SearchHit{start, finish, {{start, finish, true}}};
                    }
                    found = bytes.find(needle, found + 1);
                }
            }
            else
            {
                size_t first = WideIndexForByteOffset(static_cast<size_t>(cursor - literalBegin));
                while (first <= literalWide.size())
                {
                    auto found = FindStringOrdinal(FIND_FROMSTART, literalWide.data() + first,
                                                   static_cast<int>(literalWide.size() - first), options.pattern.data(),
                                                   static_cast<int>(options.pattern.size()), !options.matchCase);
                    if (found < 0)
                    {
                        break;
                    }
                    EnsureWideOffsets();
                    auto at = first + found, last = at + options.pattern.size();
                    auto start = LiteralOffset(at), finish = LiteralOffset(last);
                    if (finish > end)
                    {
                        break;
                    }
                    if (((!options.wholeWord && !options.wordStart) || !reader.WordBefore(start)) &&
                        (!options.wholeWord || !reader.Word(finish)))
                    {
                        return SearchHit{start, finish, {{start, finish, true}}};
                    }
                    first = at + 1;
                }
            }
            if (cacheEnd >= end)
            {
                return {};
            }
            Position next;
            if (fastLiteral || asciiLiteral)
            {
                next = cacheEnd - (std::min)(Position(nativeNeedle.size() - 1), cacheEnd - literalBegin);
            }
            else
            {
                auto overlap = (std::min)(literalWide.size(), options.pattern.size() + 2);
                auto first = literalWide.size() - overlap;
                if (first && literalWide[first] >= 0xDC00 && literalWide[first] <= 0xDFFF)
                {
                    --first;
                }
                next = literalBegin + TailByteOffset(first);
            }
            if (next <= cursor)
            {
                next = reader.Advance(cursor, false);
            }
            cursor = next;
            literalBytes.clear();
        }
    }
    std::optional<SearchHit> ReverseLiteral(Position begin, Position end)
    {
        const auto halo = Halo();
        for (;;)
        {
            reader.Check();
            if (end <= begin || options.pattern.empty())
            {
                return {};
            }
            if (literalBytes.empty() || end <= literalBegin || end > literalBegin + literalBytes.size() ||
                (literalBegin > begin && end - literalBegin <= halo + 4))
            {
                auto first = end - begin > 1024 * 1024 ? end - 1024 * 1024 : begin;
                first = reader.dbcs && first ? reader.Previous(first) : reader.Align(first);
                LoadLiteral(first, end);
            }
            const auto lower = (std::max)(begin, literalBegin);
            auto acceptable = [&](Position first, Position last)
            {
                return first >= lower && last <= end && first % reader.width == 0 &&
                       ((!options.wholeWord && !options.wordStart) || !reader.WordBefore(first)) &&
                       (!options.wholeWord || !reader.Word(last));
            };
            if (fastLiteral || asciiLiteral)
            {
                const auto& bytes = asciiLiteral ? foldedBytes : literalBytes;
                const auto& needle = asciiLiteral ? asciiNeedle : nativeNeedle;
                if (end - literalBegin >= needle.size())
                {
                    auto found = bytes.rfind(needle, static_cast<size_t>(end - literalBegin - needle.size()));
                    while (found != std::string::npos)
                    {
                        const auto first = literalBegin + found, last = first + needle.size();
                        if (first < lower)
                        {
                            break;
                        }
                        if (acceptable(first, last))
                        {
                            return SearchHit{first, last, {{first, last, true}}};
                        }
                        if (!found)
                        {
                            break;
                        }
                        found = bytes.rfind(needle, found - 1);
                    }
                }
            }
            else
            {
                const auto first = WideIndexForByteOffset(static_cast<size_t>(lower - literalBegin));
                auto last = WideIndexForByteOffset(static_cast<size_t>(end - literalBegin));
                while (last > first)
                {
                    const auto found = FindStringOrdinal(FIND_FROMEND, literalWide.data() + first,
                                                         static_cast<int>(last - first), options.pattern.data(),
                                                         static_cast<int>(options.pattern.size()), !options.matchCase);
                    if (found < 0)
                    {
                        break;
                    }
                    EnsureWideOffsets();
                    const auto at = first + found, finish = at + options.pattern.size();
                    const auto start = LiteralOffset(at), stop = LiteralOffset(finish);
                    if (acceptable(start, stop))
                    {
                        return SearchHit{start, stop, {{start, stop, true}}};
                    }
                    last = finish - 1;
                }
            }
            if (literalBegin <= begin)
            {
                return {};
            }
            const auto overlapEnd = reader.Align(literalBegin + halo);
            const auto next = reader.Advance(reader.Previous(overlapEnd), false);
            if (next <= begin || next >= end)
            {
                throw std::runtime_error("Invalid reverse search block boundary.");
            }
            end = next;
            literalBytes.clear();
        }
    }
    Impl(Document::Snapshot snapshot, files::Encoding encoding, SearchOptions value, const std::atomic<bool>* cancel,
         bool independentReads)
        : reader(std::move(snapshot), encoding, cancel, independentReads), options(std::move(value)),
          fastLiteral(!options.regex && options.matchCase && !options.wholeWord && !options.wordStart && !reader.dbcs)
    {
        if (options.pattern.size() > INT_MAX)
        {
            throw std::runtime_error("Search expression is too long.");
        }
        // Decode-only consumers do not need a compiled expression or an encodable native needle.
        if (!reader.SupportsMapping())
        {
            return;
        }
        try
        {
            boost::wregex::flag_type flags = options.regex ? boost::wregex::ECMAScript : boost::wregex::literal;
            if (!options.matchCase)
            {
                flags |= boost::wregex::icase;
            }
            if (!options.pattern.empty())
            {
                expression.assign(options.pattern, flags);
            }
        }
        catch (const boost::regex_error& error)
        {
            throw std::runtime_error(std::string("Invalid regular expression: ") + error.what());
        }
        fixedRegex = options.regex && !options.pattern.empty() &&
                     options.pattern.find_first_of(L"\\.^$|?*+()[]{}") == std::wstring::npos;
        if (!options.regex)
        {
            nativeNeedle = files::Encode({files::ToUtf8(options.pattern), Plain(encoding)});
            if (reader.width == 1 && std::all_of(options.pattern.begin(), options.pattern.end(),
                                                 [](wchar_t c)
                                                 {
                                                     return c < 128;
                                                 }))
            {
                asciiNeedle = nativeNeedle;
                if (!options.matchCase)
                {
                    for (char& c : asciiNeedle)
                    {
                        if (c >= 'A' && c <= 'Z')
                        {
                            c += 'a' - 'A';
                        }
                    }
                }
            }
        }
    }
    std::optional<SearchHit> ReverseFixedRegex(Position lower, Position upper)
    {
        // Literal regexes have no upper-bound dependencies, but retain regex non-overlap.
        if (!reverseRegex || lower != reverseLower || upper > reverseUpper)
        {
            auto hits = std::make_unique<HitArchive>();
            for (auto position = lower; position <= upper;)
            {
                auto hit = Forward(position, upper);
                if (!hit)
                {
                    break;
                }
                hits->Append(*hit);
                position = hit->end;
            }
            reverseRegex = std::move(hits);
            reverseLower = lower;
            reverseUpper = upper;
        }
        reader.Check();
        const size_t first = upper == (std::numeric_limits<Position>::max)()
                                 ? reverseRegex->Count()
                                 : reverseRegex->FirstEndingAtOrAfter(upper + 1);
        if (!first)
        {
            return {};
        }
        auto hit = reverseRegex->At(first - 1);
        hit.captures.push_back({hit.start, hit.end, true});
        return hit;
    }
    static constexpr Position ParallelBlock = 64 * 1024 * 1024;
    unsigned Workers(Position length) const
    {
        if (options.regex || options.pattern.empty() || reader.dbcs || nativeNeedle.size() > 1024 * 1024 ||
            length < ParallelBlock)
        {
            return 1;
        }
        const auto available = work::Concurrency();
        return (std::min)(options.workers ? options.workers : 8u, (std::min)(available, 8u));
    }
    Position Halo() const
    {
        return Position(options.pattern.size()) * 4 + 8;
    }
    struct Job
    {
        Position first = 0, last = 0, limit = 0, lastEnd = 0;
        std::optional<SearchHit> hit;
        std::shared_ptr<HitArchive> archive;
        std::exception_ptr error;
    };
    void Scan(Job& job, bool backwards, bool enumerate, bool retainOffsets)
    {
        auto serial = options;
        serial.workers = 1;
        Search search(reader.snapshot, reader.encoding, serial, reader.cancel, true);
        if (enumerate)
        {
            job.archive = std::make_shared<HitArchive>(retainOffsets);
            auto position = job.first;
            while (position < job.last)
            {
                auto hit = search.Next(position, job.limit);
                if (!hit || hit->start >= job.last)
                {
                    break;
                }
                if (!job.hit)
                {
                    job.hit = hit;
                }
                job.archive->Append(*hit);
                job.lastEnd = hit->end;
                position = hit->end;
            }
        }
        else if (!backwards)
        {
            job.hit = search.Next(job.first, job.limit);
            if (job.hit && job.hit->start >= job.last)
            {
                job.hit.reset();
            }
        }
        else
        {
            auto end = job.limit;
            while (end > job.first)
            {
                auto hit = search.Next(end, job.first, true);
                if (!hit)
                {
                    break;
                }
                if (hit->start < job.last)
                {
                    job.hit = std::move(hit);
                    break;
                }
                end = search.Advance(hit->end, true);
            }
        }
    }
    std::vector<Job> Batch(Position first, Position last, Position globalLimit, bool backwards, bool enumerate,
                           bool retainOffsets)
    {
        reader.Check();
        std::vector<Job> jobs;
        for (auto at = first; at < last;)
        {
            const auto next = (std::min)(last, reader.Align((std::min)(last, at + ParallelBlock)));
            jobs.push_back(
                {at, next, (std::min)(globalLimit, reader.Align(next + (std::min)(Halo(), globalLimit - next)))});
            at = next;
        }
        work::ParallelFor(jobs.size(),
                          [&](size_t index)
                          {
                              try
                              {
                                  Scan(jobs[index], backwards, enumerate, retainOffsets);
                              }
                              catch (...)
                              {
                                  jobs[index].error = std::current_exception();
                              }
                          });
        reader.Check();
        return jobs;
    }
    std::optional<SearchHit> Forward(Position begin, Position end)
    {
        reader.Check();
        if (begin > end || end > reader.Size())
        {
            return {};
        }
        if (!options.regex)
        {
            return options.pattern.empty() ? std::optional<SearchHit>{} : Literal(begin, end);
        }
        // Scintilla starts regex ranges outside a CRLF pair. A previous
        // one-character match may have ended between its two code units.
        auto current = begin;
        if (current && current < end && reader.At(current).value[0] == L'\n' &&
            reader.At(reader.Previous(current)).value[0] == L'\r')
        {
            current = reader.Next(current);
        }
        for (;;)
        {
            reader.Check();
            auto flags = boost::regex_constants::match_default;
            if (!options.dotAll)
            {
                flags |= boost::regex_constants::match_not_dot_newline;
            }
            if (current)
            {
                flags |= boost::regex_constants::match_prev_avail | boost::regex_constants::match_not_bob;
            }
            if (end < reader.Size())
            {
                flags |= boost::regex_constants::match_not_eob;
                auto c = reader.At(end).value[0];
                if (c != L'\n' && c != L'\r')
                {
                    flags |= boost::regex_constants::match_not_eol;
                }
            }
            boost::match_results<Iterator> match;
            bool found = false;
            try
            {
                found = boost::regex_search(Iterator{&reader, current}, Iterator{&reader, end}, match, expression,
                                            flags, Iterator{&reader, 0});
            }
            catch (const boost::regex_error& error)
            {
                throw std::runtime_error(std::string("Regular expression failed: ") + error.what());
            }
            if (!found)
            {
                return {};
            }
            SearchHit hit;
            hit.start = match[0].first.Start();
            hit.end = match[0].second.End();
            if (hit.start >= begin && hit.end <= end &&
                ((!options.wholeWord && !options.wordStart) || !reader.WordBefore(hit.start)) &&
                (!options.wholeWord || !reader.Word(hit.end)))
            {
                for (size_t group = 0; group < (std::min)(match.size(), size_t(10)); ++group)
                {
                    hit.captures.push_back(
                        {match[group].first.Start(), match[group].second.End(), match[group].matched});
                }
                return hit;
            }
            if (hit.start >= end)
            {
                return {};
            }
            current = reader.Advance(hit.start, false);
        }
    }
};
Search::Search(Document::Snapshot snapshot, files::Encoding encoding, SearchOptions options,
               const std::atomic<bool>* cancel, bool independentReads)
    : impl(std::make_unique<Impl>(std::move(snapshot), encoding, std::move(options), cancel, independentReads))
{
}
Search::~Search() = default;
void Search::SetCancellation(const std::atomic<bool>* cancel)
{
    impl->reader.readCancellation.reset();
    impl->reader.cancel = cancel;
    if (cancel)
    {
        impl->reader.readCancellation = std::make_unique<work::ReadCancellation>(cancel);
    }
}
void Search::Rebase(Document::Snapshot snapshot)
{
    impl->reader.snapshot = std::move(snapshot);
    if (impl->reader.session)
    {
        impl->reader.session = std::make_unique<Document::ReadSession>(impl->reader.snapshot);
    }
    impl->reader.cache = {};
    impl->reader.checkpoints = {{0, 0}};
    impl->reader.boundaries.clear();
    impl->literalBytes.clear();
    impl->literalWide.clear();
    impl->wideOffsets.clear();
    impl->reverseRegex.reset();
}
Position Search::Advance(Position position, bool backwards) const
{
    impl->reader.CheckMapping();
    return impl->reader.Advance(position, backwards);
}
Position Search::Size() const
{
    return impl->reader.Size();
}
std::optional<SearchHit> Search::Next(Position start, Position limit, bool backwards)
{
    impl->reader.CheckMapping();
    const auto size = Size();
    if (start > size || limit > size || (!backwards && start > limit) || (backwards && start < limit))
    {
        return {};
    }
    const auto workers = impl->Workers(backwards ? start - limit : limit - start);
    if (workers > 1)
    {
        const auto lower = backwards ? limit : start, upper = backwards ? start : limit;
        auto first = lower, last = upper;
        // Keep nearby matches cheap; only launch multiple workers after a miss.
        if (!backwards)
        {
            const auto probeEnd = impl->reader.Align((std::min)(upper, first + 256 * 1024));
            if (auto hit = impl->Forward(
                    first,
                    (std::min)(upper, impl->reader.Align(probeEnd + (std::min)(impl->Halo(), upper - probeEnd)))))
            {
                return hit;
            }
            first = probeEnd;
        }
        else
        {
            auto serial = impl->options;
            serial.workers = 1;
            Search nearby(impl->reader.snapshot, impl->reader.encoding, serial, impl->reader.cancel, true);
            const auto probeBegin = impl->reader.Align(upper - lower > 256 * 1024 ? upper - 256 * 1024 : lower);
            if (auto hit = nearby.Next(upper, probeBegin, true))
            {
                return hit;
            }
            last = probeBegin;
        }
        while (first < last)
        {
            const auto batchFirst = backwards ? (last - first > impl->ParallelBlock * workers
                                                     ? impl->reader.Align(last - impl->ParallelBlock * workers)
                                                     : first)
                                              : first;
            const auto batchLast =
                backwards
                    ? last
                    : (std::min)(last, impl->reader.Align((std::min)(last, first + impl->ParallelBlock * workers)));
            auto jobs = impl->Batch(batchFirst, batchLast, upper, backwards, false, false);
            for (size_t index = 0; index < jobs.size(); ++index)
            {
                auto& job = jobs[backwards ? jobs.size() - 1 - index : index];
                if (job.error)
                {
                    std::rethrow_exception(job.error);
                }
                if (job.hit)
                {
                    return job.hit;
                }
            }
            if (backwards)
            {
                last = batchFirst;
            }
            else
            {
                first = batchLast;
            }
        }
        return {};
    }
    if (!backwards)
    {
        return impl->Forward(start, limit);
    }
    if (start < limit)
    {
        return {};
    }
    if (impl->fastLiteral && impl->Halo() > 512 * 1024)
    {
        // Preserve the existing native path for needles larger than a decoded block halo.
        for (auto end = start; end > limit;)
        {
            impl->reader.Check();
            const auto bytesToRead = Position(1024 * 1024) + impl->nativeNeedle.size();
            const auto begin = end - limit > bytesToRead ? end - bytesToRead : limit;
            auto bytes = impl->reader.Read(begin, static_cast<size_t>(end - begin));
            auto found = bytes.rfind(impl->nativeNeedle);
            while (found != std::string::npos && (begin + found) % impl->reader.width)
            {
                if (!found)
                {
                    found = std::string::npos;
                    break;
                }
                found = bytes.rfind(impl->nativeNeedle, found - 1);
            }
            if (found != std::string::npos)
            {
                const auto at = begin + found;
                return SearchHit{at, at + impl->nativeNeedle.size(), {{at, at + impl->nativeNeedle.size(), true}}};
            }
            if (begin == limit)
            {
                break;
            }
            end = begin + impl->nativeNeedle.size() - 1;
        }
        return {};
    }
    if (!impl->options.regex && impl->Halo() <= 512 * 1024)
    {
        return impl->ReverseLiteral(limit, start);
    }
    if (impl->fixedRegex)
    {
        return impl->ReverseFixedRegex(limit, start);
    }
    std::optional<SearchHit> last;
    auto position = limit;
    while (position <= start)
    {
        auto match = impl->Forward(position, start);
        if (!match)
        {
            break;
        }
        last = match;
        auto next = impl->options.regex ? match->end : match->start;
        if (next == match->start)
        {
            if (next == start)
            {
                break;
            }
            next = Advance(next);
        }
        if (next <= position)
        {
            break;
        }
        position = next;
    }
    return last;
}
void Search::Enumerate(Position first, Position limit, HitArchive& hits)
{
    impl->reader.CheckMapping();
    if (first > limit || limit > Size() || impl->options.pattern.empty())
    {
        return;
    }
    const auto workers = impl->Workers(limit - first);
    if (workers == 1)
    {
        while (first <= limit)
        {
            auto hit = Next(first, limit);
            if (!hit)
            {
                break;
            }
            hits.Append(*hit);
            first = hit->end;
            if (first == hit->start)
            {
                if (first == limit)
                {
                    break;
                }
                first = Advance(first);
            }
        }
        return;
    }
    auto previousEnd = first;
    while (first < limit)
    {
        const auto last =
            (std::min)(limit, impl->reader.Align((std::min)(limit, first + impl->ParallelBlock * workers)));
        auto jobs = impl->Batch(first, last, limit, false, true, hits.RetainsOffsets());
        for (auto& job : jobs)
        {
            if (job.error)
            {
                std::rethrow_exception(job.error);
            }
            // Local non-overlapping matches can have a different phase when a
            // previous block's match crosses the boundary (e.g. repeated aaa).
            // Replay only that block from the global accepted endpoint.
            if (job.hit && job.hit->start < previousEnd)
            {
                job.first = previousEnd;
                job.hit.reset();
                job.lastEnd = 0;
                impl->Scan(job, false, true, hits.RetainsOffsets());
            }
            if (!job.hit)
            {
                continue;
            }
            previousEnd = job.lastEnd;
            if (!hits.RetainsOffsets())
            {
                hits.AddCount(job.archive->Count());
            }
            else
            {
                hits.AppendArchive(*job.archive, impl->reader.cancel);
            }
        }
        first = last;
    }
}
std::string Search::Utf8(Position start, Position length) const
{
    if (length > static_cast<Position>(std::string().max_size()))
    {
        throw std::runtime_error("Search text exceeds available address space.");
    }
    return files::Decode(impl->reader.Read(start, static_cast<size_t>(length)), impl->reader.encoding, false).utf8;
}
std::string Search::Native(std::string_view text) const
{
    return files::Encode({std::string(text), impl->reader.encoding});
}
std::string Search::Substitute(const SearchHit& hit, std::string_view replacement, bool expandCaptures) const
{
    if (!expandCaptures)
    {
        return std::string(replacement);
    }
    std::string output;
    for (size_t i = 0; i < replacement.size(); ++i)
    {
        auto c = replacement[i];
        if ((c == '\\' || c == '$') && i + 1 < replacement.size())
        {
            auto next = replacement[i + 1];
            int group = next >= '0' && next <= '9' ? next - '0' : c == '$' && next == '&' ? 0 : -1;
            if (group >= 0)
            {
                if (static_cast<size_t>(group) < hit.captures.size() && hit.captures[group].matched)
                {
                    output += Utf8(hit.captures[group].start, hit.captures[group].end - hit.captures[group].start);
                }
                ++i;
                continue;
            }
            if (c == '$' && next == '$')
            {
                output += '$';
                ++i;
                continue;
            }
            if (c == '\\')
            {
                const auto at = std::string_view("\\abefnrtv").find(next);
                if (at != std::string_view::npos)
                {
                    output += "\\\a\b\x1B\f\n\r\t\v"[at];
                    ++i;
                    continue;
                }
            }
        }
        output += c;
    }
    return output;
}
} // namespace large
