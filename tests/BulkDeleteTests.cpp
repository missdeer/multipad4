#include <cstddef>
#include <cstdint>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <memory>
#include <vector>
#include <forward_list>
#include <algorithm>
#include <string>
#include <random>
#include <chrono>
#include <source_location>
#include <windows.h>
#include <psapi.h>
#include "Scintilla.h"
#include "ScintillaTypes.h"
#include "ILexer.h"
#include "Debugging.h"
#include "VectorISA.h"
#include "Position.h"
#include "SplitVector.h"
#include "CellBuffer.h"
#include "PerLine.h"

using namespace Scintilla;
using namespace Scintilla::Internal;
char* EditMapTextCase(int, const char*, size_t&, unsigned int) noexcept { std::terminate(); }
static std::string context;
static void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Bulk deletion regression at line " + std::to_string(where.line()) + " " + context);
}

static void Compare(CellBuffer& actual, const std::string& text, bool unicode, bool index, bool large) {
    CellBuffer fresh(true, large);
    fresh.SetUTF8Substance(true);
    fresh.SetLineEndTypes(unicode ? LineEndType::Unicode : LineEndType::Default);
    bool sequence = false;
    fresh.InsertString(0, text.data(), text.size(), sequence);
    if (index) fresh.AllocateLineCharacterIndex(LineCharacterIndexType::Utf16 | LineCharacterIndexType::Utf32);
    if (actual.Length() != fresh.Length() || actual.Lines() != fresh.Lines()) {
        std::fprintf(stderr, "length %lld/%lld lines %lld/%lld\n", static_cast<long long>(actual.Length()), static_cast<long long>(fresh.Length()), static_cast<long long>(actual.Lines()), static_cast<long long>(fresh.Lines()));
        Require(false);
    }
    std::string bytes(text.size(), '\0');
    actual.GetCharRange(bytes.data(), 0, actual.Length());
    Require(bytes == text);
    for (Sci::Line line = 0; line <= actual.Lines(); ++line) {
        Require(actual.LineStart(line) == fresh.LineStart(line));
        if (index) {
            Require(actual.IndexLineStart(line, LineCharacterIndexType::Utf16) == fresh.IndexLineStart(line, LineCharacterIndexType::Utf16));
            Require(actual.IndexLineStart(line, LineCharacterIndexType::Utf32) == fresh.IndexLineStart(line, LineCharacterIndexType::Utf32));
        }
    }

}

