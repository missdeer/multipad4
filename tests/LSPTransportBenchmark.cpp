#include "../plugins/LSPClient/Transport.h"
#include "../src/win32/WinWindow.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <iomanip>
#include <io.h>
#include <iostream>
#include <new>
#include <numeric>
#include <psapi.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> gTrackAllocs{false};
std::atomic<uint64_t> gAllocCount{0};
std::atomic<uint64_t> gAllocBytes{0};

struct AllocStats {
    uint64_t count = 0;
    uint64_t bytes = 0;
};

template <class Fn> AllocStats MeasureAllocs(Fn&& fn) {
    gAllocCount.store(0, std::memory_order_relaxed);
    gAllocBytes.store(0, std::memory_order_relaxed);
    gTrackAllocs.store(true, std::memory_order_seq_cst);
    struct StopTracking
    {
        ~StopTracking()
        {
            gTrackAllocs.store(false, std::memory_order_seq_cst);
        }
    } stop;
    fn();
    return {gAllocCount.load(std::memory_order_relaxed), gAllocBytes.load(std::memory_order_relaxed)};
}
} // namespace

void* operator new(std::size_t size) {
    if (gTrackAllocs.load(std::memory_order_relaxed)) {
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
        gAllocBytes.fetch_add(size, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size ? size : 1);
    if (!ptr) throw std::bad_alloc();
    return ptr;
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace {
using Clock = std::chrono::steady_clock;

double ElapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

uint64_t Fnv1a64(uint64_t hash, std::string_view data) noexcept {
    for (unsigned char c : data) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

uint64_t Fnv1a64(uint64_t hash, uint64_t value) noexcept {
    for (int i = 0; i < 8; ++i) {
        hash ^= (value >> (i * 8)) & 0xffU;
        hash *= 1099511628211ULL;
    }
    return hash;
}

lsp::Json MakeLargeCompletionResponse(size_t itemCount, int id) {
    lsp::Json items = lsp::Json::array();
    for (size_t i = 0; i < itemCount; ++i) {
        items.push_back({
            {"label", "completionSymbolName_" + std::to_string(i)},
            {"kind", 3},
            {"detail", "void MultiPad4::LspBenchmarkItem(int index, const char* label) noexcept"},
            {"documentation", {{"kind", "markdown"}, {"value", "Doc entry 中文 😀 item #" + std::to_string(i)}}},
            {"sortText", std::to_string(100000 + i)},
            {"filterText", "completionSymbolName_" + std::to_string(i)},
            {"textEdit",
             {{"range", {{"start", {{"line", 10}, {"character", 4}}}, {"end", {{"line", 10}, {"character", 14}}}}},
              {"newText", "completionSymbolName_" + std::to_string(i) + "()"}}},
        });
    }
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"isIncomplete", false}, {"items", std::move(items)}}}};
}

std::vector<lsp::Json> MakeDiagnosticBurst(size_t count) {
    std::vector<lsp::Json> messages;
    messages.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        messages.push_back({
            {"jsonrpc", "2.0"},
            {"method", "textDocument/publishDiagnostics"},
            {"params",
             {{"uri", "file:///D:/work/project/src/module_" + std::to_string(i % 16) + ".cpp"},
              {"version", static_cast<int>(i + 1)},
              {"diagnostics", lsp::Json::array({{{"range",
                                                  {{"start", {{"line", static_cast<int>(i)}, {"character", 2}}},
                                                   {"end", {{"line", static_cast<int>(i)}, {"character", 18}}}}},
                                                 {"severity", 2},
                                                 {"source", "clangd"},
                                                 {"message", "Unused local variable 'sampleValue_" + std::to_string(i) +
                                                                 "' 中文"}}})}}},
        });
    }
    return messages;
}

struct Summary {
    double medianMs = 0;
    double p95Ms = 0;
    double maxMs = 0;
    double throughputMiBs = 0;
};

