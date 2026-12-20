#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
namespace files
{
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileIO.h.01.inc"
#endif
enum class Encoding : unsigned
{
    Utf8,
    Utf8Bom,
    Utf16LE,
    Utf16BE,
    Utf16LEPlain,
    Utf16BEPlain,
    Ansi,
    Oem,
    CodePageBase = 0x10000
};
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileIO.h.02.inc"
#endif
inline constexpr auto Latin1 = static_cast<Encoding>(static_cast<unsigned>(Encoding::CodePageBase) + 28591);
struct InvalidByteSequence : std::runtime_error
{
    using std::runtime_error::runtime_error;
};
struct Text
{
    std::string utf8;
    Encoding encoding = Encoding::Utf8;
};
enum class ReadBackend
{
    Mapped,
    Buffered
};
struct ReadOptions
{
    bool unicodeDetection = true, fileVariables = true;
    Encoding fallback = Encoding::Ansi;
    ReadBackend backend = ReadBackend::Buffered;
    const std::atomic<bool>* cancel = nullptr; // Checked between validation and decode chunks.
    unsigned validationWorkers = 0;            // 0: up to four workers for >=300 MiB, otherwise serial.
};
inline constexpr unsigned long long LargeFileThreshold = 300ULL * 1024 * 1024;
using ChunkConsumer = std::function<void(std::string_view)>;
struct ReadStats;
class MappedFile
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    explicit MappedFile(const MappedFile& source, int);

  public:
    struct FileInfo
    {
        unsigned long long volume = 0, high = 0, low = 0;
        unsigned long long size = 0, writeTime = 0;
        unsigned long attributes = 0;
        bool hasFileId = false;
    };
    explicit MappedFile(const std::filesystem::path& path, ReadStats* stats = nullptr, bool shareDelete = false,
                        bool deleteOnClose = false, ReadBackend backend = ReadBackend::Mapped);
    ~MappedFile();
    // Independent window over the same open file version, including after save.
    std::unique_ptr<MappedFile> NewReadSession() const;
    FileInfo Info() const;
    unsigned long long Size() const;
    unsigned long long BytesRead() const;
    std::string Read(unsigned long long offset, size_t count);
    // Borrowed mapped view; the callback must finish before another access.
    void Visit(unsigned long long offset, size_t count, const std::function<void(std::string_view)>& consume);
    friend Encoding ReadChunks(MappedFile& file, const ChunkConsumer& consume, const ReadOptions& options,
                               std::optional<Encoding> forced, ReadStats* stats);
};
inline constexpr size_t SampleLookahead = 8;
// Incomplete samples include SampleLookahead bytes beyond the probe boundary.
Encoding DetectEncoding(std::string_view bytes, const ReadOptions& options);
Text DecodeMapped(std::string_view bytes, const ReadOptions& options);
Text DetectSample(const std::string& bytes, bool complete, const ReadOptions& options);
// Wall-clock milliseconds. Mapping first-touch faults are charged to the
// operation that accesses the page. pageFaults includes soft faults and callbacks.
struct ReadStats
{
    double mappingMs = 0, copyOrReadMs = 0, probeMs = 0, validationMs = 0, decodeMs = 0, callbackMs = 0, totalMs = 0;
    unsigned long long sourceBytes = 0, validationBytes = 0, decodedBytes = 0, deliveredBytes = 0;
    size_t mappings = 0;
    unsigned long pageFaults = 0;
};
// Synchronous, bounded windows; callback views expire on return.
// Without a BOM, declared or forced encoding, retry invalid UTF-8 with the configured
// legacy encoding, then Latin-1 if that fails. A UTF-8 fallback is strict.
// A transactional caller can avoid prevalidation by providing rollbackCandidate,
// which discards any delivered chunks before each retry.
Encoding ReadChunks(const std::filesystem::path& path, const ChunkConsumer& consume, const ReadOptions& options = {},
                    std::optional<Encoding> forced = {}, ReadStats* stats = nullptr,
                    const std::function<void()>& rollbackCandidate = {});
Encoding ReadChunks(MappedFile& file, const ChunkConsumer& consume, const ReadOptions& options = {},
                    std::optional<Encoding> forced = {}, ReadStats* stats = nullptr);
void WriteAtomicChunks(const std::filesystem::path& path, const std::function<void(const ChunkConsumer&)>& produce,
                       const std::function<void()>& validate = {}, const std::function<void()>& committed = {});
Text Read(const std::filesystem::path& path);
Text Read(const std::filesystem::path& path, const ReadOptions& options);
Text ReadWithEncoding(const std::filesystem::path& path, Encoding encoding);
Text ReadForReload(const std::filesystem::path& path, Encoding current, const ReadOptions& options = {});
Encoding FromCodePage(unsigned codePage);
unsigned CodePage(Encoding encoding);
inline constexpr unsigned CodePageGb18030 = 54936;
inline constexpr bool IsStatefulCodePage(unsigned page) noexcept
{
    return page == 65000 || page == 50220 || page == 50221 || page == 50222 || page == 50225 || page == 50227 ||
           page == 50229 || page == 52936;
}
struct DbcsLeadTable
{
    static constexpr unsigned InvalidCodePage = (std::numeric_limits<unsigned>::max)();
    unsigned codePage = InvalidCodePage;
    unsigned maxCharSize = 1;
    bool isGb18030 = false;
    bool hasLeadBytes = false;
    bool isAsciiCompatible = false;
    std::array<uint8_t, 256> leadBytes{};

    void Invalidate() noexcept;
    void Bind(unsigned page);
    bool BoundTo(unsigned page) const noexcept
    {
        return codePage == page;
    }
    size_t CharWidth(std::string_view bytes, size_t pos) const noexcept
    {
        const auto c = static_cast<unsigned char>(bytes[pos]);
        if (isGb18030 && c >= 0x81 && c <= 0xFE)
        {
            if (pos + 1 == bytes.size())
            {
                return 2;
            }
            const auto next = static_cast<unsigned char>(bytes[pos + 1]);
            return next >= 0x30 && next <= 0x39 ? 4 : 2;
        }
        return leadBytes[c] ? 2 : 1;
    }
};
bool ParseEncodingName(const std::wstring& name, Encoding& encoding);
std::string Encode(const Text& text);
// Measures the encoded byte size of valid UTF-8 text without materializing the output.
// Set includeBom=false to count content bytes only.
size_t EncodedByteLength(std::string_view utf8, Encoding encoding, bool includeBom = true);
// Synchronous: borrowed UTF-8 bytes remain owned by text until consume returns.
void EncodeChunks(const Text& text, const ChunkConsumer& consume);
void EncodeChunks(std::string_view utf8, Encoding encoding, const ChunkConsumer& consume);
std::string EncodeLossy(const Text& text);
Text Decode(std::string_view bytes, Encoding encoding, bool stripBom = true);
struct FileTimes
{
    unsigned long long creation = 0, access = 0, write = 0;
};
FileTimes GetTimes(const std::filesystem::path& path);
void SetTimes(const std::filesystem::path& path, const FileTimes& times);
void Touch(const std::filesystem::path& path);
void WriteAtomic(const std::filesystem::path& path, const Text& text);
void WriteNew(const std::filesystem::path& path, const Text& text);
// Validate both borrowed UTF-8 spans before creating a new file; never overwrite.
void WriteNewUtf8(const std::filesystem::path& path, std::string_view text, std::string_view prefix = {});
std::string ToUtf8(const std::wstring& text);
std::wstring FromUtf8(const std::string& text);
const wchar_t* EncodingName(Encoding encoding);
} // namespace files
