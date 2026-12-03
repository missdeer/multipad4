#include "../plugins/LSPClient/Transport.h"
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
    fn();
    gTrackAllocs.store(false, std::memory_order_seq_cst);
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

template <class Callback>
Summary RunDecoderScenario(const std::string& wire, size_t chunkSize, int iterations, Callback&& makeCallback,
                           uint64_t& outHash, size_t& outMsgs, size_t& outQueueBytes, AllocStats& outAllocs) {
    std::vector<double> samples;
    samples.reserve(iterations);
    for (int it = 0; it < iterations; ++it) {
        uint64_t hash = 14695981039346656037ULL;
        size_t msgs = 0;
        size_t qBytes = 0;
        auto runOnce = [&] {
            lsp::Decoder decoder;
            auto cb = makeCallback(hash, msgs, qBytes);
            for (size_t off = 0; off < wire.size(); off += chunkSize) {
                const size_t len = (std::min)(chunkSize, wire.size() - off);
                decoder.Feed(std::string_view(wire).substr(off, len), cb);
            }
        };
        const auto start = Clock::now();
        if (it == 1) {
            outAllocs = MeasureAllocs(runOnce);
        } else {
            runOnce();
        }
        samples.push_back(ElapsedMs(start));
        outHash = hash;
        outMsgs = msgs;
        outQueueBytes = qBytes;
    }
    return Summarize(samples, wire.size());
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
    auto makeCb = [](uint64_t& hash, size_t& msgs, size_t& qBytes) {
        return [&](lsp::Json value) {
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
        auto makeCb = [](uint64_t& hash, size_t& msgs, size_t& qBytes) {
            return [&](lsp::Json value, size_t size) {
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
        for (int it = 0; it < iterations; ++it) {
            HANDLE readPipe = nullptr;
            HANDLE writePipe = nullptr;
            SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
            if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) throw std::runtime_error("CreatePipe failed");

            std::thread writer([&] {
                for (size_t off = 0; off < wire.size(); off += writeChunkSize) {
                    const size_t len = (std::min)(writeChunkSize, wire.size() - off);
                    size_t done = 0;
                    while (done < len) {
                        DWORD written = 0;
                        if (!WriteFile(writePipe, wire.data() + off + done, static_cast<DWORD>(len - done), &written,
                                       nullptr) ||
                            !written) {
                            break;
                        }
                        done += written;
                    }
                }
                CloseHandle(writePipe);
            });

            std::vector<char> buf(bufSize);
            lsp::Decoder decoder;
            std::deque<lsp::Json> queue;
            size_t received = 0;
            size_t calls = 0;
            std::mutex mtx;

            const auto start = Clock::now();
            DWORD count = 0;
            while (ReadFile(readPipe, buf.data(), static_cast<DWORD>(buf.size()), &count, nullptr) && count) {
                ++calls;
                auto onMsg = [&](lsp::Json value, size_t size) {
                    std::lock_guard lock(mtx);
                    if (queue.size() >= 1024 || size > lsp::MaxMessage - received) throw std::runtime_error("overflow");
                    received += size;
                    queue.push_back(std::move(value));
                };
                FeedSweepDecoder(decoder, {buf.data(), count}, onMsg);
            }
            const double ms = ElapsedMs(start);
            writer.join();
            CloseHandle(readPipe);
            samples.push_back(ms);
            readCalls.push_back(calls);
        }
        const auto s = Summarize(samples, wire.size());
        std::sort(readCalls.begin(), readCalls.end());
        std::cout << bufSize << "," << std::fixed << std::setprecision(3) << s.medianMs << "," << s.p95Ms << ","
                  << s.maxMs << "," << s.throughputMiBs << "," << readCalls[readCalls.size() / 2] << "\n";
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        bool doSweep = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--bench-server") return RunBenchServer();
            if (arg == "--sweep") doSweep = true;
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
            std::vector<double> samples;
            AllocStats allocs{};
            size_t totalFramedBytes = 0;
            for (int it = 0; it < kIters; ++it) {
                size_t bytes = 0;
                auto runOnce = [&] {
                    bytes += lsp::Frame(largeMsg).size();
                    for (const auto& m : burstMsgs)
                        bytes += lsp::Frame(m).size();
                };
                const auto start = Clock::now();
                if (it == 1)
                    allocs = MeasureAllocs(runOnce);
                else
                    runOnce();
                samples.push_back(ElapsedMs(start));
                totalFramedBytes = bytes;
            }
            const auto s = Summarize(samples, totalFramedBytes);
            std::cout << "frame_mixed bytes=" << totalFramedBytes << " median_ms=" << std::fixed << std::setprecision(3)
                      << s.medianMs << " p95_ms=" << s.p95Ms << " mib_s=" << s.throughputMiBs
                      << " allocs=" << allocs.count << " alloc_bytes=" << allocs.bytes << "\n";
        }

        // 2. Decoder + queue accounting (both simulated legacy dump-accounting and known-length if available)
        RunLegacyDumpSection(largeWire, burstWire, kIters);
        RunKnownLengthSection<lsp::Decoder>(largeWire, burstWire, kIters);

        // 3. End-to-end Transport over Windows pipes
        wchar_t exe[32768];
        GetModuleFileNameW(nullptr, exe, _countof(exe));
        const std::wstring cmd = lsp::Quote(exe) + L" --bench-server";
        const auto cwd = std::filesystem::path(exe).parent_path();

        {
            lsp::Transport transport(cmd, cwd);
            // Warmup ping
            transport.Send({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "bench/ping"}, {"params", {{"ok", true}}}});
            for (;;) {
                auto polled = transport.Poll();
                if (!polled.empty()) break;
                SwitchToThread();
            }

            std::vector<double> largeSamples;
            std::vector<double> burstSamples;
            for (int it = 0; it < kIters; ++it) {
                {
                    const auto start = Clock::now();
                    transport.Send({{"jsonrpc", "2.0"},
                                    {"id", 100 + it},
                                    {"method", "bench/large"},
                                    {"params", {{"chunkSize", 4096}}}});
                    size_t got = 0;
                    while (!got) {
                        auto polled = transport.Poll();
                        got += polled.size();
                        if (!got) SwitchToThread();
                    }
                    largeSamples.push_back(ElapsedMs(start));
                }
                {
                    const auto start = Clock::now();
                    transport.Send({{"jsonrpc", "2.0"},
                                    {"id", 200 + it},
                                    {"method", "bench/burst"},
                                    {"params", lsp::Json::object()}});
                    size_t got = 0;
                    while (got < 501) {
                        auto polled = transport.Poll();
                        got += polled.size();
                        if (got < 501) SwitchToThread();
                    }
                    burstSamples.push_back(ElapsedMs(start));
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
            for (int it = 0; it < 5; ++it) {
                auto t = std::make_unique<lsp::Transport>(cmd, cwd);
                t->Send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "bench/ping"}, {"params", {{"ok", true}}}});
                while (t->Poll().empty())
                    SwitchToThread();
                const auto start = Clock::now();
                t.reset();
                exitSamples.push_back(ElapsedMs(start));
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
