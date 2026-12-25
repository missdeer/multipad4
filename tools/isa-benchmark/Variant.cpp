#include "Benchmark.h"
#include "SimdText.h"
#include "highway/Storage.h"
#include "SimdUtf8.h"
#include "SimdGraphics.h"
#include "Scintilla.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <intrin.h>
#include <memory>

namespace {
#include "Base64.inc"
#include "Html.inc"
#include "Fold.inc"
} // namespace

Result ISA_RUN(Operation operation, std::string_view text, bool verify, HBITMAP bitmap) {
    Result result;
    switch (operation) {
    case Operation::Ascii:
        result.values[0] = simd::IsAscii(text);
        break;
    case Operation::Eol: {
        const auto value = simd::AnalyzeLineEndings(text);
        std::copy(std::begin(value.linesCount), std::end(value.linesCount), result.values.begin());
        result.values[3] = value.totalLineCount;
        result.values[4] = value.iEOLMode;
        break;
    }
    case Operation::Characters:
    case Operation::Columns: {
        const auto value = simd::MeasureUtf8(text, 3, operation == Operation::Columns ? 4 : 0);
        result.values[0] = value.characters;
        result.values[1] = value.column;
        break;
    }
    case Operation::Utf16:
        result.values[0] = simd::DetectUtf16(text);
        break;
    case Operation::Indent:
        result.values[0] = simd::DetectIndentation(text);
        break;
    case Operation::Utf8Baseline:
        result.values[0] = simd::IsValidUtf8BaselineForTest(text);
        break;
    case Operation::Utf8Dispatch:
        result.values[0] = simd::IsValidUtf8(text);
        break;
    case Operation::Find:
        result.values[0] = text.find("Target42");
        break;
    case Operation::ReverseFind:
        result.values[0] = text.rfind("Target42");
        break;
    case Operation::FoldFind: {
        thread_local std::string folded;
        FoldAsciiInto(text, folded);
        result.values[0] = folded.find("target42");
        if (verify) result.bytes = folded;
        break;
    }
    case Operation::Base64:
        result.bytes = Encode(std::string(text), false);
        break;
    case Operation::Base64Url:
        result.bytes = Encode(std::string(text), true);
        break;
    case Operation::Decode:
        result.bytes = Decode(std::string(text));
        break;
    case Operation::Hex:
        result.bytes = Hex(text, SC_EOL_CRLF);
        break;
    case Operation::Html: {
        size_t length = text.size();
        const auto freeOutput = [](char* output) { HeapFree(GetProcessHeap(), 0, output); };
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): MapEntities receives the explicit byte count by reference.
        std::unique_ptr<char, decltype(freeOutput)> output(MapEntities<true>(text.data(), length, CP_UTF8), freeOutput);
        if (output) {
            result.bytes.assign(output.get(), length);
        } else
            result.bytes = text;
        break;
    }
    case Operation::Wide: {
        if (text.empty()) break;
        const int count =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (!count) throw std::runtime_error("Invalid UTF-8 conversion corpus");
        std::wstring wide(count, L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(),
                                count) != count)
            throw std::runtime_error("UTF-8 conversion failed");
        result.bytes.assign(reinterpret_cast<const char*>(wide.data()), wide.size() * sizeof(wchar_t));
        break;
    }
    case Operation::Swap: {
        if (text.size() % 2) throw std::runtime_error("Odd UTF-16 swap input");
        std::wstring wide(text.size() / 2, L'\0');
        for (size_t i = 0; i < wide.size(); ++i) {
            const auto a = static_cast<unsigned char>(text[2 * i]), b = static_cast<unsigned char>(text[2 * i + 1]);
            wide[i] = static_cast<wchar_t>((a << 8) | b);
        }
        result.bytes.assign(reinterpret_cast<const char*>(wide.data()), text.size());
        break;
    }
    case Operation::Interleave: {
        if (text.size() < 2 || text.size() % 2) throw std::runtime_error("Invalid planar input");
        const auto length = static_cast<Sci_Position>(text.size() / 2 - 1);
        result.bytes.resize(text.size());
        for (Sci_Position i = 0; i < length; ++i) {
            result.bytes[2 * i] = text[length + 1 + i];
            result.bytes[2 * i + 1] = text[i];
        }
        break;
    }
    case Operation::Blend:
        result.values[0] = simd::BitmapAlphaBlend(bitmap, RGB(11, 22, 33), 127);
        break;
    }
    return result;
}
