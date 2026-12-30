#include "../src/win32/ConfigurationXml.h"
#include "../src/win32/LanguageConfiguration.h"
#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
#include <string>
#include <string_view>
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

uint64_t Fnv1a64(uint64_t hash, std::wstring_view data) noexcept {
    for (wchar_t c : data) {
        hash ^= static_cast<uint16_t>(c) & 0xffU;
        hash *= 1099511628211ULL;
        hash ^= (static_cast<uint16_t>(c) >> 8) & 0xffU;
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

struct Summary {
    double medianMs = 0.0;
    double p95Ms = 0.0;
    double maxMs = 0.0;
};

Summary Summarize(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    Summary out;
    if (samples.empty()) return out;
    const size_t n = samples.size();
    out.medianMs = samples[n / 2];
    const size_t p95Index = std::min(n - 1, (n * 95) / 100);
    out.p95Ms = samples[p95Index];
    out.maxMs = samples.back();
    return out;
}

std::vector<std::filesystem::path> CollectThemeFiles() {
    std::vector<std::filesystem::path> files;
    const auto themeDir = ConfigurationDirectory() / L"themes";
    for (const auto& entry : std::filesystem::directory_iterator(themeDir)) {
        if (entry.path().extension() == L".xml") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}
} // namespace

int main(int argc, char** argv) {
    try {
        int iters = 15;
        if (argc >= 2) iters = std::max(3, std::atoi(argv[1]));

        const auto config = CurrentConfiguration();
        const auto themeFiles = CollectThemeFiles();
        if (themeFiles.empty()) throw std::runtime_error("No theme files found in config/themes");

        // Build representative ValidateLegacyStyle corpus from catalog + dark theme + edge properties.
        std::vector<std::wstring> legacyInputs;
        for (const auto* lang : config->catalog) {
            for (const auto& st : lang->Styles)
                if (!st.value.empty()) legacyInputs.push_back(st.value);
        }
        const auto darkTheme = LoadTheme(ConfigurationDirectory() / L"themes/dark.xml");
        for (const auto& [id, val] : darkTheme->legacy) {
            (void)id;
            legacyInputs.push_back(val);
        }
        legacyInputs.push_back(
            L"fore:#123456; back:inherit; font:Consolas; size:11.5; bold; italic; underline; strike; "
            L"strikeout; overline; eolfilled; notbold; notitalic; alpha:128; outline:50; weight:700; "
            L"charset:0; case; x-custom:1");

        // 1. ValidateLegacyStyle benchmark
        {
            uint64_t hash = 14695981039346656037ULL;
            for (const auto& s : legacyInputs) {
                ValidateLegacyStyle(s);
                hash = Fnv1a64(hash, s);
            }
            const auto allocs = MeasureAllocs([&] {
                for (const auto& s : legacyInputs)
                    ValidateLegacyStyle(s);
            });
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int it = 0; it < iters; ++it) {
                const auto start = Clock::now();
                for (int rep = 0; rep < 10; ++rep) {
                    for (const auto& s : legacyInputs)
                        ValidateLegacyStyle(s);
                }
                samples.push_back(ElapsedMs(start));
            }
            const auto s = Summarize(std::move(samples));
            std::cout << "validate_legacy_style inputs=" << legacyInputs.size() << " reps=10 median_ms=" << std::fixed
                      << std::setprecision(3) << s.medianMs << " p95_ms=" << s.p95Ms << " max_ms=" << s.maxMs
                      << " allocs_per_pass=" << allocs.count << " alloc_bytes_per_pass=" << allocs.bytes
                      << " hash=" << std::hex << hash << std::dec << "\n";
        }

        // 2. LoadTheme sweep across all shipped themes (warm config cache)
        {
            uint64_t hash = 14695981039346656037ULL;
            for (const auto& file : themeFiles) {
                const auto theme = LoadTheme(file);
                hash = Fnv1a64(hash, theme->version);
                hash = Fnv1a64(hash, theme->styles.size());
                hash = Fnv1a64(hash, theme->legacy.size());
                hash = Fnv1a64(hash, theme->diagnostics.size());
            }
            const auto allocs = MeasureAllocs([&] {
                for (const auto& file : themeFiles)
                    (void)LoadTheme(file);
            });
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int it = 0; it < iters; ++it) {
                const auto start = Clock::now();
                for (const auto& file : themeFiles)
                    (void)LoadTheme(file);
                samples.push_back(ElapsedMs(start));
            }
            const auto s = Summarize(std::move(samples));
            std::cout << "load_all_themes files=" << themeFiles.size() << " median_ms=" << std::fixed
                      << std::setprecision(3) << s.medianMs << " p95_ms=" << s.p95Ms << " max_ms=" << s.maxMs
                      << " allocs_per_sweep=" << allocs.count << " alloc_bytes_per_sweep=" << allocs.bytes
                      << " hash=" << std::hex << hash << std::dec << "\n";
        }

        // 3. LoadTheme after ReloadLanguageConfiguration (measures reload + invalidation + first LoadTheme)
        {
            const auto defaultXmlPath = ConfigurationDirectory() / L"languages/default.xml";
            uint64_t hash = 14695981039346656037ULL;
            const auto allocs = MeasureAllocs([&] {
                if (!ReloadLanguageConfiguration(defaultXmlPath))
                    throw std::runtime_error("ReloadLanguageConfiguration failed");
                const auto theme = LoadTheme(themeFiles.front());
                hash = Fnv1a64(hash, theme->version);
            });
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int it = 0; it < iters; ++it) {
                const auto start = Clock::now();
                if (!ReloadLanguageConfiguration(defaultXmlPath))
                    throw std::runtime_error("ReloadLanguageConfiguration failed");
                const auto theme = LoadTheme(themeFiles.front());
                hash = Fnv1a64(hash, theme->version);
                samples.push_back(ElapsedMs(start));
            }
            const auto s = Summarize(std::move(samples));
            std::cout << "reload_and_load_theme median_ms=" << std::fixed << std::setprecision(3) << s.medianMs
                      << " p95_ms=" << s.p95Ms << " max_ms=" << s.maxMs << " allocs=" << allocs.count
                      << " alloc_bytes=" << allocs.bytes << " hash=" << std::hex << hash << std::dec << "\n";
        }

        // 4. ThemeStyleValue lookup benchmark (direct + fallback style IDs)
        {
            std::vector<std::string> styleIds = {
                "editor.default",          "editor.selection",     "cpp.keyword",         "cpp.number",
                "cpp.escapesequence",      "cpp.formatspecifier",  "cpp.macro",           "cpp.taskmarker",
                "cpp.functiondefinition",  "python.rawstring",     "python.bytes",        "python.formattedstring",
                "python.triplequotedfstring", "python.triplequotedbytes", "javascript.templateliteral", "global.defaultcodestyle",
            };
            for (const auto* lang : config->catalog) {
                for (const auto& st : lang->Styles)
                    styleIds.push_back(ConfigurationUtf8(st.id));
                for (const auto& cat : lang->categories)
                    styleIds.push_back(cat.id);
            }
            uint64_t hash = 14695981039346656037ULL;
            for (const auto& id : styleIds)
                hash = Fnv1a64(hash, ThemeStyleValue(*darkTheme, id));
            const auto allocs = MeasureAllocs([&] {
                for (const auto& id : styleIds)
                    (void)ThemeStyleValue(*darkTheme, id);
            });
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int it = 0; it < iters; ++it) {
                const auto start = Clock::now();
                for (int rep = 0; rep < 10; ++rep) {
                    for (const auto& id : styleIds)
                        (void)ThemeStyleValue(*darkTheme, id);
                }
                samples.push_back(ElapsedMs(start));
            }
            const auto s = Summarize(std::move(samples));
            std::cout << "theme_style_value ids=" << styleIds.size() << " reps=10 median_ms=" << std::fixed
                      << std::setprecision(3) << s.medianMs << " p95_ms=" << s.p95Ms << " max_ms=" << s.maxMs
                      << " allocs_per_pass=" << allocs.count << " alloc_bytes_per_pass=" << allocs.bytes
                      << " hash=" << std::hex << hash << std::dec << "\n";
        }

        // 5. LoadLanguageConfiguration benchmark
        {
            const auto defaultXmlPath = ConfigurationDirectory() / L"languages/default.xml";
            uint64_t hash = 14695981039346656037ULL;
            const auto allocs = MeasureAllocs([&] {
                const auto loaded = LoadLanguageConfiguration(defaultXmlPath);
                hash = Fnv1a64(hash, loaded->rulesVersion);
            });
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int it = 0; it < iters; ++it) {
                const auto start = Clock::now();
                const auto loaded = LoadLanguageConfiguration(defaultXmlPath);
                hash = Fnv1a64(hash, loaded->rulesVersion);
                samples.push_back(ElapsedMs(start));
            }
            const auto s = Summarize(std::move(samples));
            std::cout << "load_language_configuration median_ms=" << std::fixed << std::setprecision(3) << s.medianMs
                      << " p95_ms=" << s.p95Ms << " max_ms=" << s.maxMs << " allocs=" << allocs.count
                      << " alloc_bytes=" << allocs.bytes << " hash=" << std::hex << hash << std::dec << "\n";
        }

        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
        std::cout << "memory peak_working_set=" << pmc.PeakWorkingSetSize << " private_bytes=" << pmc.PrivateUsage
                  << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Benchmark error: " << error.what() << "\n";
        return 1;
    }
}