Summary Summarize(std::vector<double> samples, size_t totalBytes) {
    std::sort(samples.begin(), samples.end());
    const size_t n = samples.size();
    const double median = (n % 2 == 1) ? samples[n / 2] : 0.5 * (samples[n / 2 - 1] + samples[n / 2]);
    const size_t p95Idx = (std::min)(n - 1, static_cast<size_t>(0.95 * static_cast<double>(n - 1)));
    const double p95 = samples[p95Idx];
    const double mb = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
    return {median, p95, samples.back(), median > 0.0 ? (mb / (median / 1000.0)) : 0.0};
}

int RunBenchServer() {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    lsp::Decoder decoder;
    char bytes[65536];
    DWORD count = 0;
    HANDLE inHandle = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE outHandle = GetStdHandle(STD_OUTPUT_HANDLE);

    auto writeAll = [&](std::string_view data) {
        size_t done = 0;
        while (done < data.size()) {
            DWORD written = 0;
            if (!WriteFile(outHandle, data.data() + done, static_cast<DWORD>(data.size() - done), &written, nullptr) ||
                !written) {
                return false;
            }
            done += written;
        }
        return true;
    };

    const auto largeFramed = lsp::Frame(MakeLargeCompletionResponse(4000, 1));
    std::string burstCoalesced;
    for (const auto& msg : MakeDiagnosticBurst(500)) {
        burstCoalesced.append(lsp::Frame(msg));
    }

    while (ReadFile(inHandle, bytes, sizeof(bytes), &count, nullptr) && count) {
        decoder.Feed({bytes, count}, [&](lsp::Json req) {
            const auto method = req.value("method", "");
            const auto id = req.contains("id") ? req["id"] : lsp::Json(0);
            if (method == "bench/large") {
                const size_t chunkSize = req["params"].value("chunkSize", size_t{4096});
                for (size_t off = 0; off < largeFramed.size(); off += chunkSize) {
                    const size_t len = (std::min)(chunkSize, largeFramed.size() - off);
                    if (!writeAll(std::string_view(largeFramed).substr(off, len))) return;
                }
            } else if (method == "bench/burst") {
                if (!writeAll(burstCoalesced)) return;
                const auto done = lsp::Frame({{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"count", 500}}}});
                writeAll(done);
            } else {
                const auto reply = lsp::Frame({{"jsonrpc", "2.0"}, {"id", id}, {"result", req["params"]}});
                writeAll(reply);
            }
        });
    }
    return 0;
}

template <class Run> std::vector<double> MeasureSamples(int iterations, Run run, AllocStats& allocs)
{
    std::vector<double> samples;
    samples.reserve(iterations);
    run(); // Warmup
    for (int it = 0; it < iterations; ++it) {
        const auto start = Clock::now();
        run();
        samples.push_back(ElapsedMs(start));
    }
    allocs = MeasureAllocs(run);
    return samples;
}

template <class Callback>
Summary RunDecoderScenario(const std::string& wire, size_t chunkSize, int iterations, Callback&& makeCallback,
                           uint64_t& outHash, size_t& outMsgs, size_t& outQueueBytes, AllocStats& outAllocs)
{
    auto runOnce = [&]
    {
        outHash = 14695981039346656037ULL;
        outMsgs = 0;
        outQueueBytes = 0;
        lsp::Decoder decoder;
        auto cb = makeCallback(outHash, outMsgs, outQueueBytes);
        for (size_t off = 0; off < wire.size(); off += chunkSize)
        {
            const size_t len = (std::min)(chunkSize, wire.size() - off);
            decoder.Feed(std::string_view(wire).substr(off, len), cb);
        }
    };
    return Summarize(MeasureSamples(iterations, runOnce, outAllocs), wire.size());
}

template <class D> constexpr bool kHasKnownLengthCallback = requires { D::HasKnownLengthCallback; };

template <class DecoderT, class Receive> void FeedSweepDecoder(DecoderT& decoder, std::string_view sv, Receive& cb) {
    if constexpr (kHasKnownLengthCallback<DecoderT>) {
        decoder.Feed(sv, [&](lsp::Json value, size_t size) { cb(std::move(value), size); });
    } else {
        decoder.Feed(sv, [&](lsp::Json value) {
            const auto size = value.dump().size();
            cb(std::move(value), size);
        });
    }
}

