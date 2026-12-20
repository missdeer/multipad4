#include <mutex>
#include "FileIO.h"
#include "SimdText.h"
#include <windows.h>
#include <psapi.h>
#include <atomic>
#include <bit>
#include <emmintrin.h>
#include "ThreadPool.h"
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <algorithm>
#include <regex>
#include <cctype>
#include <unordered_map>
#include <climits>
#include <exception>
#include "FileVariables.h"
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/BufferedPipeline.h"
#endif
namespace files
{
namespace
{
long long ReadClock()
{
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    return tick.QuadPart;
}
double ReadElapsed(long long start)
{
    static const double scale = []
    {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        return 1000.0 / frequency.QuadPart;
    }();
    return (ReadClock() - start) * scale;
}
struct ReadFaults
{
    ReadStats* stats;
    DWORD start = 0;
    explicit ReadFaults(ReadStats* trace) : stats(trace)
    {
        PROCESS_MEMORY_COUNTERS memory{sizeof(memory)};
        if (stats && GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        {
            start = memory.PageFaultCount;
        }
    }
    ~ReadFaults()
    {
        PROCESS_MEMORY_COUNTERS memory{sizeof(memory)};
        if (stats && GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        {
            stats->pageFaults = memory.PageFaultCount - start;
        }
    }
};
struct ReadTimer
{
    double* output;
    long long start;
    explicit ReadTimer(double* target) : output(target), start(target ? ReadClock() : 0)
    {
    }
    ~ReadTimer()
    {
        if (output)
        {
            *output += ReadElapsed(start);
        }
    }
};
// Independent validation jobs share only the failure flag. ParallelFor drains
// every callback before the borrowed mapped view can be released or reused.
class Utf8Validator
{
    unsigned workers;
    void Check(std::string_view input, size_t index, std::atomic<bool>& valid) const noexcept
    {
        size_t begin = input.size() * index / workers, end = input.size() * (index + 1) / workers;
        while (begin && begin < input.size() && (static_cast<unsigned char>(input[begin]) & 0xC0) == 0x80)
        {
            ++begin;
        }
        while (end < input.size() && (static_cast<unsigned char>(input[end]) & 0xC0) == 0x80)
        {
            ++end;
        }
        if (!simd::IsValidUtf8(input.substr(begin, end - begin)))
        {
            valid.store(false, std::memory_order_relaxed);
        }
    }

  public:
    explicit Utf8Validator(unsigned count) : workers((std::clamp)(count, 1u, 8u))
    {
    }
    bool Validate(std::string_view text) const
    {
        if (workers == 1 || text.size() < 1024 * 1024)
        {
            return simd::IsValidUtf8(text);
        }
        std::atomic<bool> valid{true};
        work::ParallelFor(workers,
                          [&](size_t index)
                          {
                              Check(text, index, valid);
                          });
        return valid.load(std::memory_order_relaxed);
    }
};
constexpr size_t ConversionChunk = 16 * 1024 * 1024;
[[noreturn]] void Fail(const char* message)
{
    throw std::runtime_error(message);
}
size_t Utf8End(const std::string& text, size_t start)
{
    size_t end = (std::min)(text.size(), start + ConversionChunk);
    if (end < text.size())
    {
        while (end > start && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
        {
            --end;
        }
    }
    return end;
}
size_t ChunkEnd(std::string_view bytes, Encoding encoding, bool last);
void Validate(std::string_view text)
{
    if (!simd::IsValidUtf8(text))
    {
        throw InvalidByteSequence("Invalid UTF-8.");
    }
}
const DbcsLeadTable& BoundLeadTable(unsigned page)
{
    thread_local DbcsLeadTable table;
    table.Bind(page);
    return table;
}
} // namespace
void DbcsLeadTable::Invalidate() noexcept
{
    codePage = InvalidCodePage;
    maxCharSize = 1;
    isGb18030 = false;
    hasLeadBytes = false;
    isAsciiCompatible = false;
    leadBytes.fill(0);
}
void DbcsLeadTable::Bind(unsigned page)
{
    if (codePage == page)
    {
        return;
    }
    Invalidate();
    if (page == CP_UTF8)
    {
        codePage = page;
        maxCharSize = 4;
        isAsciiCompatible = true;
        return;
    }
    CPINFO info{};
    if (!GetCPInfo(page, &info))
    {
        Fail("Encoding is not installed.");
    }
    codePage = page;
    maxCharSize = info.MaxCharSize;
    isGb18030 = (page == CodePageGb18030);
    if (maxCharSize > 1 && !isGb18030)
    {
        for (size_t i = 0; i + 1 < MAX_LEADBYTES && info.LeadByte[i]; i += 2)
        {
            const unsigned lo = info.LeadByte[i];
            const unsigned hi = info.LeadByte[i + 1];
            for (unsigned c = lo; c <= hi; ++c)
            {
                leadBytes[c] = 1;
                hasLeadBytes = true;
            }
        }
    }
    if (!IsStatefulCodePage(page) && page != 42 &&
        std::none_of(leadBytes.begin(), leadBytes.begin() + 128,
                     [](uint8_t v)
                     {
                         return v != 0;
                     }))
    {
        char ascii[128];
        for (int i = 0; i < 128; ++i)
        {
            ascii[i] = static_cast<char>(i);
        }
        wchar_t wide[128]{};
        if (MultiByteToWideChar(page, 0, ascii, 128, wide, 128) == 128)
        {
            bool exact = true;
            for (int i = 0; i < 128; ++i)
            {
                if (wide[i] != static_cast<wchar_t>(i))
                {
                    exact = false;
                    break;
                }
            }
            if (exact)
            {
                char roundTrip[128]{};
                BOOL usedDefault = FALSE;
                const bool unicodePage = page == CP_UTF8 || page == CP_UTF7 || page == CodePageGb18030;
                const DWORD flags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : unicodePage ? 0 : WC_NO_BEST_FIT_CHARS;
                auto* used = unicodePage ? nullptr : &usedDefault;
                int len = WideCharToMultiByte(page, flags, wide, 128, roundTrip, 128, nullptr, used);
                if (!len && GetLastError() == ERROR_INVALID_FLAGS)
                {
                    usedDefault = FALSE;
                    len = WideCharToMultiByte(page, 0, wide, 128, roundTrip, 128, nullptr, used);
                }
                exact = (len == 128 && !usedDefault && std::memcmp(roundTrip, ascii, 128) == 0);
            }
            isAsciiCompatible = exact;
        }
    }
}
std::string ToUtf8(const std::wstring& text)
{
    std::string output;
    for (size_t start = 0; start < text.size();)
    {
        size_t end = (std::min)(text.size(), start + ConversionChunk);
        if (end < text.size() && text[end - 1] >= 0xD800 && text[end - 1] <= 0xDBFF)
        {
            --end;
        }
        int count = static_cast<int>(end - start);
        int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data() + start, count, nullptr, 0, nullptr,
                                         nullptr);
        if (!length)
        {
            Fail("Invalid UTF-16 text.");
        }
        auto offset = output.size();
        output.resize(offset + length);
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data() + start, count, output.data() + offset,
                                 length, nullptr, nullptr))
        {
            Fail("Invalid UTF-16 text.");
        }
        start = end;
    }
    return output;
}
std::wstring FromUtf8(const std::string& text)
{
    std::wstring output;
    for (size_t start = 0; start < text.size();)
    {
        auto end = Utf8End(text, start);
        if (end == start)
        {
            Fail("Invalid UTF-8.");
        }
        int count = static_cast<int>(end - start);
        int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data() + start, count, nullptr, 0);
        if (!length)
        {
            Fail("Invalid UTF-8.");
        }
        auto offset = output.size();
        output.resize(offset + length);
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data() + start, count, output.data() + offset,
                                 length))
        {
            Fail("Invalid UTF-8.");
        }
        start = end;
    }
    return output;
}
unsigned CodePage(Encoding encoding)
{
    if (encoding == Encoding::Ansi || encoding == Encoding::Oem)
    {
        UINT codePage = encoding == Encoding::Ansi ? GetACP() : GetOEMCP();
        // Match upstream Encoding_InitDefaults/GetLegacyACP: choosing ANSI/OEM
        // still offers the legacy code page when Windows' UTF-8 locale is on.
        if (codePage == CP_UTF8)
        {
            const LCTYPE setting = (encoding == Encoding::Ansi ? 0x00000666 : 0x00000999) | LOCALE_RETURN_NUMBER;
            UINT legacy = codePage;
            if (GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, setting, reinterpret_cast<LPWSTR>(&legacy),
                                sizeof(legacy) / sizeof(wchar_t)) &&
                IsValidCodePage(legacy))
            {
                codePage = legacy;
            }
        }
        return codePage;
    }
    if (static_cast<unsigned>(encoding) >= static_cast<unsigned>(Encoding::CodePageBase))
    {
        return static_cast<unsigned>(encoding) - static_cast<unsigned>(Encoding::CodePageBase);
    }
    return CP_UTF8;
}
Encoding FromCodePage(unsigned page)
{
    if (page == CP_UTF8)
    {
        return Encoding::Utf8;
    }
    if (page == 1200)
    {
        return Encoding::Utf16LEPlain;
    }
    if (page == 1201)
    {
        return Encoding::Utf16BEPlain;
    }
    if (!IsValidCodePage(page))
    {
        Fail("This encoding is not installed on Windows.");
    }
    return static_cast<Encoding>(static_cast<unsigned>(Encoding::CodePageBase) + page);
}
bool ParseEncodingName(const std::wstring& value, Encoding& encoding)
{
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileIO.cpp.01.inc"
#endif
    auto normalize = [](const std::string& text)
    {
        std::string result;
        for (unsigned char c : text)
        {
            if (isalnum(c))
            {
                result += static_cast<char>(tolower(c));
            }
        }
        return result;
    };
    auto name = normalize(ToUtf8(value));
    if (name == "utf16" || name == "utf16le" || name == "unicode" || name == "ucs2")
    {
        encoding = Encoding::Utf16LEPlain;
        return true;
    }
    if (name == "utf16be" || name == "unicodebe")
    {
        encoding = Encoding::Utf16BEPlain;
        return true;
    }
    if (name == "utf8bom" || name == "utf8sig" || name == "utf8signature")
    {
        encoding = Encoding::Utf8Bom;
        return true;
    }
    struct Alias
    {
        Encoding value;
        const char* names;
    };
    static const Alias aliases[] = {
#include "FileEncodingAliases.inc"
    };
    static const auto index = [&]
    {
        std::unordered_map<std::string, Encoding> result;
        for (const auto& entry : aliases)
        {
            std::string_view names = entry.names;
            while (!names.empty())
            {
                const auto end = names.find(',');
                const auto item = names.substr(0, end);
                if (!item.empty())
                {
                    result.try_emplace(normalize(std::string(item)), entry.value);
                }
                if (end == std::string_view::npos)
                {
                    break;
                }
                names.remove_prefix(end + 1);
            }
        }
        return result;
    }();
    if (auto found = index.find(name); found != index.end())
    {
        encoding = found->second;
        return true;
    }
    if (name.starts_with("cp"))
    {
        name.erase(0, 2);
    }
    else if (name.starts_with("windows"))
    {
        name.erase(0, 7);
    }
    if (!name.empty() && std::all_of(name.begin(), name.end(),
                                     [](unsigned char c)
                                     {
                                         return isdigit(c) != 0;
                                     }))
    {
        unsigned long page = strtoul(name.c_str(), nullptr, 10);
        if (page <= 65535 && IsValidCodePage(page))
        {
            encoding = FromCodePage(page);
            return true;
        }
    }
    return false;
}
Text Decode(std::string_view bytes, Encoding encoding, bool stripBom)
{
    Text result{{}, encoding};
    bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE || encoding == Encoding::Utf16LEPlain ||
                 encoding == Encoding::Utf16BEPlain;
    if (utf16)
    {
        bool le = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain;
        if (stripBom && ((le && bytes.starts_with("\xFF\xFE")) || (!le && bytes.starts_with("\xFE\xFF"))))
        {
            bytes.remove_prefix(2);
        }
        if (bytes.size() % 2)
        {
            Fail("Truncated UTF-16 file.");
        }
        std::wstring wide(bytes.size() / 2, L'\0');
        for (size_t i = 0; i < wide.size(); ++i)
        {
            auto a = static_cast<unsigned char>(bytes[2 * i]), b = static_cast<unsigned char>(bytes[2 * i + 1]);
            wide[i] = static_cast<wchar_t>(le ? a | (b << 8) : (a << 8) | b);
        }
        result.utf8 = ToUtf8(wide);
    }
    else if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
    {
        if (stripBom && bytes.starts_with("\xEF\xBB\xBF"))
        {
            bytes.remove_prefix(3);
        }
        Validate(bytes);
        result.utf8.assign(bytes);
    }
    else if (!bytes.empty())
    {
        auto page = CodePage(encoding);
        const auto& leadTable = BoundLeadTable(page);
        if (leadTable.isAsciiCompatible && simd::IsAscii(bytes))
        {
            result.utf8.assign(bytes);
            return result;
        }
        for (size_t start = 0; start < bytes.size();)
        {
            size_t end = (std::min)(bytes.size(), start + ConversionChunk);
            if (end < bytes.size() && page == CP_UTF7)
            {
                auto plus = bytes.rfind('+', end - 1), minus = bytes.rfind('-', end - 1);
                if (plus != std::string::npos && plus >= start && (minus == std::string::npos || plus > minus))
                {
                    if (plus > start)
                    {
                        end = plus;
                    }
                    else
                    {
                        auto close = bytes.find('-', end);
                        if (close != std::string::npos && close - start < INT_MAX)
                        {
                            end = close + 1;
                        }
                        else
                        {
                            Fail("Oversized UTF-7 shift sequence.");
                        }
                    }
                }
            }
            else if (end < bytes.size() && (leadTable.isGb18030 || leadTable.hasLeadBytes))
            {
                if (!(leadTable.isAsciiCompatible && simd::IsAscii(bytes.substr(start, end - start))))
                {
                    size_t position = start;
                    while (position < end)
                    {
                        const size_t count = leadTable.CharWidth(bytes, position);
                        if (position + count > end)
                        {
                            end = position;
                            break;
                        }
                        position += count;
                    }
                }
            }
            if (end <= start || end - start > INT_MAX)
            {
                Fail("Invalid encoded byte sequence.");
            }
            DWORD flags = (page == CP_UTF7 || page == 42 || page == 50220 || page == 50221 || page == 50222)
                              ? 0
                              : MB_ERR_INVALID_CHARS;
            auto count = static_cast<int>(end - start);
            int length = MultiByteToWideChar(page, flags, bytes.data() + start, count, nullptr, 0);
            if (!length && GetLastError() == ERROR_INVALID_FLAGS)
            {
                flags = 0;
                length = MultiByteToWideChar(page, flags, bytes.data() + start, count, nullptr, 0);
            }
            if (!length && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
            {
                throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
            }
            if (!length)
            {
                Fail("Cannot decode file.");
            }
            std::wstring wide(length, L'\0');
            if (!MultiByteToWideChar(page, flags, bytes.data() + start, count, wide.data(), length))
            {
                Fail("Cannot decode file.");
            }
            result.utf8 += ToUtf8(wide);
            start = end;
        }
    }
    return result;
}
namespace
{
std::string ReadBytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
    {
        Fail("Cannot open file.");
    }
    auto length = in.tellg();
    if (length < 0 || static_cast<unsigned long long>(length) > std::string().max_size())
    {
        Fail("File exceeds available address space.");
    }
    std::string bytes(static_cast<size_t>(length), '\0');
    in.seekg(0);
    if (!bytes.empty() && !in.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
    {
        Fail("Cannot read complete file.");
    }
    return bytes;
}
} // namespace
Text ReadWithEncoding(const std::filesystem::path& path, Encoding encoding)
{
    return Decode(ReadBytes(path), encoding);
}
Text Read(const std::filesystem::path& path)
{
    return Read(path, {});
}
namespace
{
void ValidateEncoding(std::string_view bytes, Encoding encoding)
{
    const bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain ||
                       encoding == Encoding::Utf16BE || encoding == Encoding::Utf16BEPlain;
    if (utf16)
    {
        if (bytes.size() % 2)
        {
            Fail("Truncated UTF-16 file.");
        }
        const bool little = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain;
        auto unit = [&](size_t offset)
        {
            const auto a = static_cast<unsigned char>(bytes[offset]), b = static_cast<unsigned char>(bytes[offset + 1]);
            return little ? a | (b << 8) : (a << 8) | b;
        };
        for (size_t offset = 0; offset < bytes.size(); offset += 2)
        {
            const auto value = unit(offset);
            if (value >= 0xD800 && value <= 0xDBFF)
            {
                if (offset + 3 >= bytes.size() || unit(offset + 2) < 0xDC00 || unit(offset + 2) > 0xDFFF)
                {
                    Fail("Invalid UTF-16 text.");
                }
                offset += 2;
            }
            else if (value >= 0xDC00 && value <= 0xDFFF)
            {
                Fail("Invalid UTF-16 text.");
            }
        }
    }
    else if (!bytes.empty())
    {
        const auto page = CodePage(encoding);
        const auto& leadTable = BoundLeadTable(page);
        if (leadTable.isAsciiCompatible && simd::IsAscii(bytes))
        {
            return;
        }
        DWORD flags =
            page == CP_UTF7 || page == 42 || page == 50220 || page == 50221 || page == 50222 ? 0 : MB_ERR_INVALID_CHARS;
        auto length = MultiByteToWideChar(page, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        if (!length && GetLastError() == ERROR_INVALID_FLAGS)
        {
            length = MultiByteToWideChar(page, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        }
        if (!length && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
        {
            throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
        }
        if (!length)
        {
            Fail("Cannot decode file.");
        }
    }
}
Text DetectUsing(std::string_view bytes, const ReadOptions& options, const std::function<Text(Encoding)>& decode,
                 bool allowUtf16 = true)
{
    std::vector<std::pair<Encoding, std::exception_ptr>> failures;
    const auto attempt = [&](Encoding encoding)
    {
        for (const auto& failure : failures)
        {
            if (failure.first == encoding)
            {
                std::rethrow_exception(failure.second);
            }
        }
        try
        {
            return decode(encoding);
        }
        catch (const std::runtime_error&)
        {
            failures.emplace_back(encoding, std::current_exception());
            throw;
        }
    };
    if (bytes.starts_with("\xEF\xBB\xBF"))
    {
        try
        {
            return attempt(Encoding::Utf8Bom);
        }
        catch (const InvalidByteSequence&)
        {
            return attempt(Latin1);
        }
    }
    if (bytes.starts_with("\xFF\xFE"))
    {
        return attempt(Encoding::Utf16LE);
    }
    if (bytes.starts_with("\xFE\xFF"))
    {
        return attempt(Encoding::Utf16BE);
    }
    if (options.fileVariables)
    {
        auto first = std::string(bytes.substr(0, 512));
        auto region = filevars::Recognized(first) || bytes.size() <= 512
                          ? std::move(first)
                          : std::string(bytes.substr(bytes.size() - 512));
        std::string name;
        int enabled = 1;
        const bool parse = !filevars::Integer(region, "enable-local-variables", enabled) || enabled != 0;
        if (parse)
        {
            for (auto key : {"encoding", "charset", "coding", "fileencoding", "/*!40101 SET NAMES "})
            {
                name = filevars::String(region, key);
                if (!name.empty())
                {
                    break;
                }
            }
        }
        Encoding declared = Encoding::Utf8;
        if (!name.empty() && ParseEncodingName(FromUtf8(name), declared) && declared != Encoding::Utf16LE &&
            declared != Encoding::Utf16BE && declared != Encoding::Utf16LEPlain && declared != Encoding::Utf16BEPlain)
        {
            try
            {
                return attempt(declared);
            }
            catch (const InvalidByteSequence&)
            {
                return attempt(Latin1);
            }
        }
    }

    bool triedUtf8 = false;
    if (allowUtf16 && bytes.size() >= 2 && bytes.size() % 2 == 0)
    {
        const int unicode = simd::DetectUtf16(bytes);
        if (unicode)
        {
            try
            {
                return attempt(unicode == 1 ? Encoding::Utf16LEPlain : Encoding::Utf16BEPlain);
            }
            catch (const std::runtime_error&)
            {
            }
        }
        // NOLINTNEXTLINE(clang-analyzer-deadcode.DeadStores): failed UTF-8 decoding must not be retried.
        triedUtf8 = true;
        try
        {
            return attempt(Encoding::Utf8);
        }
        catch (const std::runtime_error&)
        {
        }
        int unicodeFlags = IS_TEXT_UNICODE_STATISTICS | IS_TEXT_UNICODE_REVERSE_STATISTICS | IS_TEXT_UNICODE_CONTROLS |
                           IS_TEXT_UNICODE_REVERSE_CONTROLS | IS_TEXT_UNICODE_ILLEGAL_CHARS;
        if (options.unicodeDetection)
        {
            IsTextUnicode(bytes.data(), static_cast<int>((std::min)(bytes.size(), size_t(4096))), &unicodeFlags);
        }
        else
        {
            unicodeFlags = 0;
        }
        if (!(unicodeFlags & IS_TEXT_UNICODE_ILLEGAL_CHARS))
        {
            const bool little = (unicodeFlags & (IS_TEXT_UNICODE_STATISTICS | IS_TEXT_UNICODE_CONTROLS)) != 0;
            const bool big =
                (unicodeFlags & (IS_TEXT_UNICODE_REVERSE_STATISTICS | IS_TEXT_UNICODE_REVERSE_CONTROLS)) != 0;
            if (bytes.size() >= 16 && little != big)
            {
                try
                {
                    return attempt(little ? Encoding::Utf16LEPlain : Encoding::Utf16BEPlain);
                }
                catch (const std::runtime_error&)
                {
                } // Invalid UTF-16 falls through to byte-oriented detection.
            }
        }
    }
    if (!triedUtf8)
    {
        try
        {
            return attempt(Encoding::Utf8);
        }
        catch (const std::runtime_error&)
        {
        }
    }
    try
    {
        return attempt(options.fallback);
    }
    catch (const InvalidByteSequence&)
    {
        return attempt(Latin1);
    }
}
} // namespace
Text DetectSample(const std::string& bytes, bool complete, const ReadOptions& options)
{
    return DetectUsing(bytes, options,
                       [&](Encoding encoding)
                       {
                           return Decode(std::string_view(bytes).substr(0, ChunkEnd(bytes, encoding, complete)),
                                         encoding);
                       });
}
namespace
{
struct ReadCancelled final : std::exception
{
    const char* what() const noexcept override
    {
        return "File read cancelled.";
    }
};
Text ValidateOrDecode(std::string_view bytes, Encoding encoding, const ReadOptions& options, bool keepDecoded)
{
    const auto page = CodePage(encoding);
    if (page == CP_UTF7 || page == 50220 || page == 50221 || page == 50222)
    {
        if (options.cancel && options.cancel->load())
        {
            throw ReadCancelled{};
        }
        auto decoded = Decode(bytes, encoding); // Stateful decoders require the complete encoded stream.
        if (options.cancel && options.cancel->load())
        {
            throw ReadCancelled{};
        }
        return keepDecoded ? std::move(decoded) : Text{{}, encoding};
    }
    Text result{{}, encoding};
    const bool utf8 = encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom;
    const bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE ||
                       encoding == Encoding::Utf16LEPlain || encoding == Encoding::Utf16BEPlain;
    for (size_t offset = 0; offset < bytes.size();)
    {
        if (options.cancel && options.cancel->load())
        {
            throw ReadCancelled{};
        }
        auto chunk = bytes.substr(offset, ConversionChunk + SampleLookahead);
        auto count = ChunkEnd(chunk, encoding, offset + chunk.size() == bytes.size());
        if (!count)
        {
            throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
        }
        auto text = chunk.substr(0, count);
        if (utf8)
        {
            if (!offset && text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            Validate(text);
        }
        else
        {
            auto decoded = Decode(text, encoding, offset == 0);
            if (keepDecoded)
            {
                if (!offset && count < bytes.size())
                {
                    result.utf8.reserve(utf16 ? bytes.size() / 2 : bytes.size());
                }
                result.utf8 += decoded.utf8;
            }
        }
        offset += count;
    }
    return result;
}
} // namespace
Encoding DetectEncoding(std::string_view bytes, const ReadOptions& options)
{
    return DetectUsing(bytes, options,
                       [&](Encoding encoding)
                       {
                           return ValidateOrDecode(bytes, encoding, options, false);
                       })
        .encoding;
}
Text DecodeMapped(std::string_view bytes, const ReadOptions& options)
{
    try
    {
        auto result = DetectUsing(bytes, options,
                                  [&](Encoding encoding)
                                  {
                                      return ValidateOrDecode(bytes, encoding, options, true);
                                  });
        if (result.encoding == Encoding::Utf8 || result.encoding == Encoding::Utf8Bom)
        {
            auto text = bytes;
            if (text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            result.utf8.reserve(text.size());
            constexpr size_t CopyChunk = 4 * 1024 * 1024;
            for (size_t offset = 0; offset < text.size(); offset += CopyChunk)
            {
                if (options.cancel && options.cancel->load())
                {
                    throw ReadCancelled{};
                }
                result.utf8.append(text.substr(offset, CopyChunk));
            }
        }
        if (options.cancel && options.cancel->load())
        {
            throw ReadCancelled{};
        }
        return result;
    }
    catch (const ReadCancelled&)
    {
        Fail("File read cancelled.");
    }
}
Text Read(const std::filesystem::path& path, const ReadOptions& options)
{
    return DetectSample(ReadBytes(path), true, options);
}
namespace
{
class MappedInput
{
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
    std::unique_ptr<testing::BufferedPipeline> pipeline;
#endif
    ReadStats* stats;
    HANDLE file = INVALID_HANDLE_VALUE, mapping = nullptr;
    const char* view = nullptr;
    unsigned long long begin = 0;
    size_t mapped = 0;
    struct FallbackPosition
    {
        std::mutex mutex;
        unsigned long long offset = 0;
    };
    std::string readBuffer;
    unsigned long long bufferBegin = 0;
    bool bufferValid = false;
    DWORD granularity = 65536;
    std::shared_ptr<FallbackPosition> fallbackState = std::make_shared<FallbackPosition>();
    DWORD sharing = FILE_SHARE_READ;
    bool privateFallback = true;

    void EnsurePrivateFallback()
    {
        if (privateFallback)
        {
            return;
        }
        privateFallback = true;
        const auto reader = ReOpenFile(file, GENERIC_READ, sharing, FILE_FLAG_SEQUENTIAL_SCAN);
        if (reader != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
            file = reader;
            fallbackState = std::make_shared<FallbackPosition>();
        }
    }

    void ReadExact(char* destination, size_t count, unsigned long long offset)
    {
        if (fallbackState->offset != offset)
        {
            LARGE_INTEGER position{};
            position.QuadPart = offset;
            if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
            {
                fallbackState->offset = (std::numeric_limits<unsigned long long>::max)();
                Fail("Cannot seek file.");
            }
            fallbackState->offset = offset;
        }
        DWORD read = 0;
        if (!ReadFile(file, destination, static_cast<DWORD>(count), &read, nullptr) || read != count)
        {
            fallbackState->offset = (std::numeric_limits<unsigned long long>::max)();
            Fail("Cannot read complete file.");
        }
        fallbackState->offset += read;
    }

  public:
    unsigned long long size = 0;
    HANDLE Handle() const noexcept
    {
        return file;
    }
    struct StatsScope
    {
        ReadStats*& target;
        ReadStats* previous;
        StatsScope(MappedInput& owner, ReadStats* replacement) : target(owner.stats), previous(owner.stats)
        {
            if (replacement)
            {
                target = replacement;
            }
        }
        ~StatsScope()
        {
            target = previous;
        }
    };
    explicit MappedInput(const std::filesystem::path& path, ReadStats* trace = nullptr,
                         ReadBackend backend = ReadBackend::Mapped, bool shareDelete = false,
                         bool deleteOnClose = false)
        : stats(trace)
    {
        ReadTimer timer(stats ? &stats->mappingMs : nullptr);
        sharing |= shareDelete ? FILE_SHARE_DELETE : 0;
        file = CreateFileW(path.c_str(), GENERIC_READ | (deleteOnClose ? DELETE : 0), sharing, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN | (deleteOnClose ? FILE_FLAG_DELETE_ON_CLOSE : 0), nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            Fail("Cannot open file.");
        }
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file, &length) || length.QuadPart < 0)
        {
            CloseHandle(file);
            Fail("Cannot read file size.");
        }
        size = static_cast<unsigned long long>(length.QuadPart);
        if (size && backend == ReadBackend::Mapped
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileIO.cpp.02.inc"
#endif
        )
            mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        granularity = info.dwAllocationGranularity;
    }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
    void Prefetch(unsigned long long offset)
    {
        ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
        if (pipeline && offset < size)
        {
            pipeline->Prefetch(offset,
                               static_cast<size_t>((std::min)(size - offset, 16ULL * 1024 * 1024 + SampleLookahead)));
        }
    }
    void ResetPipeline()
    {
        ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
        if (pipeline)
        {
            pipeline->Reset();
        }
    }
    void EnablePipeline()
    {
        ReadTimer timer(stats ? &stats->mappingMs : nullptr);
        if (!mapping && testing::bufferedPipeline)
        {
            pipeline = std::make_unique<testing::BufferedPipeline>(file, testing::bufferedPipeline == 2);
        }
    }
#endif
    // Duplicate existing objects; only buffered fallback needs a private file position.
    MappedInput(const MappedInput& source, int)
        : stats(nullptr), granularity(source.granularity), fallbackState(source.fallbackState), sharing(source.sharing),
          privateFallback(false), size(source.size)
    {
        const auto process = GetCurrentProcess();
        if (!DuplicateHandle(process, source.file, process, &file, 0, FALSE, DUPLICATE_SAME_ACCESS))
        {
            Fail("Cannot duplicate source file handle.");
        }
        if (source.mapping &&
            !DuplicateHandle(process, source.mapping, process, &mapping, 0, FALSE, DUPLICATE_SAME_ACCESS))
        {
            CloseHandle(file);
            file = INVALID_HANDLE_VALUE;
            Fail("Cannot duplicate source mapping handle.");
        }
    }
    ~MappedInput()
    {
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        pipeline.reset();
#endif
        if (view)
        {
            UnmapViewOfFile(view);
        }
        if (mapping)
        {
            CloseHandle(mapping);
        }
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
    }
    MappedInput(const MappedInput&) = delete;
    MappedInput& operator=(const MappedInput&) = delete;
    bool IsMapped() const noexcept
    {
        return mapping != nullptr;
    }
    // Read small metadata without disturbing the active mapped window or buffered stream cache.
    std::string ReadSideband(unsigned long long offset, size_t count)
    {
        count = static_cast<size_t>((std::min)(size - offset, static_cast<unsigned long long>(count)));
        if (!count)
        {
            return {};
        }
        if (view && offset >= begin && offset + count <= begin + mapped)
        {
            if (stats)
            {
                stats->sourceBytes += count;
            }
            return std::string(view + static_cast<size_t>(offset - begin), count);
        }
        if (bufferValid && offset >= bufferBegin && offset + count <= bufferBegin + readBuffer.size())
        {
            if (stats)
            {
                stats->sourceBytes += count;
            }
            return std::string(readBuffer.data() + static_cast<size_t>(offset - bufferBegin), count);
        }
        if (stats)
        {
            stats->sourceBytes += count;
        }
        ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
        EnsurePrivateFallback();
        std::lock_guard guard(fallbackState->mutex);
        std::string result(count, '\0');
        ReadExact(result.data(), count, offset);
        return result;
    }
    // The view expires on the next call. Consumers must finish synchronously.
    std::string_view View(unsigned long long offset, size_t count)
    {
        count = static_cast<size_t>((std::min)(size - offset, static_cast<unsigned long long>(count)));
        if (!count)
        {
            return {};
        }
        if (stats)
        {
            stats->sourceBytes += count;
        }
        if (mapping)
        {
            if (!view || offset < begin || offset + count > begin + mapped)
            {
                ReadTimer timer(stats ? &stats->mappingMs : nullptr);
                if (stats)
                {
                    ++stats->mappings;
                }
                if (view)
                {
                    UnmapViewOfFile(view);
                }
                view = nullptr;
                begin = offset / granularity * granularity;
                const size_t required = static_cast<size_t>(offset - begin) + count;
                size_t wanted =
                    static_cast<size_t>((std::min)(size - begin, (std::max)(static_cast<unsigned long long>(required),
                                                                            512ULL * 1024 * 1024)));
                while (wanted >= required)
                {
                    view = static_cast<const char*>(MapViewOfFile(
                        mapping, FILE_MAP_READ, static_cast<DWORD>(begin >> 32), static_cast<DWORD>(begin), wanted));
                    if (view)
                    {
                        mapped = wanted;
                        break;
                    }
                    if (wanted == required)
                    {
                        break;
                    }
                    wanted = (std::max)(required, wanted / 2);
                }
            }
            if (view)
            {
                return std::string_view(view + static_cast<size_t>(offset - begin), count);
            }
        }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        if (pipeline)
        {
            ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
            return pipeline->View(offset, count);
        }
#endif
        // Mapping failure degrades to bounded ordinary I/O.
        ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
        EnsurePrivateFallback();
        std::lock_guard guard(fallbackState->mutex);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileIO.cpp.03.inc"
#endif
        const unsigned long long bufferEnd = bufferValid ? bufferBegin + readBuffer.size() : 0;
        if (bufferValid && offset >= bufferBegin && offset + count <= bufferEnd)
        {
            return std::string_view(readBuffer.data() + static_cast<size_t>(offset - bufferBegin), count);
        }
        if (bufferValid && offset >= bufferBegin && offset < bufferEnd && offset + count > bufferEnd)
        {
            const size_t totalNeeded = static_cast<size_t>(offset - bufferBegin) + count;
            if (totalNeeded <= ConversionChunk + SampleLookahead)
            {
                const size_t oldSize = readBuffer.size();
                const size_t missing = static_cast<size_t>(offset + count - bufferEnd);
                bufferValid = false;
                readBuffer.resize(totalNeeded);
                ReadExact(readBuffer.data() + oldSize, missing, bufferEnd);
                bufferValid = true;
                return std::string_view(readBuffer.data() + static_cast<size_t>(offset - bufferBegin), count);
            }
            const size_t keep = static_cast<size_t>(bufferEnd - offset);
            bufferValid = false;
            std::memmove(readBuffer.data(), readBuffer.data() + static_cast<size_t>(offset - bufferBegin), keep);
            bufferBegin = offset;
            readBuffer.resize(count);
            ReadExact(readBuffer.data() + keep, count - keep, bufferEnd);
            bufferValid = true;
            return readBuffer;
        }
        bufferValid = false;
        readBuffer.resize(count);
        ReadExact(readBuffer.data(), count, offset);
        bufferBegin = offset;
        bufferValid = true;
        return readBuffer;
    }
    std::string Read(unsigned long long offset, size_t count)
    {
        auto bytes = View(offset, count);
        ReadTimer timer(stats ? &stats->copyOrReadMs : nullptr);
        return std::string(bytes);
    }
};
size_t ChunkEnd(std::string_view bytes, Encoding encoding, bool last)
{
    if (last)
    {
        return bytes.size();
    }
    size_t end = bytes.size() - SampleLookahead;
    if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
    {
        const size_t boundary = end;
        while (end && boundary - end < 3 && (static_cast<unsigned char>(bytes[end]) & 0xC0) == 0x80)
        {
            --end;
        }
    }
    else if (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE || encoding == Encoding::Utf16LEPlain ||
             encoding == Encoding::Utf16BEPlain)
    {
        end &= ~size_t(1);
        bool le = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain;
        auto a = static_cast<unsigned char>(bytes[end - 2]), b = static_cast<unsigned char>(bytes[end - 1]);
        unsigned c = le ? a | (b << 8) : (a << 8) | b;
        if (c >= 0xD800 && c <= 0xDBFF)
        {
            end -= 2;
        }
    }
    else
    {
        auto page = CodePage(encoding);
        const auto& leadTable = BoundLeadTable(page);
        if (page == CP_UTF7 || page == 50220 || page == 50221 || page == 50222)
        {
            Fail("Streaming load does not support stateful encodings. Use a smaller UTF-8 copy.");
        }
        if ((leadTable.isGb18030 || leadTable.hasLeadBytes) &&
            !(leadTable.isAsciiCompatible && simd::IsAscii(bytes.substr(0, end))))
        {
            size_t pos = 0;
            while (pos < end)
            {
                const size_t length = leadTable.CharWidth(bytes, pos);
                if (pos + length > end)
                {
                    end = pos;
                    break;
                }
                pos += length;
            }
        }
    }
    return end;
}
} // namespace
struct MappedFile::Impl
{
    MappedInput input;
    unsigned long long bytesRead = 0;
    explicit Impl(const std::filesystem::path& path, ReadStats* stats, bool shareDelete, bool deleteOnClose,
                  ReadBackend backend)
        : input(path, stats, backend, shareDelete, deleteOnClose)
    {
    }
    explicit Impl(const Impl& source) : input(source.input, 0)
    {
    }
};
MappedFile::MappedFile(const std::filesystem::path& path, ReadStats* stats, bool shareDelete, bool deleteOnClose,
                       ReadBackend backend)
    : impl(std::make_unique<Impl>(path, stats, shareDelete, deleteOnClose, backend))
{
}
MappedFile::~MappedFile() = default;
MappedFile::MappedFile(const MappedFile& source, int) : impl(std::make_unique<Impl>(*source.impl))
{
}
std::unique_ptr<MappedFile> MappedFile::NewReadSession() const
{
    return std::unique_ptr<MappedFile>(new MappedFile(*this, 0));
}
MappedFile::FileInfo MappedFile::Info() const
{
    BY_HANDLE_FILE_INFORMATION byHandle{};
    if (!GetFileInformationByHandle(impl->input.Handle(), &byHandle))
    {
        Fail("Cannot inspect file information.");
    }
    FileInfo info;
    info.size = impl->input.size;
    info.writeTime = (static_cast<unsigned long long>(byHandle.ftLastWriteTime.dwHighDateTime) << 32) |
                     byHandle.ftLastWriteTime.dwLowDateTime;
    info.attributes = byHandle.dwFileAttributes;
    FILE_ID_INFO fileId{};
    if (GetFileInformationByHandleEx(impl->input.Handle(), FileIdInfo, &fileId, sizeof(fileId)))
    {
        info.volume = fileId.VolumeSerialNumber;
        std::memcpy(&info.low, fileId.FileId.Identifier, 8);
        std::memcpy(&info.high, fileId.FileId.Identifier + 8, 8);
        info.hasFileId = true;
    }
    return info;
}
unsigned long long MappedFile::Size() const
{
    return impl->input.size;
}
unsigned long long MappedFile::BytesRead() const
{
    return impl->bytesRead;
}
std::string MappedFile::Read(unsigned long long offset, size_t count)
{
    if (offset > Size())
    {
        Fail("File offset out of range.");
    }
    auto bytes = impl->input.Read(offset, count);
    impl->bytesRead += bytes.size();
    return bytes;
}
void MappedFile::Visit(unsigned long long offset, size_t count, const std::function<void(std::string_view)>& consume)
{
    if (offset > Size() || count > Size() - offset)
    {
        Fail("Mapped range out of bounds.");
    }
    auto view = impl->input.View(offset, count);
    impl->bytesRead += view.size();
    consume(view);
}
namespace
{
Encoding ReadChunksImpl(MappedInput& input, const ChunkConsumer& consume, const ReadOptions& options,
                        std::optional<Encoding> forced, ReadStats* stats, long long probeStart,
                        const std::function<void()>& rollbackCandidate = {})
{
    std::string_view sampleView;
    size_t validatedSample = 0;
    Encoding encoding = forced.value_or(Encoding::Utf8);
    const bool strictUtf8 = options.fallback == Encoding::Utf8 || options.fallback == Encoding::Utf8Bom;
    bool declared = false;
    if (!forced)
    {
        sampleView = input.View(0, 1024 * 1024 + SampleLookahead);
        if (sampleView.starts_with("\xFF\xFE"))
        {
            encoding = Encoding::Utf16LE;
        }
        else if (sampleView.starts_with("\xFE\xFF"))
        {
            encoding = Encoding::Utf16BE;
        }
        else if (sampleView.starts_with("\xEF\xBB\xBF"))
        {
            encoding = Encoding::Utf8Bom;
        }
        else
        {
            if (options.fileVariables)
            {
                std::string firstAndLast(sampleView.substr(0, 512));
                if (input.size > 512 && !filevars::Recognized(firstAndLast))
                {
                    const auto tail = (std::max)(512ULL, input.size - (std::min)(input.size, 512ULL));
                    const auto available = tail < sampleView.size()
                                               ? (std::min)(size_t(512), sampleView.size() - static_cast<size_t>(tail))
                                               : 0;
                    if (available)
                    {
                        firstAndLast += sampleView.substr(static_cast<size_t>(tail), available);
                    }
                    if (available < 512)
                    {
                        firstAndLast += input.ReadSideband(tail + available, 512 - available);
                    }
                }
                const auto region = filevars::Region(firstAndLast);
                int enabled = 1;
                if (!filevars::Integer(region, "enable-local-variables", enabled) || enabled)
                {
                    for (auto key : {"encoding", "charset", "coding", "fileencoding", "/*!40101 SET NAMES "})
                    {
                        const auto name = filevars::String(region, key);
                        if (!name.empty() && ParseEncodingName(FromUtf8(name), encoding))
                        {
                            declared = encoding != Encoding::Utf16LE && encoding != Encoding::Utf16BE &&
                                       encoding != Encoding::Utf16LEPlain && encoding != Encoding::Utf16BEPlain;
                            if (declared)
                            {
                                break;
                            }
                        }
                    }
                }
            }
            if (!declared)
            {
                auto detection = options;
                detection.fileVariables = false;
                encoding = DetectUsing(sampleView, detection,
                                       [&](Encoding candidate)
                                       {
                                           const auto count =
                                               ChunkEnd(sampleView, candidate, sampleView.size() == input.size);
                                           auto bytes = sampleView.substr(0, count);
                                           if (candidate == Encoding::Utf8 || candidate == Encoding::Utf8Bom)
                                           {
                                               ReadTimer timer(stats ? &stats->validationMs : nullptr);
                                               if (stats)
                                               {
                                                   stats->validationBytes += bytes.size();
                                               }
                                               Validate(bytes);
                                           }
                                           else
                                           {
                                               ValidateEncoding(bytes, candidate);
                                           }
                                           validatedSample = count;
                                           return Text{{}, candidate};
                                       },
                                       input.size % 2 == 0)
                               .encoding;
                if (strictUtf8 && encoding == Latin1)
                {
                    Fail("Invalid UTF-8.");
                }
            }
        }
    }
    unsigned workers = options.validationWorkers;
    if (!workers)
    {
        workers = input.size >= LargeFileThreshold ? (std::min)(4u, work::Concurrency()) : 1;
    }
    if (encoding != Encoding::Utf8 && encoding != Encoding::Utf8Bom)
    {
        workers = 1;
    }
    Utf8Validator validator(workers);
    if (stats)
    {
        stats->probeMs = ReadElapsed(probeStart) - stats->mappingMs - stats->copyOrReadMs - stats->validationMs;
    }
    auto validUtf8 = [&](std::string_view text)
    {
        ReadTimer timer(stats ? &stats->validationMs : nullptr);
        if (stats)
        {
            stats->validationBytes += text.size();
        }
        return validator.Validate(text);
    };
    auto deliver = [&](std::string_view text)
    {
        ReadTimer timer(stats ? &stats->callbackMs : nullptr);
        if (stats)
        {
            stats->deliveredBytes += text.size();
        }
        consume(text);
    };
    bool sampleStillValid = !forced;
    // A sample cannot prove UTF-8 validity. Unless the caller provides a transactional
    // rollback boundary, validate the entire stream before delivering data so late
    // legacy bytes cannot leave a mixed buffer.
    bool validatedUtf8 = false;
    if (!forced && !declared && (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom))
    {
        if (encoding == Encoding::Utf8Bom && validatedSample == 0 && !sampleView.empty())
        {
            const auto count = ChunkEnd(sampleView, encoding, sampleView.size() == input.size);
            auto text = sampleView.substr(0, count);
            if (text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            if (!validUtf8(text))
            {
                Fail("Invalid UTF-8.");
            }
            validatedSample = count;
        }
        validatedUtf8 = !rollbackCandidate;
        if (rollbackCandidate && validatedSample > 0)
        {
            if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            {
                Fail("File read cancelled.");
            }
            auto text = sampleView.substr(0, validatedSample);
            if (encoding == Encoding::Utf8Bom && text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            deliver(text);
            sampleStillValid = false;
        }
        bool fellBack = false;
        for (unsigned long long offset = validatedSample; offset < input.size;)
        {
            if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            {
                Fail("File read cancelled.");
            }
            sampleStillValid = false;
            auto bytes = input.View(offset, ConversionChunk + SampleLookahead);
            auto count = ChunkEnd(bytes, encoding, offset + bytes.size() == input.size);
            if (!count)
            {
                throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
            }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
            input.Prefetch(offset + count);
#endif
            auto text = bytes.substr(0, count);
            if (!offset && text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            if (!validUtf8(text))
            {
                if (encoding == Encoding::Utf8Bom || strictUtf8)
                {
                    Fail("Invalid UTF-8.");
                }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                input.ResetPipeline();
#endif
                if (rollbackCandidate)
                {
                    rollbackCandidate();
                }
                validatedUtf8 = false;
                encoding = options.fallback;
                fellBack = true;
                break;
            }
            if (rollbackCandidate)
            {
                deliver(text);
            }
            offset += count;
        }
        if (rollbackCandidate && !fellBack)
        {
            return encoding;
        }
    }
    const unsigned finalPage = CodePage(encoding);
    bool retryAsLatin1 =
        !forced && !declared && encoding == options.fallback && encoding >= Encoding::Ansi && encoding != Latin1;
    const bool streamingStateful =
        finalPage == CP_UTF7 || finalPage == 50220 || finalPage == 50221 || finalPage == 50222;
    size_t validationStart = 0;
    if (retryAsLatin1 && !rollbackCandidate && sampleStillValid && validatedSample < input.size)
    {
        // Decode one window atomically, or resume validation after the already checked probe.
        sampleStillValid = false;
        validationStart = input.size > ConversionChunk + SampleLookahead ? validatedSample : 0;
    }
    for (unsigned long long offset = validationStart; offset < input.size;)
    {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
        {
            Fail("File read cancelled.");
        }
        std::string_view bytes;
        size_t count = 0;
        if (!offset && sampleStillValid && (!streamingStateful || sampleView.size() == input.size))
        {
            count = ChunkEnd(sampleView, encoding, sampleView.size() == input.size);
            bytes = sampleView.substr(0, count);
            sampleStillValid = false;
        }
        else
        {
            sampleStillValid = false;
            bytes = input.View(offset, ConversionChunk + SampleLookahead);
            count = ChunkEnd(bytes, encoding, offset + bytes.size() == input.size);
            bytes = bytes.substr(0, count);
        }
        if (!count)
        {
            throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
        }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        input.Prefetch(offset + count);
#endif
        if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
        {
            std::string_view text(bytes);
            if (!offset && text.starts_with("\xEF\xBB\xBF"))
            {
                text.remove_prefix(3);
            }
            if (!validatedUtf8 && !validUtf8(text))
            {
                Fail("Invalid UTF-8.");
            }
            deliver(text);
        }
        else
        {
            Text decoded;
            try
            {
                // A non-transactional consumer cannot undo earlier chunks.
                if (retryAsLatin1 && !rollbackCandidate && count < input.size)
                {
                    ReadTimer timer(stats ? &stats->validationMs : nullptr);
                    if (stats)
                    {
                        stats->validationBytes += count;
                    }
                    ValidateEncoding(bytes, encoding);
                    offset += count;
                    if (offset == input.size)
                    {
                        retryAsLatin1 = false;
                        offset = 0;
                    }
                    continue;
                }
                ReadTimer timer(stats ? &stats->decodeMs : nullptr);
                if (stats)
                {
                    stats->decodedBytes += bytes.size();
                }
                decoded = Decode(bytes, encoding, offset == 0);
            }
            catch (const InvalidByteSequence&)
            {
                if (!retryAsLatin1)
                {
                    throw;
                }
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                input.ResetPipeline();
#endif
                if (rollbackCandidate && offset)
                {
                    rollbackCandidate();
                }
                encoding = Latin1;
                retryAsLatin1 = false;
                offset = 0;
                continue;
            }
            deliver(decoded.utf8);
        }
        offset += count;
    }
    return encoding;
}
} // namespace
Encoding ReadChunks(const std::filesystem::path& path, const ChunkConsumer& consume, const ReadOptions& options,
                    std::optional<Encoding> forced, ReadStats* stats, const std::function<void()>& rollbackCandidate)
{
    if (stats)
    {
        *stats = {};
    }
    ReadFaults faults(stats);
    ReadTimer total(stats ? &stats->totalMs : nullptr);
    const auto probeStart = stats ? ReadClock() : 0;
    MappedInput input(path, stats, options.backend);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
    input.EnablePipeline();
#endif
    return ReadChunksImpl(input, consume, options, forced, stats, probeStart, rollbackCandidate);
}
Encoding ReadChunks(MappedFile& file, const ChunkConsumer& consume, const ReadOptions& options,
                    std::optional<Encoding> forced, ReadStats* stats)
{
    if (stats)
    {
        *stats = {};
    }
    ReadFaults faults(stats);
    ReadTimer total(stats ? &stats->totalMs : nullptr);
    const auto probeStart = stats ? ReadClock() : 0;
    MappedInput::StatsScope statsScope(file.impl->input, stats);
    return ReadChunksImpl(file.impl->input, consume, options, forced, stats, probeStart);
}
Text ReadForReload(const std::filesystem::path& path, Encoding current, const ReadOptions& options)
{
    auto bytes = ReadBytes(path);
    if (bytes.empty())
    {
        return Decode(bytes, current);
    }
    if (bytes.starts_with("\xEF\xBB\xBF") || bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF"))
    {
        return DetectSample(bytes, true, options);
    }
    const bool unicode = current == Encoding::Utf16LE || current == Encoding::Utf16BE ||
                         current == Encoding::Utf16LEPlain || current == Encoding::Utf16BEPlain;
    const bool ascii = simd::IsAscii(bytes);
    auto actual = options;
    if (!unicode && current != Encoding::Utf8 && current != Encoding::Utf8Bom)
    {
        actual.fallback = current;
    }
    Text detected;
    try
    {
        detected = DetectSample(bytes, true, actual);
    }
    catch (const std::runtime_error&)
    {
        detected = DetectSample(bytes, true, options);
    }
    if (detected.encoding == Encoding::Utf16LEPlain || detected.encoding == Encoding::Utf16BEPlain)
    {
        return detected;
    }
    if (ascii && !unicode)
    {
        return Decode(bytes, current == Encoding::Utf8Bom ? Encoding::Utf8 : current);
    }
    try
    {
        Validate(bytes);
        return Decode(bytes, Encoding::Utf8);
    }
    catch (const std::runtime_error&)
    {
    }
    if (!unicode && current != Encoding::Utf8 && current != Encoding::Utf8Bom)
    {
        try
        {
            return Decode(bytes, current);
        }
        catch (const std::runtime_error&)
        {
        }
    }
    return detected;
}
namespace
{
size_t CountUtf16CodeUnits(std::string_view utf8) noexcept
{
    size_t units = 0;
    const auto* ptr = reinterpret_cast<const unsigned char*>(utf8.data());
    size_t remaining = utf8.size();
    const __m128i contMask = _mm_set1_epi8(static_cast<char>(0xC0));
    const __m128i contValue = _mm_set1_epi8(static_cast<char>(0x80));
    const __m128i fourByteMin = _mm_set1_epi8(static_cast<char>(0xF0));
    while (remaining >= 16)
    {
        const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
        const unsigned cont =
            static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_and_si128(chunk, contMask), contValue)));
        const unsigned nonCont = cont ^ 0xFFFFu;
        const unsigned fourByte =
            static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_max_epu8(chunk, fourByteMin), chunk)));
        units += static_cast<size_t>(std::popcount(nonCont)) + static_cast<size_t>(std::popcount(fourByte));
        ptr += 16;
        remaining -= 16;
    }
    for (size_t i = 0; i < remaining; ++i)
    {
        const unsigned char b = ptr[i];
        if ((b & 0xC0) != 0x80)
        {
            ++units;
        }
        if (b >= 0xF0)
        {
            ++units;
        }
    }
    return units;
}
std::string EncodeFullBuffer(std::string_view utf8, Encoding encoding, bool allowLoss)
{
    std::string bytes;
    if (encoding == Encoding::Utf8Bom)
    {
        bytes = "\xEF\xBB\xBF";
    }
    bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE || encoding == Encoding::Utf16LEPlain ||
                 encoding == Encoding::Utf16BEPlain;
    if (utf16)
    {
        bool le = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain;
        if (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE)
        {
            bytes = le ? "\xFF\xFE" : "\xFE\xFF";
        }
        const auto wide = FromUtf8(std::string(utf8));
        const auto prefix = bytes.size();
        bytes.resize(prefix + wide.size() * 2);
        for (size_t i = 0; i < wide.size(); ++i)
        {
            const auto c = wide[i];
            bytes[prefix + i * 2] = static_cast<char>(le ? c & 255 : c >> 8);
            bytes[prefix + i * 2 + 1] = static_cast<char>(le ? c >> 8 : c & 255);
        }
    }
    else if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
    {
        bytes += utf8;
    }
    else
    {
        auto wide = FromUtf8(std::string(utf8));
        if (wide.empty())
        {
            return {};
        }
        auto page = CodePage(encoding);
        for (size_t start = 0; start < wide.size();)
        {
            auto end = (std::min)(wide.size(), start + ConversionChunk);
            if (end < wide.size() && wide[end - 1] >= 0xD800 && wide[end - 1] <= 0xDBFF)
            {
                --end;
            }
            BOOL usedDefault = FALSE;
            const bool noBestFit = page != CP_UTF8 && page != CodePageGb18030 && !IsStatefulCodePage(page);
            DWORD flags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : noBestFit ? WC_NO_BEST_FIT_CHARS : 0;
            auto* used = noBestFit ? &usedDefault : nullptr;
            auto count = static_cast<int>(end - start);
            int length = WideCharToMultiByte(page, flags, wide.data() + start, count, nullptr, 0, nullptr, used);
            if (!length && GetLastError() == ERROR_INVALID_FLAGS)
            {
                flags = 0;
                length = WideCharToMultiByte(page, flags, wide.data() + start, count, nullptr, 0, nullptr, used);
            }
            if (!length || (!allowLoss && usedDefault))
            {
                Fail("Selected encoding cannot represent every character; original retained.");
            }
            auto offset = bytes.size();
            bytes.resize(offset + length);
            if (!WideCharToMultiByte(page, flags, wide.data() + start, count, bytes.data() + offset, length, nullptr,
                                     used) ||
                (!allowLoss && usedDefault))
            {
                Fail("Encoding conversion failed; original retained.");
            }
            start = end;
        }
        if (!allowLoss && Decode(bytes, encoding).utf8 != utf8)
        {
            Fail("Encoding conversion would lose information; original retained.");
        }
    }
    return bytes;
}
std::string EncodeImpl(const Text& text, bool allowLoss)
{
    Validate(text.utf8);
    if (!allowLoss && text.encoding != Encoding::Utf8 && text.encoding != Encoding::Utf8Bom &&
        !IsStatefulCodePage(CodePage(text.encoding)))
    {
        std::string bytes;
        const bool utf16 = text.encoding == Encoding::Utf16LE || text.encoding == Encoding::Utf16BE ||
                           text.encoding == Encoding::Utf16LEPlain || text.encoding == Encoding::Utf16BEPlain;
        bytes.reserve(utf16 ? text.utf8.size() * 2 + 2 : text.utf8.size());
        EncodeChunks(std::string_view(text.utf8), text.encoding,
                     [&](std::string_view chunk)
                     {
                         bytes.append(chunk);
                     });
        return bytes;
    }
    return EncodeFullBuffer(text.utf8, text.encoding, allowLoss);
}
} // namespace
std::string Encode(const Text& text)
{
    return EncodeImpl(text, false);
}
size_t EncodedByteLength(std::string_view utf8, Encoding encoding, bool includeBom)
{
    Validate(utf8);
    if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
    {
        const size_t bom = (includeBom && encoding == Encoding::Utf8Bom) ? 3 : 0;
        if (utf8.size() > (std::numeric_limits<size_t>::max)() - bom)
        {
            Fail("Encoded length exceeds address space.");
        }
        return bom + utf8.size();
    }
    const bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE ||
                       encoding == Encoding::Utf16LEPlain || encoding == Encoding::Utf16BEPlain;
    if (utf16)
    {
        const size_t bom = (includeBom && (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE)) ? 2 : 0;
        const size_t units = CountUtf16CodeUnits(utf8);
        if (units > ((std::numeric_limits<size_t>::max)() - bom) / 2)
        {
            Fail("Encoded length exceeds address space.");
        }
        return bom + units * 2;
    }
    if (utf8.empty())
    {
        return 0;
    }
    const unsigned page = CodePage(encoding);
    if (page == CP_UTF8)
    {
        return utf8.size();
    }
    // Stateful encodings cannot be summed independently across arbitrary substrings.
    if (IsStatefulCodePage(page))
    {
        return EncodeImpl({std::string(utf8), encoding}, false).size();
    }

    constexpr size_t StackChunk = 2048;
    wchar_t wideBuf[StackChunk];
    char encodedBuf[StackChunk * 4];
    wchar_t roundTripBuf[StackChunk];
    const bool unicodePage = page == CP_UTF8 || page == CP_UTF7 || page == 54936;
    const DWORD wideToMbFlags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : unicodePage ? 0 : WC_NO_BEST_FIT_CHARS;
    const DWORD mbToWideFlags =
        (page == CP_UTF7 || page == 42 || page == 50220 || page == 50221 || page == 50222) ? 0 : MB_ERR_INVALID_CHARS;
    size_t totalBytes = 0;
    for (size_t offset = 0; offset < utf8.size();)
    {
        size_t end = (std::min)(utf8.size(), offset + StackChunk);
        if (end < utf8.size())
        {
            while (end > offset && (static_cast<unsigned char>(utf8[end]) & 0xC0) == 0x80)
            {
                --end;
            }
        }
        const int utf8Len = static_cast<int>(end - offset);
        const int wideLen =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data() + offset, utf8Len, wideBuf, StackChunk);
        if (!wideLen)
        {
            Fail("Invalid UTF-8.");
        }

        BOOL usedDefault = FALSE;
        auto* used = unicodePage ? nullptr : &usedDefault;
        DWORD flags = wideToMbFlags;
        int encodedLen =
            WideCharToMultiByte(page, flags, wideBuf, wideLen, encodedBuf, sizeof(encodedBuf), nullptr, used);
        if (!encodedLen && GetLastError() == ERROR_INVALID_FLAGS)
        {
            flags = 0;
            usedDefault = FALSE;
            encodedLen =
                WideCharToMultiByte(page, flags, wideBuf, wideLen, encodedBuf, sizeof(encodedBuf), nullptr, used);
        }
        if (!encodedLen)
        {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
            {
                const size_t tailBytes = EncodeImpl({std::string(utf8.substr(offset)), encoding}, false).size();
                if (tailBytes > (std::numeric_limits<size_t>::max)() - totalBytes)
                {
                    Fail("Encoded length exceeds address space.");
                }
                return totalBytes + tailBytes;
            }
            Fail("Selected encoding cannot represent every character; original retained.");
        }
        if (usedDefault)
        {
            Fail("Selected encoding cannot represent every character; original retained.");
        }

        DWORD rtFlags = mbToWideFlags;
        int rtWideLen = MultiByteToWideChar(page, rtFlags, encodedBuf, encodedLen, roundTripBuf, StackChunk);
        if (!rtWideLen && GetLastError() == ERROR_INVALID_FLAGS)
        {
            rtFlags = 0;
            rtWideLen = MultiByteToWideChar(page, rtFlags, encodedBuf, encodedLen, roundTripBuf, StackChunk);
        }
        if (!rtWideLen && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
        {
            throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
        }
        if (!rtWideLen && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
        {
            Fail("Encoding conversion would lose information; original retained.");
        }
        if (!rtWideLen)
        {
            Fail("Cannot decode file.");
        }
        if (rtWideLen != wideLen ||
            std::memcmp(roundTripBuf, wideBuf, static_cast<size_t>(wideLen) * sizeof(wchar_t)) != 0)
        {
            Fail("Encoding conversion would lose information; original retained.");
        }

        if (static_cast<size_t>(encodedLen) > (std::numeric_limits<size_t>::max)() - totalBytes)
        {
            Fail("Encoded length exceeds address space.");
        }
        totalBytes += static_cast<size_t>(encodedLen);
        offset = end;
    }
    return totalBytes;
}
std::string EncodeLossy(const Text& text)
{
    return EncodeImpl(text, true);
}
void EncodeChunks(const Text& text, const ChunkConsumer& consume)
{
    EncodeChunks(std::string_view(text.utf8), text.encoding, consume);
}
void EncodeChunks(std::string_view utf8, Encoding encoding, const ChunkConsumer& consume)
{
    if (encoding == Encoding::Utf8 || encoding == Encoding::Utf8Bom)
    {
        Validate(utf8);
        if (encoding == Encoding::Utf8Bom)
        {
            consume("\xEF\xBB\xBF");
        }
        consume(utf8);
        return;
    }
    const bool utf16 = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE ||
                       encoding == Encoding::Utf16LEPlain || encoding == Encoding::Utf16BEPlain;
    if (utf16)
    {
        Validate(utf8);
        const bool le = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16LEPlain;
        if (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE)
        {
            consume(le ? "\xFF\xFE" : "\xFE\xFF");
        }
        if (utf8.empty())
        {
            return;
        }
        constexpr size_t SmallChunk = 4096;
        constexpr size_t LargeChunk = 32768;
        wchar_t stackWide[SmallChunk];
        std::vector<wchar_t> heapWide;
        wchar_t* wideBuf = stackWide;
        size_t chunkBytes = SmallChunk;
        if (utf8.size() > SmallChunk)
        {
            chunkBytes = (std::min)(utf8.size(), LargeChunk);
            heapWide.resize(chunkBytes);
            wideBuf = heapWide.data();
        }
        for (size_t offset = 0; offset < utf8.size();)
        {
            size_t end = (std::min)(utf8.size(), offset + chunkBytes);
            if (end < utf8.size())
            {
                while (end > offset && (static_cast<unsigned char>(utf8[end]) & 0xC0) == 0x80)
                {
                    --end;
                }
            }
            const int utf8Len = static_cast<int>(end - offset);
            const int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data() + offset, utf8Len,
                                                    wideBuf, static_cast<int>(chunkBytes));
            if (!wideLen)
            {
                Fail("Invalid UTF-8.");
            }
            if (!le)
            {
                auto* words = reinterpret_cast<uint16_t*>(wideBuf);
                size_t i = 0;
                const size_t totalWords = static_cast<size_t>(wideLen);
                for (; i + 8 <= totalWords; i += 8)
                {
                    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(words + i));
                    const __m128i swapped = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(words + i), swapped);
                }
                for (; i < totalWords; ++i)
                {
                    words[i] = static_cast<uint16_t>((words[i] >> 8) | (words[i] << 8));
                }
            }
            consume(std::string_view(reinterpret_cast<const char*>(wideBuf), static_cast<size_t>(wideLen) * 2));
            offset = end;
        }
        return;
    }
    Validate(utf8);
    if (utf8.empty())
    {
        consume(std::string_view{});
        return;
    }
    const unsigned page = CodePage(encoding);
    if (page == CP_UTF8)
    {
        consume(utf8);
        return;
    }
    if (IsStatefulCodePage(page))
    {
        const auto bytes = EncodeFullBuffer(utf8, encoding, false);
        consume(bytes);
        return;
    }
    const auto& leadTable = BoundLeadTable(page);
    if (leadTable.isAsciiCompatible && simd::IsAscii(utf8))
    {
        consume(utf8);
        return;
    }
    constexpr size_t SmallChunk = 2048;
    constexpr size_t LargeChunk = 32768;
    wchar_t stackWide[SmallChunk];
    char stackEncoded[SmallChunk * 4];
    wchar_t stackRoundTrip[SmallChunk];
    std::vector<wchar_t> heapWide;
    std::vector<char> heapEncoded;
    std::vector<wchar_t> heapRoundTrip;
    wchar_t* wideBuf = stackWide;
    char* encodedBuf = stackEncoded;
    wchar_t* roundTripBuf = stackRoundTrip;
    size_t chunkBytes = SmallChunk;
    if (utf8.size() > SmallChunk)
    {
        chunkBytes = (std::min)(utf8.size(), LargeChunk);
        heapWide.resize(chunkBytes);
        heapEncoded.resize(chunkBytes * 4);
        heapRoundTrip.resize(chunkBytes);
        wideBuf = heapWide.data();
        encodedBuf = heapEncoded.data();
        roundTripBuf = heapRoundTrip.data();
    }
    const size_t encodedCap = chunkBytes * 4;
    const bool unicodePage = page == CP_UTF8 || page == CP_UTF7 || page == CodePageGb18030;
    const DWORD wideToMbFlags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : unicodePage ? 0 : WC_NO_BEST_FIT_CHARS;
    const DWORD mbToWideFlags =
        (page == CP_UTF7 || page == 42 || page == 50220 || page == 50221 || page == 50222) ? 0 : MB_ERR_INVALID_CHARS;
    for (size_t offset = 0; offset < utf8.size();)
    {
        size_t end = (std::min)(utf8.size(), offset + chunkBytes);
        if (end < utf8.size())
        {
            while (end > offset && (static_cast<unsigned char>(utf8[end]) & 0xC0) == 0x80)
            {
                --end;
            }
        }
        const std::string_view chunk = utf8.substr(offset, end - offset);
        if (leadTable.isAsciiCompatible && simd::IsAscii(chunk))
        {
            consume(chunk);
            offset = end;
            continue;
        }
        const int utf8Len = static_cast<int>(chunk.size());
        const int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, chunk.data(), utf8Len, wideBuf,
                                                static_cast<int>(chunkBytes));
        if (!wideLen)
        {
            Fail("Invalid UTF-8.");
        }

        BOOL usedDefault = FALSE;
        auto* used = unicodePage ? nullptr : &usedDefault;
        DWORD flags = wideToMbFlags;
        int encodedLen =
            WideCharToMultiByte(page, flags, wideBuf, wideLen, encodedBuf, static_cast<int>(encodedCap), nullptr, used);
        if (!encodedLen && GetLastError() == ERROR_INVALID_FLAGS)
        {
            flags = 0;
            usedDefault = FALSE;
            encodedLen = WideCharToMultiByte(page, flags, wideBuf, wideLen, encodedBuf, static_cast<int>(encodedCap),
                                             nullptr, used);
        }
        if (!encodedLen)
        {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
            {
                const auto fallback = EncodeFullBuffer(utf8.substr(offset), encoding, false);
                consume(fallback);
                return;
            }
            Fail("Selected encoding cannot represent every character; original retained.");
        }
        if (usedDefault)
        {
            Fail("Selected encoding cannot represent every character; original retained.");
        }

        DWORD rtFlags = mbToWideFlags;
        int rtWideLen =
            MultiByteToWideChar(page, rtFlags, encodedBuf, encodedLen, roundTripBuf, static_cast<int>(chunkBytes));
        if (!rtWideLen && GetLastError() == ERROR_INVALID_FLAGS)
        {
            rtFlags = 0;
            rtWideLen =
                MultiByteToWideChar(page, rtFlags, encodedBuf, encodedLen, roundTripBuf, static_cast<int>(chunkBytes));
        }
        if (!rtWideLen && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
        {
            throw InvalidByteSequence("Invalid byte sequence for selected encoding.");
        }
        if (!rtWideLen && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
        {
            Fail("Encoding conversion would lose information; original retained.");
        }
        if (!rtWideLen)
        {
            Fail("Cannot decode file.");
        }
        if (rtWideLen != wideLen ||
            std::memcmp(roundTripBuf, wideBuf, static_cast<size_t>(wideLen) * sizeof(wchar_t)) != 0)
        {
            Fail("Encoding conversion would lose information; original retained.");
        }

        consume(std::string_view(encodedBuf, static_cast<size_t>(encodedLen)));
        offset = end;
    }
}
namespace
{
void WriteNewSpans(const std::filesystem::path& path, std::string_view first, std::string_view second)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        Fail("Cannot create a new backup file without overwriting existing data.");
    }
    bool ok = true;
    for (auto bytes : {first, second})
    {
        for (size_t offset = 0; ok && offset < bytes.size();)
        {
            DWORD written = 0, count = static_cast<DWORD>((std::min)(ConversionChunk, bytes.size() - offset));
            if (!WriteFile(file, bytes.data() + offset, count, &written, nullptr) || written != count)
            {
                ok = false;
                break;
            }
            offset += written;
        }
    }
    if (ok)
    {
        ok = FlushFileBuffers(file) != FALSE;
    }
    CloseHandle(file);
    if (!ok)
    {
        DeleteFileW(path.c_str());
        Fail("Cannot write complete backup file.");
    }
}
} // namespace
void WriteNew(const std::filesystem::path& path, const Text& text)
{
    const auto bytes = Encode(text);
    WriteNewSpans(path, {}, bytes);
}
void WriteNewUtf8(const std::filesystem::path& path, std::string_view text, std::string_view prefix)
{
    Validate(prefix);
    Validate(text);
    WriteNewSpans(path, prefix, text);
}

