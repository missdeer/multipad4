#include "Benchmark.h"
#include <intrin.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <psapi.h>

namespace {
void Require(bool value) {
    if (!value) throw std::runtime_error("ISA experiment correctness check failed");
}
bool Avx2() {
    int leaf1[4]{}, leaf7[4]{}, extended[4]{};
    __cpuid(leaf1, 1);
    __cpuidex(leaf7, 7, 0);
    __cpuid(extended, static_cast<int>(0x80000001u));
    constexpr unsigned state = (1u << 26) | (1u << 27) | (1u << 28) | (1u << 12) | (1u << 22);
    constexpr unsigned features = (1u << 3) | (1u << 5) | (1u << 8);
    return (static_cast<unsigned>(leaf1[2]) & state) == state &&
           (static_cast<unsigned>(leaf7[1]) & features) == features && (extended[2] & (1 << 5)) &&
           (GetEnabledXStateFeatures() & 6) == 6;
}
size_t Find(std::string_view text, std::string_view needle, bool reverse = false) {
    if (text.size() < needle.size()) return std::string_view::npos;
    size_t found = std::string_view::npos;
    for (size_t i = 0; i <= text.size() - needle.size(); ++i) {
        bool equal = true;
        for (size_t j = 0; j < needle.size(); ++j)
            equal &= text[i + j] == needle[j];
        if (equal) {
            found = i;
            if (!reverse) break;
        }
    }
    return found;
}
std::string Corpus(size_t size, int kind) {
    const std::string_view pattern =
        kind == 0 ? "    Mixed ASCII\t<tags>&\"'\r\nnext\rline\n" : "\t中文😀 <tags>&\"'\r\n    next\n";
    std::string text;
    text.reserve(size);
    if (kind == 2) {
        unsigned value = 0x12345678;
        while (text.size() < size) {
            value = value * 1664525u + 1013904223u;
            text += static_cast<char>(value >> 24);
        }
    } else {
        const bool hasTarget = size >= 16;
        if (kind == 1 && hasTarget) text = "Target42";
        const size_t bodySize = kind == 0 && hasTarget ? size - 8 : size;
        while (text.size() + pattern.size() <= bodySize)
            text += pattern;
        text.append(bodySize - text.size(), 'x');
        if (kind == 0 && hasTarget) text += "Target42";
    }
    return text;
}
void Verify(Operation op, std::string_view input, const Result& value, std::string_view original) {
    if (op == Operation::Ascii)
        Require((value.values[0] != 0) ==
                std::all_of(input.begin(), input.end(), [](unsigned char c) { return c < 128; }));
    if (op == Operation::Utf8Baseline || op == Operation::Utf8Dispatch)
        Require((value.values[0] != 0) ==
                (input.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                                                      static_cast<int>(input.size()), nullptr, 0) != 0));
    if (op == Operation::Eol) {
        std::array<size_t, 3> counts{};
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '\r') {
                if (i + 1 < input.size() && input[i + 1] == '\n') {
                    ++counts[0];
                    ++i;
                } else
                    ++counts[1];
            } else if (input[i] == '\n')
                ++counts[2];
        }
        Require(std::equal(counts.begin(), counts.end(), value.values.begin()));
        Require(value.values[3] == counts[0] + counts[1] + counts[2] + 1);
    }
    if (op == Operation::Characters || op == Operation::Columns) {
        size_t characters = 0, column = 3;
        for (unsigned char c : input)
            if ((c & 0xc0) != 0x80) {
                ++characters;
                if (op == Operation::Columns) {
                    if (c == '\t')
                        column += 4 - column % 4;
                    else if (c != '\r' && c != '\n')
                        ++column;
                }
            }
        Require(value.values[0] == characters && value.values[1] == column);
    }
    if (op == Operation::Find || op == Operation::ReverseFind)
        Require(value.values[0] == Find(input, "Target42", op == Operation::ReverseFind));
    if (op == Operation::FoldFind) {
        std::string folded(input);
        for (auto& c : folded)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        Require(value.bytes == folded && value.values[0] == Find(folded, "target42"));
    }
    if (op == Operation::Decode) Require(value.bytes == original);
    if (op == Operation::Swap) {
        Require(value.bytes.size() == input.size());
        for (size_t i = 0; i < input.size(); i += 2)
            Require(value.bytes[i] == input[i + 1] && value.bytes[i + 1] == input[i]);
    }
    if (op == Operation::Interleave) {
        const auto length = input.size() / 2 - 1;
        Require(value.bytes.size() == 2 * length + 2);
        for (size_t i = 0; i < length; ++i)
            Require(value.bytes[2 * i] == input[length + 1 + i] && value.bytes[2 * i + 1] == input[i]);
        Require(value.bytes[2 * length] == 0 && value.bytes[2 * length + 1] == 0);
    }
    if (op == Operation::Wide && !input.empty()) {
        std::wstring wide(value.bytes.size() / 2, L'\0');
        std::memcpy(wide.data(), value.bytes.data(), value.bytes.size());
        const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                                              nullptr, 0, nullptr, nullptr);
        Require(count == static_cast<int>(input.size()));
        std::string roundTrip(count, '\0');
        Require(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                                    roundTrip.data(), count, nullptr, nullptr) == count);
        Require(roundTrip == input);
    }
    if (op == Operation::Html) {
        std::string expected;
        for (char c : input) {
            switch (c) {
            case '&':
                expected += "&amp;";
                break;
            case '<':
                expected += "&lt;";
                break;
            case '>':
                expected += "&gt;";
                break;
            case '"':
                expected += "&quot;";
                break;
            case '\'':
                expected += "&apos;";
                break;
            default:
                expected += c;
            }
        }
        Require(value.bytes == expected);
    }
}
void Graphics(bool checkOnly, bool avx2) {
    for (size_t count : {size_t{17}, size_t{576}, size_t{16385}, size_t{262143}}) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), static_cast<LONG>(count), 1, 1, 32, BI_RGB};
        void* storage = nullptr;
        const HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &storage, nullptr, 0);
        Require(bitmap && storage);
        struct Release {
            HBITMAP value;
            ~Release() { DeleteObject(value); }
        } release{bitmap};
        std::vector<RGBQUAD> initial(count);
        for (size_t i = 0; i < count; ++i)
            initial[i] = {static_cast<BYTE>(37 + i * 13), static_cast<BYTE>(139 + i * 7),
                          static_cast<BYTE>(241 + i * 5), 77};
        const size_t repeats = checkOnly ? 1 : count > 4096 ? 8 : 512;
        auto expected = initial;
        for (size_t repeat = 0; repeat < repeats; ++repeat)
            for (auto& pixel : expected) {
                pixel.rgbBlue = static_cast<BYTE>((pixel.rgbBlue * 127 + 33 * 128) / 255);
                pixel.rgbGreen = static_cast<BYTE>((pixel.rgbGreen * 127 + 22 * 128) / 255);
                pixel.rgbRed = static_cast<BYTE>((pixel.rgbRed * 127 + 11 * 128) / 255);
            }
        for (int sample = 0; sample < (checkOnly ? 1 : 9); ++sample)
            for (int order = 0; order < (avx2 ? 2 : 1); ++order) {
                const bool candidate = avx2 && (sample + order) % 2;
                const Run run = candidate ? RunAvx : RunSse;
                std::memcpy(storage, initial.data(), count * sizeof(RGBQUAD));
                size_t checksum = 0;
                const auto begin = std::chrono::steady_clock::now();
                for (size_t repeat = 0; repeat < repeats; ++repeat)
                    checksum += run(Operation::Blend, {}, false, bitmap).values[0];
                const auto ns =
                    std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() /
                    repeats;
                Require(checksum == repeats && std::memcmp(storage, expected.data(), count * sizeof(RGBQUAD)) == 0);
                if (!checkOnly)
                    std::cout << "bitmap_blend," << count * 4 << ',' << count * 4 << ",3," << sample << ',' << candidate
                              << ',' << ns << '\n';
            }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        Require(argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--check"));
        const bool checkOnly = argc == 2;
        const bool avx2 = Avx2();
        Require(avx2);
        Require(RunSse(Operation::Base64, "foo", true, nullptr).bytes == "Zm9v");
        Require(RunSse(Operation::Base64Url, "\xfb\xff", true, nullptr).bytes == "-_8=");
        std::cout << "operation,source_bytes,input_bytes,corpus,sample,variant,nanoseconds\n";
        constexpr const char* names[] = {"ascii",     "eol",           "characters",    "columns",   "utf16_detect",
                                         "indent",    "utf8_baseline", "utf8_dispatch", "find",      "rfind",
                                         "fold_find", "base64",        "base64_url",    "decode",    "hex",
                                         "html",      "utf8_wide",     "utf16_swap",    "interleave"};
        for (size_t size :
             {size_t{0}, size_t{7}, size_t{31}, size_t{128}, size_t{4096}, size_t{1048576}, size_t{16777216}}) {
            for (int kind = 0; kind < 3; ++kind) {
                const auto original = Corpus(size, kind);
                for (unsigned index = 0; index < std::size(names); ++index) {
                    const auto op = static_cast<Operation>(index);
                    if (size > 1048576 && index >= 10) continue;
                    if (kind == 2 && (op == Operation::Html || op == Operation::Wide)) continue;
                    if (op == Operation::Swap && size % 2) continue;
                    std::string input = original;
                    if (op == Operation::Decode) input = RunSse(Operation::Base64, original, true, nullptr).bytes;
                    if (op == Operation::Interleave) input = std::string(size, '\x07') + '\0' + original + '\0';
                    const auto expected = RunSse(op, input, true, nullptr);
                    Verify(op, input, expected, original);
                    if (avx2) Require(RunAvx(op, input, true, nullptr) == expected);
                    if (checkOnly) continue;
                    const size_t repeats = size >= 1048576 ? (index >= 10 ? 2 : 8) : size >= 4096 ? 32 : 512;
                    for (int sample = 0; sample < 9; ++sample)
                        for (int order = 0; order < (avx2 ? 2 : 1); ++order) {
                            const bool candidate = avx2 && (sample + order) % 2;
                            const Run run = candidate ? RunAvx : RunSse;
                            const auto warm = run(op, input, false, nullptr);
                            const size_t work = warm.values[0] + warm.bytes.size();
                            size_t checksum = 0;
                            const auto begin = std::chrono::steady_clock::now();
                            for (size_t repeat = 0; repeat < repeats; ++repeat) {
                                const auto value = run(op, input, false, nullptr);
                                checksum += value.values[0] + value.bytes.size();
                            }
                            const auto ns =
                                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin)
                                    .count() /
                                repeats;
                            Require(checksum == work * repeats);
                            std::cout << names[index] << ',' << size << ',' << input.size() << ',' << kind << ','
                                      << sample << ',' << candidate << ',' << ns << '\n';
                        }
                }
            }
        }
        Graphics(checkOnly, avx2);
        PROCESS_MEMORY_COUNTERS counters{};
        Require(GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) != FALSE);
        std::cerr << "avx2=" << avx2 << ",peak_working_set_bytes=" << counters.PeakWorkingSetSize << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