void RunLegacyDumpSection(const std::string& largeWire, const std::string& burstWire, int iterations) {
    auto makeCb = [](uint64_t& hash, size_t& msgs, size_t& qBytes)
    {
        // NOLINTNEXTLINE(performance-unnecessary-value-param) Keep the baseline decoder-to-callback move.
        return [&](lsp::Json value)
        {
            const auto size = value.dump().size();
            ++msgs;
            qBytes += size;
            hash = Fnv1a64(hash, size);
            hash = Fnv1a64(hash, static_cast<uint64_t>(value.size()));
        };
    };
    uint64_t h1 = 0, h2 = 0;
    size_t m1 = 0, m2 = 0, q1 = 0, q2 = 0;
    AllocStats a1{}, a2{};
    const auto s1 = RunDecoderScenario(largeWire, 4096, iterations, makeCb, h1, m1, q1, a1);
    const auto s2 = RunDecoderScenario(burstWire, 65536, iterations, makeCb, h2, m2, q2, a2);
    std::cout << "decode_legacy_dump_accounting_split_large bytes=" << largeWire.size() << " msgs=" << m1
              << " qbytes=" << q1 << " hash=" << std::hex << h1 << std::dec << " median_ms=" << std::fixed
              << std::setprecision(3) << s1.medianMs << " p95_ms=" << s1.p95Ms << " mib_s=" << s1.throughputMiBs
              << " allocs=" << a1.count << " alloc_bytes=" << a1.bytes << "\n";
    std::cout << "decode_legacy_dump_accounting_coalesced_burst bytes=" << burstWire.size() << " msgs=" << m2
              << " qbytes=" << q2 << " hash=" << std::hex << h2 << std::dec << " median_ms=" << std::fixed
              << std::setprecision(3) << s2.medianMs << " p95_ms=" << s2.p95Ms << " mib_s=" << s2.throughputMiBs
              << " allocs=" << a2.count << " alloc_bytes=" << a2.bytes << "\n";
}

template <class DecoderT>
void RunKnownLengthSection(const std::string& largeWire, const std::string& burstWire, int iterations) {
    if constexpr (kHasKnownLengthCallback<DecoderT>) {
        auto makeCb = [](uint64_t& hash, size_t& msgs, size_t& qBytes)
        {
            // NOLINTNEXTLINE(performance-unnecessary-value-param) Keep the baseline decoder-to-callback move.
            return [&](lsp::Json value, size_t size)
            {
                ++msgs;
                qBytes += size;
                hash = Fnv1a64(hash, size);
                hash = Fnv1a64(hash, static_cast<uint64_t>(value.size()));
            };
        };
        uint64_t h1 = 0, h2 = 0;
        size_t m1 = 0, m2 = 0, q1 = 0, q2 = 0;
        AllocStats a1{}, a2{};
        const auto s1 = RunDecoderScenario(largeWire, 4096, iterations, makeCb, h1, m1, q1, a1);
        const auto s2 = RunDecoderScenario(burstWire, 65536, iterations, makeCb, h2, m2, q2, a2);
        std::cout << "decode_known_length_split_large bytes=" << largeWire.size() << " msgs=" << m1 << " qbytes=" << q1
                  << " hash=" << std::hex << h1 << std::dec << " median_ms=" << std::fixed << std::setprecision(3)
                  << s1.medianMs << " p95_ms=" << s1.p95Ms << " mib_s=" << s1.throughputMiBs << " allocs=" << a1.count
                  << " alloc_bytes=" << a1.bytes << "\n";
        std::cout << "decode_known_length_coalesced_burst bytes=" << burstWire.size() << " msgs=" << m2
                  << " qbytes=" << q2 << " hash=" << std::hex << h2 << std::dec << " median_ms=" << std::fixed
                  << std::setprecision(3) << s2.medianMs << " p95_ms=" << s2.p95Ms << " mib_s=" << s2.throughputMiBs
                  << " allocs=" << a2.count << " alloc_bytes=" << a2.bytes << "\n";
    }
}

