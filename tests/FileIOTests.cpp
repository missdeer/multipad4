#include "FileIO.h"
#include "FileReadBenchmark.h"
#include "SaveEncodingBenchmark.h"
#include "EncodingAliasTests.h"
#include "WinWindow.h"
#include <windows.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
void Require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
int wmain(int argc, wchar_t** argv) {
    if (argc == 3) {
        try {
            if (wcscmp(argv[1], L"--encoding-alias-test") == 0) {RunEncodingAliasTests(argv[2]);return 0;}
            if (wcscmp(argv[1], L"--benchmark-save") == 0) return RunSaveEncodingBenchmark(argv[2]);
            if (wcscmp(argv[1], L"--benchmark-read") == 0) return RunFileReadBenchmark(argv[2]);
            if (wcscmp(argv[1], L"--benchmark-read-paired") == 0) return RunPairedFileReadBenchmark(argv[2]);
        } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    }
    if (argc == 2 && wcscmp(argv[1], L"--benchmark-p2-03") == 0) {
        try { return RunP203EncodeBenchmark(); }
        catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    }
    auto dir = std::filesystem::temp_directory_path() / (L"MultiPad4-tests-" + std::to_wstring(GetCurrentProcessId()));
    try {
        std::filesystem::create_directories(dir);
        RunEncodingAliasTests(dir/L"aliases");
        std::filesystem::remove_all(dir/L"aliases");
        const std::string boundary = std::string(16 * 1024 * 1024 - 1, 'a') + "😀";
        Require(files::ToUtf8(files::FromUtf8(boundary)) == boundary, "Chunk boundary split a Unicode character");
        const std::wstring surrogateBoundary = std::wstring(16 * 1024 * 1024 - 1, L'a') + L"😀";
        Require(files::FromUtf8(files::ToUtf8(surrogateBoundary)) == surrogateBoundary, "Chunk boundary split a surrogate pair");
        auto path = dir / L"中文测试.txt";
        for (const auto raw : {std::string(""), std::string("\xEF\xBB\xBF"), std::string("small ascii"), std::string("a\xFF", 2)}) {
            { std::ofstream out(path, std::ios::binary); out.write(raw.data(), raw.size()); }
            files::ReadStats stats; std::string output; bool failed = false;
            try { files::ReadChunks(path, [&](auto value) { output += value; }, {}, files::Encoding::Utf8, &stats); } catch (const std::runtime_error&) { failed = true; }
            Require(failed == (raw.find('\xFF') != std::string::npos), "Forced UTF8 validation changed");
            Require(stats.sourceBytes == raw.size(), "Forced read still copied a detection probe");
            if (failed) Require(files::DetectSample(raw, true, {false, false, files::Encoding::Utf8}).encoding == files::Latin1, "Sample detection lost invalid UTF8 fallback semantics");
        }
        // More than one conversion block of continuation bytes must fail or fall back, never stall.
        for (const auto& prefix : {std::string(), std::string("\xEF\xBB\xBF"), std::string(1024 * 1024, 'a'),
                                   "\xEF\xBB\xBF" + std::string(1024 * 1024, 'a')}) {
            const auto raw = prefix + std::string(17 * 1024 * 1024, '\x80');
            {
                std::ofstream out(path, std::ios::binary);
                out.write(raw.data(), raw.size());
            }
            for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                for (bool forced : {false, true}) {
                    files::ReadOptions options{false, true, files::Latin1, backend};
                    std::string output;
                    bool rejected = false;
                    size_t callbacks = 0;
                    auto encoding = files::Encoding::Utf8;
                    try {
                        encoding = files::ReadChunks(
                            path,
                            [&](std::string_view chunk) {
                                ++callbacks;
                                output += chunk;
                            },
                            options, forced ? std::optional{files::Encoding::Utf8} : std::nullopt);
                    } catch (const std::runtime_error&) {
                        rejected = true;
                    }
                    if (forced || prefix.starts_with("\xEF\xBB\xBF"))
                        Require(rejected && callbacks == 0, "Invalid UTF-8 continuation run was accepted or delivered");
                    else
                        Require(!rejected && encoding == files::Latin1 && files::Encode({output, encoding}) == raw,
                                "Continuation run fallback changed bytes");
                }
            }
        }
        for (const auto encoding : {files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain}) {
            files::WriteAtomic(path, {"plain UTF16 中文\r\n", encoding}); std::string output;
            Require(files::ReadChunks(path, [&](auto value) { output += value; }) == encoding && output == "plain UTF16 中文\r\n", "UTF16 probe validation changed");
        }
        {
            // A short last vector must not hide the final non-Latin high byte behind the first vector.
            const std::string raw = "A" + std::string(16, '\1') + "B";
            {
                std::ofstream out(path, std::ios::binary);
                out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
            }
            const files::ReadOptions options{false, false, files::Encoding::Utf8};
            const auto actual = files::Read(path, options);
            std::string chunks;
            const auto encoding = files::ReadChunks(path,
                                                    [&](auto value)
                                                    {
                                                        chunks += value;
                                                    },
                                                    options);
            Require(actual.utf8 == raw && chunks == raw && encoding == actual.encoding,
                    "UTF-16 probe ignored a non-Latin byte in a partial vector");
        }
        {
            std::string odd(1024 * 1024 + 9, '\0'); for (size_t i = 0; i < odd.size(); i += 2) odd[i] = 'a';
            { std::ofstream out(path, std::ios::binary); out.write(odd.data(), odd.size()); }
            std::string actual; files::ReadOptions options{false, false, files::Latin1};
            auto expected = files::Read(path, options);
            Require(files::ReadChunks(path, [&](auto value) { actual += value; }, options) == expected.encoding && actual == expected.utf8, "Odd file incorrectly selected UTF16 from an even sample");
        }
        for (bool first : {false, true}) {
            std::string modelines(1024 * 1024 + files::SampleLookahead + 100, 'x');
            if (first) modelines.replace(0, 17, "encoding: windows-1252\n");
            modelines.replace(modelines.size() - 30, 22, "\nencoding: utf-8\n"); modelines.back() = '\xE9';
            { std::ofstream out(path, std::ios::binary); out.write(modelines.data(), modelines.size()); }
            bool rejected = false; std::string actual;
            try { files::ReadChunks(path, [&](auto value) { actual += value; }); } catch (const std::runtime_error&) { rejected = true; }
            Require(rejected != first, "First/last modeline precedence or overlapping probe tail changed");
        }
        {
            std::string invalidBom = "\xEF\xBB\xBF" + std::string(17 * 1024 * 1024, 'a'); invalidBom.back() = '\xFF';
            { std::ofstream out(path, std::ios::binary); out.write(invalidBom.data(), invalidBom.size()); }
            for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                files::ReadOptions options; options.backend = backend;
                size_t delivered = 0; bool rejected = false;
                try { files::ReadChunks(path, [&](auto value) { delivered += value.size(); }, options); } catch (const std::runtime_error&) { rejected = true; }
                Require(rejected && delivered == 0, "Automatic UTF8 BOM delivered bytes before full validation");
            }
        }
        for (const size_t prefix : {0u, 17u * 1024 * 1024})
        {
            const auto invalidAutoUtf8 = std::string(prefix, 'a') + "\xFF";
            { std::ofstream out(path, std::ios::binary); out.write(invalidAutoUtf8.data(), invalidAutoUtf8.size()); }
            for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                files::ReadOptions options{true, true, files::Encoding::Utf8, backend};
                size_t delivered = 0; bool rejected = false;
                try { files::ReadChunks(path, [&](auto value) { delivered += value.size(); }, options); } catch (const std::runtime_error&) { rejected = true; }
                Require(rejected && delivered == 0, "Strict UTF-8 fallback accepted or delivered invalid data");
            }
        }
        {
            const std::string bomPayload = "\xEF\xBB\xBF" + std::string(2 * 1024 * 1024, 'b') + "中文😀";
            { std::ofstream out(path, std::ios::binary); out.write(bomPayload.data(), bomPayload.size()); }
            for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                files::ReadOptions options; options.backend = backend;
                files::ReadStats stats; std::string actual;
                const auto enc = files::ReadChunks(path, [&](std::string_view bytes) { actual += bytes; }, options, {}, &stats);
                Require(enc == files::Encoding::Utf8Bom && actual == bomPayload.substr(3), "UTF-8 BOM streaming changed payload");
                Require(stats.validationBytes == bomPayload.size() - 3 && stats.decodedBytes == 0, "UTF-8 BOM validation repeated");
            }
            const std::string smallSample = "small auto utf8 中文😀";
            { std::ofstream out(path, std::ios::binary); out.write(smallSample.data(), smallSample.size()); }
            for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                files::ReadOptions options; options.backend = backend;
                files::ReadStats stats; std::string actual;
                const auto enc = files::ReadChunks(path, [&](std::string_view bytes) { actual += bytes; }, options, {}, &stats);
                Require(enc == files::Encoding::Utf8 && actual == smallSample, "Small sample ReadChunks mismatch");
                Require(stats.sourceBytes == smallSample.size(), "Small sample ReadChunks re-read file");
            }
            if (IsValidCodePage(CP_UTF7)) {
                const auto utf7 = files::FromCodePage(CP_UTF7);
                const std::string utf7Body = "# encoding: utf-7\n" + std::string(2 * 1024 * 1024, 'z') + "αβγ";
                files::WriteAtomic(path, {utf7Body, utf7});
                std::string actual;
                const auto enc = files::ReadChunks(path, [&](std::string_view bytes) { actual += bytes; });
                Require(enc == utf7 && actual == utf7Body, "Stateful UTF-7 <=16 MiB modeline stream failed");
                const std::string utf7Large = "# encoding: utf-7\n" + std::string(17 * 1024 * 1024, 'z');
                files::WriteAtomic(path, {utf7Large, utf7});
                bool rejected = false;
                try { files::ReadChunks(path, [&](std::string_view) {}); } catch (const std::runtime_error&) { rejected = true; }
                Require(rejected, "Streaming load unexpectedly accepted stateful UTF-7 >16 MiB");
            }
        }
        // Exercise UTF-8 characters across both worker partitions and I/O blocks.
        auto parallelText = std::string(17 * 1024 * 1024 + 37, 'a');
        for (size_t boundary : {size_t(1024 * 1024), size_t(17 * 1024 * 1024 - 1), size_t(4 * 1024 * 1024),
                                size_t(8 * 1024 * 1024), size_t(12 * 1024 * 1024), size_t(16 * 1024 * 1024)})
            parallelText.replace(boundary - 1, 4, "\xF0\x9F\x98\x80");
        files::WriteAtomic(path, {parallelText});
        for (auto backend : {files::ReadBackend::Mapped, files::ReadBackend::Buffered}) {
            for (unsigned workers : {1u, 2u, 4u, 8u}) {
                files::ReadOptions options; options.backend = backend; options.validationWorkers = workers;
                for (bool automatic : {false, true}) {
                    std::string actual; files::ReadStats stats;
                    files::ReadChunks(path, [&](std::string_view bytes) { actual += bytes; }, options,
                        automatic ? std::optional<files::Encoding>{} : files::Encoding::Utf8, &stats);
                    Require(actual == parallelText, "Parallel UTF-8 streaming changed text at a boundary");
                    Require(stats.validationBytes == parallelText.size() && stats.decodedBytes == 0, "UTF-8 validation was repeated or transcoded");
                }
            }
        }
        {
            auto invalid = parallelText;
            invalid.replace(4 * 1024 * 1024 - 1, 4, "\xED\xA0\x80\x80");
            { std::ofstream out(path, std::ios::binary); out.write(invalid.data(), invalid.size()); }
            files::ReadOptions options; options.validationWorkers = 4;
            bool rejected = false; size_t delivered = 0;
            try { files::ReadChunks(path, [&](std::string_view bytes) { delivered += bytes.size(); }, options, files::Encoding::Utf8); }
            catch (const std::runtime_error&) { rejected = true; }
            Require(rejected && delivered == 0, "Parallel validator accepted an invalid UTF-8 surrogate at a worker boundary");
            files::WriteAtomic(path, {parallelText});
            bool consumerFailed = false;
            try { files::ReadChunks(path, [](std::string_view) { throw std::runtime_error("consumer failure"); }, options, files::Encoding::Utf8); }
            catch (const std::runtime_error&) { consumerFailed = true; }
            Require(consumerFailed, "Parallel reader failed to propagate a consumer exception");
        }
        if (IsValidCodePage(932)) {
            const auto shiftJis = files::FromCodePage(932);
            const std::string text = std::string(16 * 1024 * 1024 - 1, 'a') + "日本語";
            const auto bytes = files::Encode({text, shiftJis});
            Require(files::Decode(bytes, shiftJis).utf8 == text, "DBCS character split at conversion boundary");
            const auto probeText = std::string(1024 * 1024 - 1, 'x') + "も\nShift JIS";
            files::WriteAtomic(path, {probeText, shiftJis});
            std::string actual;
            files::ReadStats probeStats;
            const auto append = [&](std::string_view chunk)
            {
                actual += chunk;
            };
            const auto encoding = files::ReadChunks(path, append, {false, false, shiftJis}, {}, &probeStats);
            Require(probeStats.validationBytes == 1024 * 1024, "Single-window fallback revalidated Shift-JIS");
            Require(encoding == shiftJis && actual == probeText, "DBCS character split at encoding probe boundary");
            // The probe can accept Shift-JIS and still encounter an invalid final lead byte.
            {
                std::ofstream out(path, std::ios::binary | std::ios::app);
                out << std::string(16 * 1024 * 1024, 'a') << '\x81';
            }
            actual.clear();
            Require(files::ReadChunks(path, append, {false, false, shiftJis}) == files::Latin1 &&
                        actual == files::ReadWithEncoding(path, files::Latin1).utf8,
                    "A late Shift-JIS error left a partial candidate");
            // A dangling Shift-JIS lead byte also invalidates UTF-8. Cross both the probe and decode boundaries.
            for (const size_t prefix : {0u, 17u * 1024 * 1024})
            {
                const auto raw = std::string(prefix, 'a') + "\x81";
                {
                    std::ofstream out(path, std::ios::binary);
                    out.write(raw.data(), raw.size());
                }
                for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped})
                {
                    for (bool transactional : {false, true})
                    {
                        std::string output;
                        int rollbacks = 0;
                        std::function<void()> reset;
                        if (transactional)
                        {
                            reset = [&]
                            {
                                Require(!output.empty(), "Reset an empty candidate");
                                output.clear();
                                ++rollbacks;
                            };
                        }
                        const auto selected = files::ReadChunks(path,
                                                                [&](std::string_view chunk)
                                                                {
                                                                    output += chunk;
                                                                },
                                                                {false, false, shiftJis, backend}, {}, nullptr, reset);
                        Require(selected == files::Latin1 && output == std::string(prefix, 'a') + "\xC2\x81",
                                "Invalid UTF-8 and Shift-JIS did not fall back losslessly");
                        Require(rollbacks == (transactional && prefix ? 2 : 0),
                                "Unexpected rollback count for UTF-8 and Shift-JIS candidates");
                    }
                }
            }
        }
        {
            files::DbcsLeadTable lut;
            for (unsigned cp : {932u, 936u, 949u, 950u, 54936u, 20932u, 51949u, 1252u, 28591u}) {
                if (!IsValidCodePage(cp)) continue;
                lut.Bind(cp);
                Require(lut.BoundTo(cp), "DbcsLeadTable did not bind codepage");
                for (unsigned b = 0; b < 256; ++b) {
                    const bool expected = IsDBCSLeadByteEx(cp, static_cast<BYTE>(b)) != FALSE;
                    Require((lut.leadBytes[b] != 0) == expected, "DbcsLeadTable mismatch against IsDBCSLeadByteEx");
                }
            }
            if (IsValidCodePage(932) && IsValidCodePage(1252)) {
                lut.Bind(932);
                Require(lut.hasLeadBytes && lut.leadBytes[0x81] == 1, "CP932 lead byte missing");
                lut.Bind(1252);
                Require(!lut.hasLeadBytes && lut.leadBytes[0x81] == 0, "DbcsLeadTable did not invalidate on codepage change");
                lut.Invalidate();
                Require(!lut.BoundTo(1252), "DbcsLeadTable Invalidate kept stale binding");
            }
            if (IsValidCodePage(54936)) {
                const auto gb18030 = files::FromCodePage(54936);
                lut.Bind(54936);
                Require(lut.isGb18030 && lut.CharWidth("\x81\x30\x81\x30", 0) == 4, "GB18030 4-byte width failed");
                Require(lut.CharWidth("\x81\x40", 0) == 2 && lut.CharWidth("\x81", 0) == 2,
                        "GB18030 2-byte/truncated width failed");
                const std::string gbText = std::string(16 * 1024 * 1024 - 1, 'a') + "😀中";
                const auto gbBytes = files::Encode({gbText, gb18030});
                Require(files::Decode(gbBytes, gb18030).utf8 == gbText, "GB18030 4-byte character split at conversion boundary");
                files::WriteAtomic(path, {gbText, gb18030});
                std::string streamedGb;
                Require(files::ReadChunks(path, [&](std::string_view chunk) { streamedGb += chunk; }, {}, gb18030) == gb18030 &&
                        streamedGb == gbText, "GB18030 ReadChunks failed across 16 MiB boundary");
            }
        }
        for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE, files::Encoding::Utf16BE, files::FromCodePage(1252)}) {
            const auto content = std::string(16 * 1024 * 1024 - 1, 'x') + "café\r\n" + "\xEF\xBB\xBF" + "tail";
            // The legacy page cannot represent the embedded U+FEFF.
            auto expected = encoding == files::FromCodePage(1252) ? std::string(16 * 1024 * 1024 - 1, 'x') + "café" : content;
            files::WriteAtomic(path, {expected, encoding});
            std::string actual;
            auto detected = files::ReadChunks(path, [&](std::string_view bytes) { Require(bytes.size() <= 64 * 1024 * 1024, "Unbounded chunk"); actual += bytes; }, {}, encoding);
            Require(actual == expected && detected == encoding, "Mapped streaming conversion changed text");
        }
        {
            std::string actual;
            auto detected = files::ReadChunks(path, [&](std::string_view bytes) { actual += bytes; }, {true, true, files::FromCodePage(1252)});
            Require(detected == files::FromCodePage(1252) && actual.ends_with("café"), "Late non-UTF8 bytes lost during detection");
        }
        files::WriteAtomic(path, {"retained"});
        bool producerFailed = false;
        try { files::WriteAtomicChunks(path, [](const files::ChunkConsumer& consume) { consume("partial"); throw std::runtime_error("injected"); }); } catch (...) { producerFailed = true; }
        Require(producerFailed && files::Read(path).utf8 == "retained", "Streaming failure damaged destination");
        for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
            files::Encoding::Utf16BE, files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain, files::FromCodePage(1252)}) {
            const files::Text input{std::string("a\0café", 7), encoding};
            std::string chunks;
            files::EncodeChunks(input, [&](std::string_view bytes) { chunks += bytes; });
            Require(chunks == files::Encode(input), "Chunk encoder changed encoded bytes");
            Require(files::EncodedByteLength(input.utf8, encoding, true) == chunks.size(), "EncodedByteLength with BOM differed from Encode");
            auto noBomEncoding = encoding == files::Encoding::Utf8Bom ? files::Encoding::Utf8
                                 : encoding == files::Encoding::Utf16LE ? files::Encoding::Utf16LEPlain
                                 : encoding == files::Encoding::Utf16BE ? files::Encoding::Utf16BEPlain
                                                                        : encoding;
            Require(files::EncodedByteLength(input.utf8, encoding, false) == files::Encode({input.utf8, noBomEncoding}).size(),
                    "EncodedByteLength without BOM differed from Encode");
            Require(files::EncodedByteLength("", encoding, true) == files::Encode({"", encoding}).size(),
                    "EncodedByteLength empty with BOM differed");
            Require(files::EncodedByteLength("", encoding, false) == files::Encode({"", noBomEncoding}).size(),
                    "EncodedByteLength empty without BOM differed");
        }
        {
            const std::string surrogateWide = std::string(2047, 'a') + "😀𠮷café";
            for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
                                  files::Encoding::Utf16BE, files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain}) {
                Require(files::EncodedByteLength(surrogateWide, encoding, true) == files::Encode({surrogateWide, encoding}).size(),
                        "EncodedByteLength UTF-16/UTF-8 surrogate boundary differed");
            }
            const auto cp1252 = files::FromCodePage(1252);
            const std::string long1252 = std::string(2047, 'x') + "é" + std::string(2048, 'y') + "€";
            Require(files::EncodedByteLength(long1252, cp1252) == files::Encode({long1252, cp1252}).size(),
                    "EncodedByteLength SBCS chunk boundary differed");
            for (const std::string_view invalid : {std::string_view("\xFF"), std::string_view("\xF0\x9F"), std::string_view("\xED\xA0\x80")}) {
                for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
                                      files::Encoding::Utf16BE, cp1252, files::Latin1}) {
                    bool threw = false;
                    try { (void)files::EncodedByteLength(invalid, encoding); } catch (const files::InvalidByteSequence&) { threw = true; }
                    Require(threw, "EncodedByteLength accepted invalid UTF-8");
                }
            }
            for (const auto& pair : std::vector<std::pair<std::string, files::Encoding>>{
                     {"€", files::Latin1}, {"∞", cp1252}, {"中", cp1252}, {std::string(2050, 'a') + "😀", cp1252}}) {
                bool threw = false;
                try { (void)files::EncodedByteLength(pair.first, pair.second); } catch (const std::runtime_error&) { threw = true; }
                Require(threw, "EncodedByteLength accepted unrepresentable/best-fit SBCS character");
            }
            if (IsValidCodePage(CP_UTF7)) {
                const auto utf7 = files::FromCodePage(CP_UTF7);
                const std::string greek = "αβγ";
                const size_t whole = files::EncodedByteLength(greek, utf7);
                Require(whole == files::Encode({greek, utf7}).size(), "EncodedByteLength UTF-7 differed from Encode");
                const size_t parts = files::EncodedByteLength("α", utf7) + files::EncodedByteLength("β", utf7) +
                                     files::EncodedByteLength("γ", utf7);
                Require(whole != parts, "UTF-7 shift state test did not exercise non-additivity");
                Require(files::EncodedByteLength("a+b", utf7) == 4, "UTF-7 plus sign length differed");
            }
            if (IsValidCodePage(54936)) {
                const auto gb18030 = files::FromCodePage(54936);
                const std::string sampleGb = std::string(2047, 'a') + "中文😀";
                Require(files::EncodedByteLength(sampleGb, gb18030) == files::Encode({sampleGb, gb18030}).size(),
                        "EncodedByteLength GB18030 differed");
            }
        }
        {
            files::Text input{"borrowed UTF-8", files::Encoding::Utf8};
            files::EncodeChunks(input, [&](std::string_view bytes) {
                Require(bytes.data() == input.utf8.data(), "UTF-8 encoding copied the input");
            });
            input.utf8 = "\xF0\x9F";
            size_t delivered = 0;
            bool rejected = false;
            try { files::EncodeChunks(input, [&](std::string_view bytes) { delivered += bytes.size(); }); }
            catch (const std::runtime_error&) { rejected = true; }
            Require(rejected && delivered == 0, "Invalid UTF-8 reached the writer");
        }
        // P2-03 chunked EncodeChunks boundary, round-trip fidelity, stateful encoding, and failed-save protection.
        {
            const auto cp1252 = files::FromCodePage(1252);
            std::string multiBoundary(70000, 'a');
            for (size_t chunkPos : {size_t(4096), size_t(8192), size_t(16384), size_t(32768), size_t(65536)}) {
                multiBoundary.replace(chunkPos - 1, 4, "\xF0\x9F\x98\x80");
                multiBoundary.replace(chunkPos + 7, 3, "\xE4\xB8\xAD");
                multiBoundary.replace(chunkPos + 15, 2, "\xC3\xA9");
                multiBoundary[chunkPos + 23] = '\0';
            }
            for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
                                  files::Encoding::Utf16BE, files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain}) {
                std::string chunked;
                files::EncodeChunks({multiBoundary, encoding}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({multiBoundary, encoding}),
                        "Multi-chunk Unicode EncodeChunks differed from Encode");
                Require(files::Decode(chunked, encoding).utf8 == multiBoundary,
                        "Multi-chunk Unicode EncodeChunks round-trip failed");
            }
            std::string multi1252(70000, 'a');
            for (size_t chunkPos : {size_t(2048), size_t(8192), size_t(16384), size_t(32768), size_t(65536)})
                multi1252.replace(chunkPos - 1, 2, "\xC3\xA9");
            for (auto encoding : {cp1252, files::Latin1}) {
                std::string chunked;
                files::EncodeChunks({multi1252, encoding}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({multi1252, encoding}),
                        "Multi-chunk SBCS EncodeChunks differed from Encode");
                Require(files::Decode(chunked, encoding).utf8 == multi1252,
                        "Multi-chunk SBCS EncodeChunks round-trip failed");
            }
            if (IsValidCodePage(932)) {
                const auto sjis = files::FromCodePage(932);
                std::string multiSjis(70000, 'a');
                for (size_t chunkPos : {size_t(2048), size_t(8192), size_t(16384), size_t(32768), size_t(65536)})
                    multiSjis.replace(chunkPos - 1, 3, "日");
                std::string chunked;
                files::EncodeChunks({multiSjis, sjis}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({multiSjis, sjis}), "Multi-chunk CP932 EncodeChunks differed");
                Require(files::Decode(chunked, sjis).utf8 == multiSjis, "Multi-chunk CP932 round-trip failed");
                files::WriteAtomic(path, {"keep sjis", sjis});
                bool lossySjis = false;
                try { files::WriteAtomic(path, {std::string(40000, 'a') + "\xC2\xA5", sjis}); }
                catch (const std::exception&) { lossySjis = true; }
                Require(lossySjis && files::ReadWithEncoding(path, sjis).utf8 == "keep sjis",
                        "CP932 U+00A5 best-fit loss escaped or damaged original");
            }
            if (IsValidCodePage(files::CodePageGb18030)) {
                const auto gb = files::FromCodePage(files::CodePageGb18030);
                std::string multiGb(70000, 'a');
                for (size_t chunkPos : {size_t(2048), size_t(8192), size_t(16384), size_t(32768), size_t(65536)}) {
                    multiGb.replace(chunkPos - 1, 4, "😀");
                    multiGb.replace(chunkPos + 9, 3, "中");
                }
                std::string chunked;
                files::EncodeChunks({multiGb, gb}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({multiGb, gb}), "Multi-chunk GB18030 EncodeChunks differed");
                Require(files::Decode(chunked, gb).utf8 == multiGb, "Multi-chunk GB18030 round-trip failed");
            }
            // Trailing invalid UTF-8 delivers zero bytes across all encodings.
            const std::string lateBadUtf8 = std::string(70000, 'a') + "\xED\xA0\x80";
            for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
                                  files::Encoding::Utf16BE, cp1252, files::Latin1}) {
                size_t delivered = 0;
                bool threw = false;
                try {
                    files::EncodeChunks({lateBadUtf8, encoding},
                                        [&](std::string_view bytes) { delivered += bytes.size(); });
                } catch (const files::InvalidByteSequence&) { threw = true; }
                Require(threw && delivered == 0, "Late invalid UTF-8 delivered bytes before rejection");
            }
            // Late unrepresentable character in chunked encoding never replaces original file.
            files::WriteAtomic(path, {"retained before late failure"});
            for (const auto& pair : std::vector<std::pair<std::string, files::Encoding>>{
                     {std::string(70000, 'a') + "€", files::Latin1},
                     {std::string(70000, 'a') + "∞", cp1252},
                 }) {
                bool threw = false;
                try {
                    files::WriteAtomicChunks(
                        path, [&](const files::ChunkConsumer& consume) { files::EncodeChunks({pair.first, pair.second}, consume); });
                } catch (const std::runtime_error&) { threw = true; }
                Require(threw && files::Read(path).utf8 == "retained before late failure",
                        "Failed chunked encode replaced or damaged existing file");
            }
            // Stateful encodings retain full-stream handling.
            if (IsValidCodePage(CP_UTF7)) {
                const auto utf7 = files::FromCodePage(CP_UTF7);
                std::string stateful(40000, 'a');
                for (size_t pos = 500; pos < 39500; pos += 5000) stateful.replace(pos, 6, "αβγ");
                std::string chunked;
                files::EncodeChunks({stateful, utf7}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({stateful, utf7}), "Stateful UTF-7 EncodeChunks differed");
                Require(files::Decode(chunked, utf7).utf8 == stateful, "Stateful UTF-7 round-trip failed");
            }
            if (IsValidCodePage(50220)) {
                const auto iso2022 = files::FromCodePage(50220);
                std::string stateful(40000, 'a');
                for (size_t pos = 500; pos < 39500; pos += 5000) stateful.replace(pos, 6, "日本語");
                std::string chunked;
                files::EncodeChunks({stateful, iso2022}, [&](std::string_view bytes) { chunked += bytes; });
                Require(chunked == files::Encode({stateful, iso2022}), "Stateful ISO-2022 EncodeChunks differed");
                Require(files::Decode(chunked, iso2022).utf8 == stateful, "Stateful ISO-2022 round-trip failed");
            }
        }
        const std::string sample = "hello\r\n中文 😀\nlast\r";
        for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE, files::Encoding::Utf16BE}) {
            files::WriteAtomic(path, {sample, encoding});
            auto result = files::Read(path);
            Require(result.utf8 == sample && result.encoding == encoding, "Unicode/encoding/EOL round trip failed");
            files::WriteAtomic(path, {"replacement", encoding});
            Require(files::Read(path).utf8 == "replacement", "Existing-file replacement failed");
            files::WriteAtomic(path, {"", encoding});
            Require(files::Read(path).utf8.empty(), "Empty file failed");
        }
        for (auto bytes : {std::string("\xFF\xFE\x00", 3), std::string("\xFF\xFE\x00\xD8", 4)}) {
            { std::ofstream out(path, std::ios::binary); out.write(bytes.data(), bytes.size()); }
            bool rejected = false; try { files::Read(path); } catch (const std::exception&) { rejected = true; }
            Require(rejected, "Malformed or binary input accepted");
        }
        std::string byteValues;
        for (unsigned value = 0; value <= 255; ++value) byteValues.push_back(static_cast<char>(value));
        for (const auto& prefix : {std::string(), std::string("\xEF\xBB\xBF"), std::string("# coding: utf-8\n")}) {
            const auto bytes = prefix + byteValues;
            { std::ofstream out(path, std::ios::binary); out.write(bytes.data(), bytes.size()); }
            const auto decoded = files::Read(path, {false, true, files::Encoding::Utf8});
            Require(decoded.encoding == files::Latin1 && files::Encode(decoded) == bytes, "Binary fallback changed file bytes");
            Require(files::ReadForReload(path, decoded.encoding).utf8 == decoded.utf8, "Reload changed binary fallback text");
            bool rejected = false;
            try { files::ReadWithEncoding(path, files::Encoding::Utf8); } catch (const files::InvalidByteSequence&) { rejected = true; }
            Require(rejected, "Explicit UTF-8 accepted binary input");
        }
        if (IsValidCodePage(932)) {
            const std::string bytes("x\x00\x82", 3);
            { std::ofstream out(path, std::ios::binary); out.write(bytes.data(), bytes.size()); }
            const auto decoded = files::Read(path, {false, true, files::FromCodePage(932)});
            Require(decoded.encoding == files::Latin1 && files::Encode(decoded) == bytes, "Incomplete legacy byte sequence blocked binary open");
        }
        auto cp1252 = files::FromCodePage(1252);
        Require(files::Decode(files::Encode({"plain ASCII", files::Encoding::Ansi}), files::Encoding::Ansi).utf8 == "plain ASCII", "System ANSI code page round trip failed");
        files::Encoding named;
        Require(files::ParseEncodingName(L"iso-ir-100", named) && named == files::FromCodePage(28591), "Upstream encoding alias missing");
        Require(!files::ParseEncodingName(L"unknown-encoding", named), "Unknown encoding alias accepted");
        const std::string cafe = "caf\xC3\xA9";
        files::WriteAtomic(path, {cafe, cp1252});
        Require(files::ReadWithEncoding(path, cp1252).utf8 == cafe, "Legacy round trip failed");
        bool lossy = false; try { files::WriteAtomic(path, {sample, cp1252}); } catch (const std::exception&) { lossy = true; }
        Require(lossy && files::ReadWithEncoding(path, cp1252).utf8 == cafe, "Lossy encoding changed original");
        auto lossyText=files::Decode(files::EncodeLossy({sample,cp1252}),cp1252);
        Require(lossyText.utf8!=sample && lossyText.utf8.find('?')!=std::string::npos,"Explicit lossy conversion did not produce placeholders");
        files::WriteAtomic(path,{"ASCII",cp1252});Require(files::ReadForReload(path,cp1252).encoding==cp1252,"Reload lost explicit code page for ASCII");
        files::WriteAtomic(path,{"",files::Encoding::Utf16BE});Require(files::ReadForReload(path,files::Encoding::Utf16BE).encoding==files::Encoding::Utf16BE,"Reload lost empty Unicode encoding");
        files::WriteAtomic(path,{"中文 UTF-8",files::Encoding::Utf8Bom});Require(files::ReadForReload(path,cp1252).encoding==files::Encoding::Utf8Bom,"Reload ignored new Unicode BOM");
        for (auto encoding : {files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain}) {
            files::WriteAtomic(path, {sample, encoding});
            Require(files::ReadWithEncoding(path, encoding).utf8 == sample, "UTF16 without BOM failed");
            Require(files::Read(path,{false,true,files::Encoding::Ansi}).encoding==encoding,"Skipping statistical Unicode detection disabled deterministic UTF16 detection");
        }
        files::WriteAtomic(path, {std::string("a\0b", 3)});
        Require(files::Read(path).utf8 == std::string("a\0b", 3), "Embedded NUL round trip failed");
        files::WriteAtomic(path, {"# coding: windows-1252\n" + cafe, cp1252});
        Require(files::Read(path).encoding == cp1252, "File variable encoding detection failed");
        files::WriteAtomic(path, {std::string(1024, ' ') + "\n# Local Variables:\n# coding: windows-1252\n# End:\n" + cafe, cp1252});
        Require(files::Read(path).encoding == cp1252, "Tail file variable encoding detection failed");
        auto times = files::GetTimes(path); files::Touch(path); files::SetTimes(path, times);
        Require(files::GetTimes(path).write == times.write, "Timestamp preservation failed");
        files::WriteAtomic(path, {sample});
        bool newRejected=false;try{files::WriteNew(path,{"must not overwrite"});}catch(const std::exception&){newRejected=true;}
        Require(newRejected && files::Read(path).utf8==sample,"Backup CREATE_NEW overwrote existing data");
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE);
        files::WriteAtomic(path, {sample});
        Require((GetFileAttributesW(path.c_str()) & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE)) == (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE), "Replacement lost DOS attributes");
        HANDLE locked = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(locked != INVALID_HANDLE_VALUE, "Cannot acquire sharing lock for regression");
        bool lockedRejected = false; try { files::WriteAtomic(path, {"lost"}); } catch (const std::exception&) { lockedRejected = true; }
        CloseHandle(locked);
        Require(lockedRejected && files::Read(path).utf8 == sample, "Sharing violation damaged original");
        auto alias=dir/L"hard-link.txt";
        Require(CreateHardLinkW(alias.c_str(),path.c_str(),nullptr)!=FALSE,"Cannot create hard link regression fixture");
        files::WriteAtomic(path,{"hard-linked update"});
        Require(std::filesystem::equivalent(path,alias)&&files::Read(alias).utf8=="hard-linked update","Save replaced hard-linked inode");
        files::WriteAtomic(alias,{sample});
        Require(files::Read(path).utf8==sample,"Hard-linked alias update did not reach original");
        files::WriteAtomic(path,{"short"});
        const auto beforeRollback = files::MappedFile(path).Info();
        const auto failProducer = [](const files::ChunkConsumer& consume)
        {
            consume("part");
            throw std::logic_error("injected linked producer failure");
        };
        bool producerRethrown = false;
        try
        {
            files::WriteAtomicChunks(alias, failProducer);
        }
        catch (const std::logic_error& error)
        {
            producerRethrown = std::string_view(error.what()) == "injected linked producer failure";
        }
        Require(producerRethrown, "Hard-link rollback lost the producer exception");
        const auto afterRollback = files::MappedFile(alias).Info();
        Require(std::filesystem::equivalent(path, alias) && beforeRollback.hasFileId == afterRollback.hasFileId &&
                    beforeRollback.volume == afterRollback.volume && beforeRollback.high == afterRollback.high &&
                    beforeRollback.low == afterRollback.low && beforeRollback.attributes == afterRollback.attributes &&
                    beforeRollback.writeTime == afterRollback.writeTime && files::Read(path).utf8 == "short" &&
                    files::Read(alias).utf8 == "short",
                "Hard-link rollback changed identity, metadata or contents");
        HANDLE rangeLock=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        Require(rangeLock!=INVALID_HANDLE_VALUE,"Cannot open hard-link rollback range fixture");
        UniqueHandle lockOwner(rangeLock);
        OVERLAPPED lockRange{};lockRange.Offset=8;
        Require(LockFileEx(rangeLock,LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&lockRange)!=FALSE,"Cannot acquire shared range lock");
        bool restoredFailure=false;try{files::WriteAtomic(alias,{"long replacement touches locked byte"});}catch(const std::exception& error){restoredFailure=std::string(error.what()).find("original restored")!=std::string::npos;}
        Require(UnlockFileEx(rangeLock, 0, 1, 0, &lockRange) != FALSE, "Cannot unlock write range");
        Require(restoredFailure&&files::Read(path).utf8=="short"&&files::Read(alias).utf8=="short","Hard-link failed write did not restore original bytes");
        // A shared lock on the last byte permits backup and the four-byte write but blocks restoration.
        lockRange.Offset = 4;
        Require(LockFileEx(rangeLock, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &lockRange) != FALSE,
                "Cannot lock rollback destination");
        std::string recovery;
        try
        {
            files::WriteAtomicChunks(alias, failProducer);
        }
        catch (const std::runtime_error& error)
        {
            recovery = error.what();
        }
        Require(UnlockFileEx(rangeLock, 0, 1, 0, &lockRange) != FALSE, "Cannot unlock rollback destination");
        lockOwner.reset();
        constexpr std::string_view prefix = "Save and rollback failed. Recover original bytes from: ";
        Require(recovery.starts_with(prefix), "Producer exception hid the rollback failure");
        const std::filesystem::path backup = files::FromUtf8(recovery.substr(prefix.size()));
        Require(backup.parent_path() == dir && files::Read(backup).utf8 == "short",
                "Rollback failure did not identify a usable backup");
        std::filesystem::remove(backup);
        files::WriteAtomic(path,{sample});
        HANDLE aliasLock=CreateFileW(alias.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        Require(aliasLock!=INVALID_HANDLE_VALUE,"Cannot lock linked file");
        bool aliasRejected=false;try{files::WriteAtomic(path,{"lost"});}catch(const std::exception&){aliasRejected=true;}CloseHandle(aliasLock);
        Require(aliasRejected&&files::Read(alias).utf8==sample,"Locked hard-link save damaged original");
        SetFileAttributesW(alias.c_str(),FILE_ATTRIBUTE_READONLY);
        bool readonlyLinkRejected=false;try{files::WriteAtomic(path,{"lost"});}catch(const std::exception&){readonlyLinkRejected=true;}
        SetFileAttributesW(alias.c_str(),FILE_ATTRIBUTE_NORMAL);
        Require(readonlyLinkRejected&&files::Read(path).utf8==sample,"Read-only hard-link save damaged original");
        Require(DeleteFileW(alias.c_str())!=FALSE,"Cannot remove linked regression fixture");
        auto stream=std::filesystem::path(path.wstring()+L":notes");
        files::WriteAtomic(stream,{"first stream content"});
        Require(files::Read(stream).utf8=="first stream content"&&files::Read(path).utf8==sample,"New ADS save changed default stream");
        files::WriteAtomic(stream,{"replacement"});
        Require(files::Read(stream).utf8=="replacement"&&files::Read(path).utf8==sample,"Existing ADS save changed another stream");
        HANDLE streamLock=CreateFileW(stream.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        Require(streamLock!=INVALID_HANDLE_VALUE,"Cannot lock ADS fixture");
        bool streamRejected=false;try{files::WriteAtomic(stream,{"lost"});}catch(const std::exception&){streamRejected=true;}CloseHandle(streamLock);
        Require(streamRejected&&files::Read(stream).utf8=="replacement"&&files::Read(path).utf8==sample,"Locked ADS save damaged data");
        Require(DeleteFileW(stream.c_str())!=FALSE,"Cannot remove ADS fixture");
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
        bool rejected = false; try { files::WriteAtomic(path, {"lost"}); } catch (const std::exception&) { rejected = true; }
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        Require(rejected && files::Read(path).utf8 == sample, "Failed save did not preserve original");
        Require(std::distance(std::filesystem::directory_iterator(dir), std::filesystem::directory_iterator{}) == 1, "Temporary save file leaked");
        {
            const auto sharedPath = dir / L"shared-fallback-session.txt";
            const std::string sharedData = "0123456789ABCDEFGHIJabcdefghij";
            { std::ofstream out(sharedPath, std::ios::binary); out.write(sharedData.data(), sharedData.size()); }
            files::MappedFile bufferedOwner(sharedPath, nullptr, true, false, files::ReadBackend::Buffered);
            // Delete the file while open so NewReadSession cannot ReOpenFile and retains the shared handle.
            Require(DeleteFileW(sharedPath.c_str()) != FALSE, "Cannot mark shared fallback fixture deleted");
            Require(bufferedOwner.Read(0, 10) == "0123456789", "Buffered owner read wrong prefix");
            auto session = bufferedOwner.NewReadSession();
            Require(session->Read(0, 10) == "0123456789",
                    "Shared fallback NewReadSession skipped seek after owner advanced file pointer");
            Require(bufferedOwner.Read(20, 10) == "abcdefghij", "Buffered owner read wrong tail");
            Require(session->Read(10, 10) == "ABCDEFGHIJ", "Shared fallback session read wrong middle slice");
            Require(bufferedOwner.Read(10, 10) == "ABCDEFGHIJ", "Buffered owner cached/re-read wrong slice");
        }
        std::filesystem::remove_all(dir); std::cout << "All file I/O checks passed\n"; return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n'; std::error_code ec; std::filesystem::remove_all(dir, ec); return 1;
    }
}