static void Regression() {
    const std::string original = "\r\n\nab\r\ncd\ref\ngh\r\n\r\n\xC2\x85\xE2\x80\xA8\xE2\x80\xA9\xF0\x9F\x98\x80\xFF";
    for (bool large : {false, true}) for (bool unicode : {false, true}) for (bool index : {false, true}) {
        for (size_t begin = 0; begin <= original.size(); ++begin) for (size_t end = begin; end <= original.size(); ++end) {
            context = std::to_string(large) + "," + std::to_string(unicode) + "," + std::to_string(index) + "," + std::to_string(begin) + "," + std::to_string(end);
            CellBuffer buffer(true, large);
            buffer.SetUTF8Substance(true);
            buffer.SetLineEndTypes(unicode ? LineEndType::Unicode : LineEndType::Default);
            bool sequence = false;
            buffer.InsertString(0, original.data(), original.size(), sequence);
            if (index) buffer.AllocateLineCharacterIndex(LineCharacterIndexType::Utf16 | LineCharacterIndexType::Utf32);
            buffer.DeleteUndoHistory();
            buffer.SetSavePoint();
            buffer.SetStyleFor(0, buffer.Length(), 7);
            if (begin != end) buffer.DeleteChars(begin, end - begin, sequence);
            context += " delete";
            Compare(buffer, original.substr(0, begin) + original.substr(end), unicode, index, large);
            for (Sci::Position position = 0; position < buffer.Length(); ++position) Require(buffer.StyleAt(position) == 7);
            if (begin != end) {
                for (int count = buffer.StartUndo(); count > 0; --count) buffer.PerformUndoStep();
                context += " undo";
                Compare(buffer, original, unicode, index, large);
                Require(buffer.IsSavePoint());
                for (int count = buffer.StartRedo(); count > 0; --count) buffer.PerformRedoStep();
                context += " redo";
                Compare(buffer, original.substr(0, begin) + original.substr(end), unicode, index, large);
            }
        }
    }
    for (Sci::Line start = 1; start < 20; ++start) for (Sci::Line count = 1; count < 20 - start; ++count) {
        LineMarkers markers, referenceMarkers;
        LineLevels levels, referenceLevels;
        LineState states, referenceStates;
        LineAnnotation annotations, referenceAnnotations;
        LineTabstops tabs, referenceTabs;
        for (Sci::Line line = 0; line < 20; ++line) {
            markers.AddMark(line, static_cast<int>(line % 8), 20);
            referenceMarkers.AddMark(line, static_cast<int>(line % 8), 20);
            const int level = static_cast<int>(FoldLevel::Base) | ((line % 2) ? static_cast<int>(FoldLevel::HeaderFlag) : 0);
            levels.SetLevel(line, level, 20); referenceLevels.SetLevel(line, level, 20);
            states.SetLineState(line, static_cast<int>(line), 20); referenceStates.SetLineState(line, static_cast<int>(line), 20);
            annotations.SetText(line, std::to_string(line).c_str()); referenceAnnotations.SetText(line, std::to_string(line).c_str());
            tabs.AddTabstop(line, static_cast<int>(line + 1)); referenceTabs.AddTabstop(line, static_cast<int>(line + 1));
        }
        markers.RemoveLines(start, count); levels.RemoveLines(start, count); states.RemoveLines(start, count);
        annotations.RemoveLines(start, count); tabs.RemoveLines(start, count);
        for (Sci::Line n = 0; n < count; ++n) {
            referenceMarkers.RemoveLine(start); referenceLevels.RemoveLine(start); referenceStates.RemoveLine(start);
            referenceAnnotations.RemoveLine(start); referenceTabs.RemoveLine(start);
        }
        for (Sci::Line line = 0; line < 20 - count; ++line) {
            Require(markers.MarkValue(line) == referenceMarkers.MarkValue(line));
            Require(levels.GetLevel(line) == referenceLevels.GetLevel(line));
            Require(states.GetLineState(line) == referenceStates.GetLineState(line));
            Require(annotations.Length(line) == referenceAnnotations.Length(line));
            if (annotations.Length(line)) Require(std::memcmp(annotations.Text(line), referenceAnnotations.Text(line), annotations.Length(line)) == 0);
            Require(tabs.GetNextTabstop(line, 0) == referenceTabs.GetNextTabstop(line, 0));
        }
        for (int handle = 1; handle <= 20; ++handle) Require(markers.LineFromHandle(handle) == referenceMarkers.LineFromHandle(handle));
    }
    std::string manyLines;
    for (int line = 0; line < 100002; ++line) manyLines += "alpha beta\r\n";
    for (bool large : {false, true}) {
        CellBuffer buffer(true, large);
        bool sequence = false;
        buffer.InsertString(0, manyLines.data(), manyLines.size(), sequence);
        buffer.DeleteChars(1, manyLines.size() - 2, sequence);
        Compare(buffer, manyLines.substr(0, 1) + manyLines.substr(manyLines.size() - 1), false, false, large);
    }
}

int main(int argc, char**) {
    try {
        if (argc == 1) { Regression(); return 0; }
        Require(Scintilla_RegisterClasses(GetModuleHandleW(nullptr)) != 0);
        HWND editor = CreateWindowExW(0, L"Scintilla", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(editor != nullptr);
        const auto send = [editor](UINT message, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(editor, message, w, l); };
        for (int scenario = 0; scenario < 3; ++scenario) {
            std::string text;
            if (scenario == 0) text.assign(8 * 1024 * 1024 + 2, 'x');
            else if (scenario == 1) { for (int i = 0; i < 100002; ++i) text += "alpha beta\r\n"; }
            else text = "ordinary short line\r\nsecond line";
            for (int round = 0; round < 9; ++round) {
                send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
                send(SCI_EMPTYUNDOBUFFER);
                send(SCI_SETSEL, 1, text.size() - 1);
                const auto start = std::chrono::steady_clock::now();
                send(SCI_CLEAR);
                const auto deleted = std::chrono::steady_clock::now();
                Require(send(SCI_GETLENGTH) == 2);
                send(SCI_UNDO);
                const auto undone = std::chrono::steady_clock::now();
                Require(send(SCI_GETLENGTH) == static_cast<LRESULT>(text.size()));
                send(SCI_REDO);
                const auto redone = std::chrono::steady_clock::now();
                Require(send(SCI_GETLENGTH) == 2);
                const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
                PROCESS_MEMORY_COUNTERS memory{};
                GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
                std::printf("%d,%d,%.6f,%.6f,%.6f,%zu\n", scenario, round, ms(start, deleted), ms(deleted, undone), ms(undone, redone), memory.PeakPagefileUsage);
            }
        }
        DestroyWindow(editor);
        Scintilla_ReleaseResources();
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