void RunPipeSweep(const std::string& name, const std::string& wire, size_t writeChunkSize, int iterations) {
    constexpr size_t kBufSizes[] = {4096, 8192, 16384, 32768, 65536, 131072, 262144};
    std::cout << "\n[Pipe Read Buffer Sweep: " << name << " wire=" << wire.size() << " B writeChunk=" << writeChunkSize
              << " B]\n";
    std::cout << "buf_bytes,median_ms,p95_ms,max_ms,mib_s,read_calls_median\n";
    for (size_t bufSize : kBufSizes) {
        std::vector<double> samples;
        std::vector<size_t> readCalls;
        for (int it = -1; it < iterations; ++it)
        {
            HANDLE readPipe = nullptr;
            HANDLE writePipe = nullptr;
            SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
            if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) throw std::runtime_error("CreatePipe failed");

            // Destroy the read end before joining, even if decoding throws while WriteFile is blocked.
            std::jthread writer;
            UniqueHandle reader(readPipe);
            writer = std::jthread(
                [&](UniqueHandle pipe)
                {
                    for (size_t off = 0; off < wire.size(); off += writeChunkSize)
                    {
                        const size_t len = (std::min)(writeChunkSize, wire.size() - off);
                        size_t done = 0;
                        while (done < len)
                        {
                            DWORD written = 0;
                            if (!WriteFile(pipe.get(), wire.data() + off + done, static_cast<DWORD>(len - done),
                                           &written, nullptr) ||
                                !written)
                            {
                                return;
                            }
                            done += written;
                        }
                    }
                },
                UniqueHandle(writePipe));

            std::vector<char> buf(bufSize);
            lsp::Decoder decoder;
            std::deque<lsp::Json> queue;
            size_t received = 0;
            size_t calls = 0;
            size_t bytesRead = 0;
            std::mutex mtx;

            const auto start = Clock::now();
            DWORD count = 0;
            while (ReadFile(reader.get(), buf.data(), static_cast<DWORD>(buf.size()), &count, nullptr) && count)
            {
                ++calls;
                bytesRead += count;
                auto onMsg = [&](lsp::Json value, size_t size) {
                    std::lock_guard lock(mtx);
                    if (queue.size() >= 1024 || size > lsp::MaxMessage - received) throw std::runtime_error("overflow");
                    received += size;
                    queue.push_back(std::move(value));
                };
                FeedSweepDecoder(decoder, {buf.data(), count}, onMsg);
            }
            const double ms = ElapsedMs(start);
            if (bytesRead != wire.size())
            {
                throw std::runtime_error("Incomplete pipe sweep");
            }
            if (it >= 0)
            {
                samples.push_back(ms);
                readCalls.push_back(calls);
            }
        }
        const auto s = Summarize(samples, wire.size());
        std::sort(readCalls.begin(), readCalls.end());
        std::cout << bufSize << "," << std::fixed << std::setprecision(3) << s.medianMs << "," << s.p95Ms << ","
                  << s.maxMs << "," << s.throughputMiBs << "," << readCalls[readCalls.size() / 2] << "\n";
    }
}

void WaitForMessages(lsp::Transport& transport, size_t expected,
                     std::chrono::milliseconds timeout = std::chrono::seconds(10))
{
    const auto deadline = Clock::now() + timeout;
    size_t got = 0;
    while (got < expected)
    {
        got += transport.Poll().size();
        if (const auto error = transport.Error(); !error.empty())
        {
            throw std::runtime_error(error);
        }
        if (got >= expected)
        {
            return;
        }
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining.count() <= 0)
        {
            throw std::runtime_error("Benchmark response timeout");
        }
        const auto result = WaitForSingleObject(transport.EventHandle(), static_cast<DWORD>(remaining.count()));
        if (result == WAIT_TIMEOUT)
        {
            throw std::runtime_error("Benchmark response timeout");
        }
        if (result != WAIT_OBJECT_0)
        {
            throw std::runtime_error("Benchmark event wait failed");
        }
    }
}