namespace
{
bool WriteLinkedFile(const std::filesystem::path& path, const std::function<void(const ChunkConsumer&)>& produce,
                     const std::function<void()>& validate, const std::function<void()>& committed)
{
    const auto stream = path.native().find(L':', path.root_path().native().size());
    HANDLE probe =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, 0, nullptr);
    if (probe == INVALID_HANDLE_VALUE)
    {
        Fail("Cannot inspect destination file identity; original retained.");
    }
    BY_HANDLE_FILE_INFORMATION attributes{};
    bool inspected = GetFileInformationByHandle(probe, &attributes) != FALSE;
    CloseHandle(probe);
    if (!inspected)
    {
        Fail("Cannot inspect destination hard links; original retained.");
    }
    bool linked = attributes.nNumberOfLinks > 1;
    if (!linked && stream == std::wstring::npos)
    {
        return false;
    }
    HANDLE original =
        CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (original == INVALID_HANDLE_VALUE)
    {
        Fail("Cannot exclusively update hard-linked file; original retained.");
    }
    HANDLE rollback = INVALID_HANDLE_VALUE;
    std::filesystem::path backup;
    try
    {
        GetFileInformationByHandle(original, &attributes);
        if (validate)
        {
            validate();
        }
        for (unsigned i = 0; i < 100 && rollback == INVALID_HANDLE_VALUE; ++i)
        {
            backup = stream == std::wstring::npos ? path : std::filesystem::path(path.native().substr(0, stream));
            backup +=
                L".multipad4-rollback-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(i) + L".bak";
            rollback = CreateFileW(backup.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
            if (rollback == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
            {
                break;
            }
        }
        if (rollback == INVALID_HANDLE_VALUE)
        {
            Fail("Cannot create hard-link rollback copy; original retained.");
        }
        std::vector<char> buffer(1024 * 1024);
        LARGE_INTEGER zero{};
        auto copy = [&](HANDLE source, HANDLE destination)
        {
            if (!SetFilePointerEx(source, zero, nullptr, FILE_BEGIN) ||
                !SetFilePointerEx(destination, zero, nullptr, FILE_BEGIN))
            {
                return false;
            }
            for (;;)
            {
                DWORD read = 0, written = 0;
                if (!ReadFile(source, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
                {
                    return false;
                }
                if (!read)
                {
                    break;
                }
                if (!WriteFile(destination, buffer.data(), read, &written, nullptr) || written != read)
                {
                    return false;
                }
            }
            return SetEndOfFile(destination) && FlushFileBuffers(destination);
        };
        if (!copy(original, rollback))
        {
            Fail("Cannot complete hard-link rollback copy; original retained.");
        }
        if (validate)
        {
            validate();
        }
        bool saved = SetFilePointerEx(original, zero, nullptr, FILE_BEGIN) != FALSE;
        std::exception_ptr producerError;
        try
        {
            produce(
                [&](std::string_view bytes)
                {
                    for (size_t offset = 0; saved && offset < bytes.size();)
                    {
                        DWORD written = 0,
                              count = static_cast<DWORD>((std::min)(ConversionChunk, bytes.size() - offset));
                        saved =
                            WriteFile(original, bytes.data() + offset, count, &written, nullptr) && written == count;
                        offset += written;
                    }
                });
        }
        catch (...)
        {
            producerError = std::current_exception();
            saved = false;
        }
        if (saved)
        {
            saved = SetEndOfFile(original) && FlushFileBuffers(original);
        }
        if (!saved)
        {
            bool restored = copy(rollback, original);
            if (restored)
            {
                restored = SetFileTime(original, &attributes.ftCreationTime, &attributes.ftLastAccessTime,
                                       &attributes.ftLastWriteTime) != FALSE;
            }
            CloseHandle(original);
            original = INVALID_HANDLE_VALUE;
            CloseHandle(rollback);
            rollback = INVALID_HANDLE_VALUE;
            if (restored)
            {
                DeleteFileW(backup.c_str());
                if (producerError)
                {
                    std::rethrow_exception(producerError);
                }
                Fail("Hard-linked save failed; original restored from rollback copy.");
            }
            throw std::runtime_error("Save and rollback failed. Recover original bytes from: " +
                                     ToUtf8(backup.wstring()));
        }
        CloseHandle(original);
        original = INVALID_HANDLE_VALUE;
        CloseHandle(rollback);
        rollback = INVALID_HANDLE_VALUE;
        if (committed)
        {
            committed();
        }
        if (!DeleteFileW(backup.c_str()))
        {
            throw std::runtime_error("Hard-linked file saved, but rollback copy could not be removed: " +
                                     ToUtf8(backup.wstring()));
        }
        return true;
    }
    catch (...)
    {
        if (original != INVALID_HANDLE_VALUE)
        {
            CloseHandle(original);
        }
        if (rollback != INVALID_HANDLE_VALUE)
        {
            CloseHandle(rollback);
            DeleteFileW(backup.c_str());
        }
        throw;
    }
}
} // namespace
void WriteAtomic(const std::filesystem::path& path, const Text& text)
{
    WriteAtomicChunks(path,
                      [&](const ChunkConsumer& consume)
                      {
                          EncodeChunks(text, consume);
                      });
}
void WriteAtomicChunks(const std::filesystem::path& path, const std::function<void(const ChunkConsumer&)>& produce,
                       const std::function<void()>& validate, const std::function<void()>& committed)
{
    if (validate)
    {
        validate();
    }
    auto absolute = std::filesystem::absolute(path);
    const DWORD originalAttributes = GetFileAttributesW(absolute.c_str());
    const bool stream = absolute.native().find(L':', absolute.root_path().native().size()) != std::wstring::npos;
    if (originalAttributes != INVALID_FILE_ATTRIBUTES &&
        (originalAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)))
    {
        Fail("Destination is read-only or is a directory; original retained.");
    }
    if (originalAttributes != INVALID_FILE_ATTRIBUTES && WriteLinkedFile(absolute, produce, validate, committed))
    {
        return;
    }

    // CREATE_NEW prevents collisions; the temporary file stays on the same volume.
    std::filesystem::path temporary;
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned i = 0; i < 100 && file == INVALID_HANDLE_VALUE; ++i)
    {
        temporary = absolute;
        if (!stream)
        {
            temporary += L".multipad4-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(i) + L".tmp";
        }
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
        {
            Fail("Cannot create temporary save file.");
        }
    }
    if (file == INVALID_HANDLE_VALUE)
    {
        Fail("Cannot allocate temporary save file.");
    }
    bool ok = true;
    constexpr size_t WriteBatchBytes = 256 * 1024;
    std::string writeBatch;
    auto writeDirect = [&](std::string_view bytes)
    {
        for (size_t offset = 0; offset < bytes.size();)
        {
            DWORD written = 0, count = static_cast<DWORD>((std::min)(ConversionChunk, bytes.size() - offset));
            if (!WriteFile(file, bytes.data() + offset, count, &written, nullptr) || written != count)
            {
                Fail("Cannot write complete file; original retained.");
            }
            offset += written;
        }
    };
    auto flushBatch = [&]
    {
        if (writeBatch.empty())
        {
            return;
        }
        writeDirect(writeBatch);
        writeBatch.clear();
    };
    try
    {
        produce(
            [&](std::string_view bytes)
            {
                if (bytes.empty())
                {
                    return;
                }
                if (bytes.size() >= WriteBatchBytes)
                {
                    flushBatch();
                    writeDirect(bytes);
                    return;
                }
                if (writeBatch.size() + bytes.size() > WriteBatchBytes)
                {
                    flushBatch();
                }
                if (writeBatch.capacity() < WriteBatchBytes)
                {
                    writeBatch.reserve(WriteBatchBytes);
                }
                writeBatch.append(bytes);
            });
        flushBatch();
    }
    catch (...)
    {
        CloseHandle(file);
        DeleteFileW(temporary.c_str());
        throw;
    }
    if (ok)
    {
        ok = FlushFileBuffers(file) != FALSE;
    }
    CloseHandle(file);
    if (!ok)
    {
        DeleteFileW(temporary.c_str());
        Fail("Cannot write complete file; original retained.");
    }
    if (stream)
    {
        if (committed)
        {
            committed();
        }
        return;
    } // A newly created ADS has no previous contents to replace.
    try
    {
        if (validate)
        {
            validate();
        }
    }
    catch (...)
    {
        DeleteFileW(temporary.c_str());
        throw;
    }
    bool exists = GetFileAttributesW(absolute.c_str()) != INVALID_FILE_ATTRIBUTES;
    ok = exists ? ReplaceFileW(absolute.c_str(), temporary.c_str(), nullptr, 0, nullptr, nullptr) != FALSE
                : MoveFileExW(temporary.c_str(), absolute.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok)
    {
        DeleteFileW(temporary.c_str());
        Fail("Cannot replace destination; original retained.");
    }
    if (committed)
    {
        committed();
    }
    if (originalAttributes != INVALID_FILE_ATTRIBUTES)
    {
        // ReplaceFile merges the destination security descriptor and creation
        // metadata; explicitly preserve user-visible DOS attributes too.
        DWORD attributes =
            originalAttributes &
            (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
             FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY);
        if (!attributes)
        {
            attributes = FILE_ATTRIBUTE_NORMAL;
        }
        if (!SetFileAttributesW(absolute.c_str(), attributes))
        {
            Fail("File saved, but its attributes could not be restored.");
        }
    }
}
FileTimes GetTimes(const std::filesystem::path& path)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
    {
        Fail("Cannot read file times.");
    }
    auto value = [](FILETIME t)
    {
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return {value(data.ftCreationTime), value(data.ftLastAccessTime), value(data.ftLastWriteTime)};
}
void SetTimes(const std::filesystem::path& path, const FileTimes& times)
{
    HANDLE file =
        CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        Fail("Cannot open file to update timestamps.");
    }
    auto time = [](unsigned long long v)
    {
        return FILETIME{static_cast<DWORD>(v), static_cast<DWORD>(v >> 32)};
    };
    auto c = time(times.creation), a = time(times.access), w = time(times.write);
    bool ok = SetFileTime(file, &c, &a, &w) != FALSE;
    CloseHandle(file);
    if (!ok)
    {
        Fail("Cannot update file timestamps.");
    }
}
void Touch(const std::filesystem::path& path)
{
    auto times = GetTimes(path);
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    times.write = (static_cast<unsigned long long>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    SetTimes(path, times);
}
const wchar_t* EncodingName(Encoding e)
{
    switch (e)
    {
    case Encoding::Utf8Bom:
        return L"UTF-8 BOM";
    case Encoding::Utf16LE:
        return L"UTF-16 LE";
    case Encoding::Utf16BE:
        return L"UTF-16 BE";
    case Encoding::Utf16LEPlain:
        return L"UTF-16 LE";
    case Encoding::Utf16BEPlain:
        return L"UTF-16 BE";
    case Encoding::Ansi:
        return L"ANSI";
    case Encoding::Oem:
        return L"OEM";
    case Encoding::Utf8:
        return L"UTF-8";
    default:
    {
        thread_local wchar_t label[128];
        CPINFOEXW info{};
        if (GetCPInfoExW(CodePage(e), 0, &info))
        {
            wcsncpy_s(label, info.CodePageName, _TRUNCATE);
            return label;
        }
        return L"Unknown encoding";
    }
    }
}
} // namespace files
