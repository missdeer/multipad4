#include "BufferedPipeline.h"
#include "AsyncBaselineResources.h"
#include <fstream>
#include <iostream>
#include <source_location>
#include <shellapi.h>

namespace {
void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Pipeline correctness failure line " + std::to_string(where.line()));
}
void Check(const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    const auto path = root / L"boundary.txt";
    std::string text(34 * 1024 * 1024, 'a');
    text.replace(16 * 1024 * 1024 - 1, 4, "\xf0\x9f\x98\x80");
    text.replace(32 * 1024 * 1024 - 2, 2, "\r\n");
    for (int mode = 0; mode < 3; ++mode) {
        files::testing::bufferedPipeline = mode;
        for (const auto encoding : {files::Encoding::Utf8, files::Encoding::Utf16LE, files::Encoding::Utf16BE,
                                    files::Latin1, files::FromCodePage(files::CodePageGb18030)}) {
            auto expected = encoding == files::Latin1 ? std::string(text.size(), 'x') : text;
            if (encoding == files::Latin1) expected.replace(16 * 1024 * 1024 - 1, 2, "\xc3\xa9");
            files::WriteAtomic(path, {expected, encoding});
            std::string result;
            bool previousCr = false, splitCrlf = false;
            Require(files::ReadChunks(
                        path,
                        [&](std::string_view part) {
                            splitCrlf |= previousCr && part.starts_with('\n');
                            previousCr = part.ends_with('\r');
                            result += part;
                        },
                        {}, encoding) == encoding);
            Require(result == expected);
            if (encoding == files::Encoding::Utf8) Require(splitCrlf);
        }
        files::WriteAtomic(path, {text, files::Encoding::Utf8});
        if (mode) {
            for (bool allocation : {false, true}) {
                files::testing::failPipelineAllocation = allocation;
                files::testing::shortPipelineRead = !allocation;
                bool rejected = false;
                try {
                    files::ReadChunks(path, [](std::string_view) {}, {}, files::Encoding::Utf8);
                } catch (const std::exception&) {
                    rejected = true;
                }
                Require(rejected);
            }
        }
        std::atomic<bool> cancel{false};
        files::ReadOptions options;
        options.cancel = &cancel;
        bool failed = false;
        try {
            files::ReadChunks(path, [&](std::string_view) { cancel = true; }, options, files::Encoding::Utf8);
        } catch (const std::runtime_error&) {
            failed = true;
        }
        Require(failed);
        failed = false;
        try {
            files::ReadChunks(
                path, [](std::string_view) { throw std::logic_error("consumer"); }, {}, files::Encoding::Utf8);
        } catch (const std::logic_error&) {
            failed = true;
        }
        Require(failed);
        auto late = std::string(34 * 1024 * 1024, 'a');
        late[20 * 1024 * 1024] = '\xe9';
        {
            std::ofstream file(path, std::ios::binary);
            file.write(late.data(), late.size());
            Require(file.good());
        }
        options = {};
        options.fallback = files::Latin1;
        std::string result;
        int rollbacks = 0;
        Require(files::ReadChunks(
                    path, [&](std::string_view part) { result += part; }, options, {}, nullptr,
                    [&] {
                        result.clear();
                        ++rollbacks;
                    }) == files::Latin1);
        Require(rollbacks == 1 && result == files::Decode(late, files::Latin1).utf8);
        // A writer cannot truncate the opened version; replacement cannot change that handle's identity.
        files::MappedFile original(path, nullptr, true, false, files::ReadBackend::Buffered);
        auto writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, 0, nullptr);
        Require(writer == INVALID_HANDLE_VALUE);
        files::WriteAtomic(path, {"replacement", files::Encoding::Utf8});
        Require(original.Read(0, 32) == late.substr(0, 32));
    }
    files::testing::bufferedPipeline = 0;
}
void Fixtures(const std::filesystem::path& root, int mib) {
    std::filesystem::create_directories(root);
    for (int kind = 0; kind < 4; ++kind) {
        const std::string line = kind == 0   ? "ascii pipeline line\r\n"
                                 : kind == 3 ? "caf\xc3\xa9\r\n"
                                             : "caf\xc3\xa9 \xe4\xb8\xad\r\n";
        std::string block;
        for (int i = 0; i < 128; ++i)
            block += line.substr(0, line.size() - 2);
        block += "\r\n";
        std::string text;
        const size_t target = mib ? static_cast<size_t>(mib) * 1024 * 1024 : 4096;
        text.reserve(target + block.size());
        while (text.size() < target)
            text += block;
        files::WriteAtomic(root / (std::to_wstring(kind) + L".txt"), {text, kind < 2    ? files::Encoding::Utf8
                                                                            : kind == 2 ? files::Encoding::Utf16LE
                                                                                        : files::Latin1});
    }
}
void Measure(const std::filesystem::path& root, int mode) {
    files::testing::bufferedPipeline = mode;
    std::cout << "mode,kind,run,total_ms,open_ms,wait_read_ms,probe_ms,validate_ms,decode_ms,consume_ms,first_ms,cpu_"
                 "ms,private_peak,working_peak,source_bytes,faults,cancel_tail_ms,memory_samples,logical_read_bytes,"
                 "logical_read_ops\n";
    for (int kind = 0; kind < 4; ++kind) {
        const auto encoding = kind < 2 ? files::Encoding::Utf8 : kind == 2 ? files::Encoding::Utf16LE : files::Latin1;
        const auto path = root / (std::to_wstring(kind) + L".txt");
        const auto expected = files::ReadWithEncoding(path, encoding).utf8;
        for (int run = -1; run < 1; ++run) {
            std::string result;
            result.reserve(expected.size());
            files::ReadStats stats;
            baseline::MemorySampler memory;
            IO_COUNTERS ioBefore{}, ioAfter{};
            Require(GetProcessIoCounters(GetCurrentProcess(), &ioBefore) != 0);
            const auto before = baseline::ResourceCounter::CpuMilliseconds(GetCurrentProcess());
            const auto start = std::chrono::steady_clock::now();
            double first = -1;
            files::ReadChunks(
                path,
                [&](std::string_view part) {
                    if (first < 0)
                        first =
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                    result += part;
                },
                {}, encoding, &stats);
            Require(GetProcessIoCounters(GetCurrentProcess(), &ioAfter) != 0);
            const auto cpu = baseline::ResourceCounter::CpuMilliseconds(GetCurrentProcess()) - before;
            memory.Stop();
            Require(result == expected);
            std::atomic<bool> cancel{false};
            files::ReadOptions options;
            options.cancel = &cancel;
            auto cancelledAt = std::chrono::steady_clock::time_point{};
            try {
                files::ReadChunks(
                    path,
                    [&](std::string_view) {
                        if (!cancel.exchange(true)) cancelledAt = std::chrono::steady_clock::now();
                    },
                    options, encoding);
            } catch (const std::runtime_error&) {
                Require(cancel.load());
            }
            Require(cancel.load());
            const auto cancelTail =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cancelledAt).count();
            if (run >= 0)
                std::cout << mode << ',' << kind << ',' << run << ',' << stats.totalMs << ',' << stats.mappingMs << ','
                          << stats.copyOrReadMs << ',' << stats.probeMs << ',' << stats.validationMs << ','
                          << stats.decodeMs << ',' << stats.callbackMs << ',' << first << ',' << cpu << ','
                          << memory.privateBytes << ',' << memory.workingSet << ',' << stats.sourceBytes << ','
                          << stats.pageFaults << ',' << cancelTail << ',' << memory.samples << ','
                          << ioAfter.ReadTransferCount - ioBefore.ReadTransferCount << ','
                          << ioAfter.ReadOperationCount - ioBefore.ReadOperationCount << '\n';
        }
    }
}
} // namespace
int main() {
    try {
        int argc = 0;
        std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &argc),
                                                                  LocalFree);
        Require(arguments != nullptr);
        const auto argv = arguments.get();
        Require(argc >= 3);
        const auto root = std::filesystem::path(argv[2]);
        if (std::wstring_view(argv[1]) == L"--check")
            Check(root);
        else if (std::wstring_view(argv[1]) == L"--fixtures") {
            Require(argc == 4);
            Fixtures(root, std::stoi(argv[3]));
        } else {
            Require(argc == 4);
            Measure(root, std::stoi(argv[3]));
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