void TestFailures(const std::wstring& exe, const std::filesystem::path& cwd)
{
    AllocStats allocs;
    std::vector<bool> tracking;
    const auto samples = MeasureSamples(2,
                                        [&]
                                        {
                                            tracking.push_back(gTrackAllocs.load());
                                        },
                                        allocs);
    if (samples.size() != 2 || tracking != std::vector<bool>{false, false, false, true} || gTrackAllocs.load())
    {
        throw std::runtime_error("Unexpected benchmark passes");
    }
    auto expectFailure = [](std::string_view expected, auto run)
    {
        try
        {
            run();
        }
        catch (const std::runtime_error& error)
        {
            if (std::string_view(error.what()).starts_with(expected))
            {
                return;
            }
            throw;
        }
        throw std::runtime_error("Missing benchmark failure");
    };
    auto handleCount = []
    {
        DWORD count = 0;
        if (!GetProcessHandleCount(GetCurrentProcess(), &count))
        {
            throw std::runtime_error("Cannot count handles");
        }
        return count;
    };
    // A single write larger than the pipe capacity must still be pending when the reader throws.
    auto failSweep = [&](std::string wire, std::string_view error)
    {
        wire.resize(4 * 1024 * 1024, 'x');
        expectFailure(error,
                      [&]
                      {
                          RunPipeSweep("failure", wire, wire.size(), 1);
                      });
    };
    const auto message = lsp::Frame({{"jsonrpc", "2.0"}});
    std::string overflow;
    for (int i = 0; i < 1025; ++i)
    {
        overflow += message;
    }
    failSweep(overflow, "overflow");
    const auto before = handleCount();
    failSweep(lsp::Frame(lsp::Json::object()), "Invalid JSON-RPC message");
    failSweep(overflow, "overflow");
    if (handleCount() > before)
    {
        throw std::runtime_error("Pipe sweep leaked handles");
    }

    lsp::Transport exited(exe + L" --bench-exit", cwd);
    expectFailure("Language server disconnected",
                  [&]
                  {
                      WaitForMessages(exited, 1);
                  });
    lsp::Transport silent(exe + L" --bench-silent", cwd);
    silent.Send({{"jsonrpc", "2.0"}, {"method", "bench/ping"}});
    expectFailure("Benchmark response timeout",
                  [&]
                  {
                      WaitForMessages(silent, 1, std::chrono::milliseconds(100));
                  });
}
} // namespace

int main(int argc, char** argv) {
    try {
        bool doSweep = false;
        bool testFailures = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--bench-server") return RunBenchServer();
            if (arg == "--bench-exit")
            {
                return 37;
            }
            if (arg == "--bench-silent")
            {
                Sleep(60000);
                return 0;
            }
            if (arg == "--test-failures")
            {
                testFailures = true;
            }
            if (arg == "--sweep") doSweep = true;
        }

        wchar_t exe[32768];
        const DWORD length = GetModuleFileNameW(nullptr, exe, _countof(exe));
        if (length == 0 || length >= _countof(exe))
        {
            throw std::runtime_error("Cannot get benchmark executable path");
        }
        const auto cwd = std::filesystem::path(exe).parent_path();
        if (testFailures)
        {
            TestFailures(lsp::Quote(exe), cwd);
            return 0;
        }

        constexpr int kIters = 9;
        const auto largeMsg = MakeLargeCompletionResponse(4000, 1);
        const auto largeWire = lsp::Frame(largeMsg);

        const auto burstMsgs = MakeDiagnosticBurst(500);
        std::string burstWire;
        for (const auto& m : burstMsgs)
            burstWire.append(lsp::Frame(m));

        // 1. Frame benchmark
        {
            AllocStats allocs{};
            size_t totalFramedBytes = 0;
            auto runOnce = [&]
            {
                totalFramedBytes = lsp::Frame(largeMsg).size();
                for (const auto& m : burstMsgs)
                {
                    totalFramedBytes += lsp::Frame(m).size();
                }
            };
            auto samples = MeasureSamples(kIters, runOnce, allocs);
            const auto s = Summarize(std::move(samples), totalFramedBytes);
            std::cout << "frame_mixed bytes=" << totalFramedBytes << " median_ms=" << std::fixed << std::setprecision(3)
                      << s.medianMs << " p95_ms=" << s.p95Ms << " mib_s=" << s.throughputMiBs
                      << " allocs=" << allocs.count << " alloc_bytes=" << allocs.bytes << "\n";
        }

        // 2. Decoder + queue accounting (both simulated legacy dump-accounting and known-length if available)
        RunLegacyDumpSection(largeWire, burstWire, kIters);
        RunKnownLengthSection<lsp::Decoder>(largeWire, burstWire, kIters);

        // 3. End-to-end Transport over Windows pipes
        const std::wstring cmd = lsp::Quote(exe) + L" --bench-server";

        {
            lsp::Transport transport(cmd, cwd);
            // Warmup ping
            transport.Send({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "bench/ping"}, {"params", {{"ok", true}}}});
            WaitForMessages(transport, 1);

            std::vector<double> largeSamples;
            std::vector<double> burstSamples;
            for (int it = -1; it < kIters; ++it)
            {
                {
                    const auto start = Clock::now();
                    transport.Send({{"jsonrpc", "2.0"},
                                    {"id", 100 + it},
                                    {"method", "bench/large"},
                                    {"params", {{"chunkSize", 4096}}}});
                    WaitForMessages(transport, 1);
                    if (it >= 0)
                    {
                        largeSamples.push_back(ElapsedMs(start));
                    }
                }
                {
                    const auto start = Clock::now();
                    transport.Send({{"jsonrpc", "2.0"},
                                    {"id", 200 + it},
                                    {"method", "bench/burst"},
                                    {"params", lsp::Json::object()}});
                    WaitForMessages(transport, 501);
                    if (it >= 0)
                    {
                        burstSamples.push_back(ElapsedMs(start));
                    }
                }
            }
            const auto sl = Summarize(largeSamples, largeWire.size());
            const auto sb = Summarize(burstSamples, burstWire.size());
            std::cout << "transport_large bytes=" << largeWire.size() << " median_ms=" << std::fixed
                      << std::setprecision(3) << sl.medianMs << " p95_ms=" << sl.p95Ms << " max_ms=" << sl.maxMs
                      << " mib_s=" << sl.throughputMiBs << "\n";
            std::cout << "transport_burst bytes=" << burstWire.size() << " median_ms=" << std::fixed
                      << std::setprecision(3) << sb.medianMs << " p95_ms=" << sb.p95Ms << " max_ms=" << sb.maxMs
                      << " mib_s=" << sb.throughputMiBs << "\n";
        }

        // 4. Exit wakeup latency
        {
            std::vector<double> exitSamples;
            for (int it = -1; it < 5; ++it)
            {
                auto t = std::make_unique<lsp::Transport>(cmd, cwd);
                t->Send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "bench/ping"}, {"params", {{"ok", true}}}});
                WaitForMessages(*t, 1);
                const auto start = Clock::now();
                t.reset();
                if (it >= 0)
                {
                    exitSamples.push_back(ElapsedMs(start));
                }
            }
            const auto se = Summarize(exitSamples, 0);
            std::cout << "transport_exit median_ms=" << std::fixed << std::setprecision(3) << se.medianMs
                      << " p95_ms=" << se.p95Ms << " max_ms=" << se.maxMs << "\n";
        }

        if (doSweep) {
            RunPipeSweep("split_large_4K", largeWire, 4096, kIters);
            RunPipeSweep("coalesced_burst_64K", burstWire, 65536, kIters);
        }

        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
        std::cout << "memory peak_working_set=" << pmc.PeakWorkingSetSize << " private_bytes=" << pmc.PrivateUsage
                  << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Benchmark error: " << e.what() << "\n";
        return 1;
    }
}
