#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cassert>
#include <stdexcept>
#include <memory>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include "ScintillaTypes.h"
#include "ILexer.h"
#include "Debugging.h"
#include "VectorISA.h"
#include "Position.h"
#include "SplitVector.h"
#include "CellBuffer.h"

static void CheckInsertion(bool large, std::string_view insertion, bool unicode = false)
{
    using namespace Scintilla;
    const std::string initial = "a\r\nb";
    for (size_t position = 0; position <= initial.size(); ++position)
    {
        Internal::CellBuffer buffer(false, large);
        if (unicode)
        {
            buffer.SetUTF8Substance(true);
            buffer.SetLineEndTypes(LineEndType::Unicode);
        }
        bool sequence = false;
        buffer.InsertString(0, initial.data(), initial.size(), sequence);
        buffer.DeleteUndoHistory();
        buffer.InsertString(position, insertion.data(), insertion.size(), sequence);
        auto edited = initial;
        edited.insert(position, insertion);
        const auto verify = [&](const std::string& expected)
        {
            std::string actual(buffer.Length(), '\0');
            buffer.GetCharRange(actual.data(), 0, buffer.Length());
            if (actual != expected)
            {
                throw std::runtime_error("Insertion changed document bytes");
            }
            Sci::Line lines = 1;
            std::string_view rest = expected;
            while (!rest.empty())
            {
                size_t length = 0;
                if (rest.starts_with("\r\n") || (unicode && rest.starts_with("\xc2\x85")))
                {
                    length = 2;
                }
                else if (rest.front() == '\r' || rest.front() == '\n')
                {
                    length = 1;
                }
                else if (unicode && (rest.starts_with("\xe2\x80\xa8") || rest.starts_with("\xe2\x80\xa9")))
                {
                    length = 3;
                }
                rest.remove_prefix(length ? length : 1);
                if (length && buffer.LineStart(lines++) != static_cast<Sci::Position>(expected.size() - rest.size()))
                {
                    throw std::runtime_error("Insertion line start mismatch");
                }
            }
            if (buffer.Lines() != lines)
            {
                throw std::runtime_error("Insertion line count mismatch");
            }
        };
        verify(edited);
        for (int steps = buffer.StartUndo(); steps > 0; --steps)
        {
            buffer.PerformUndoStep();
        }
        verify(initial);
        for (int steps = buffer.StartRedo(); steps > 0; --steps)
        {
            buffer.PerformRedoStep();
        }
        verify(edited);
    }
}

// Exercise line scanning/indexing directly, independently of the editor host.
int main() {
    bool passed = true;
    for (bool large : {false, true}) {
        for (const int boundary : {16, 32, 64, 128, 192, 256, 512})
        {
            for (int offset = -1; offset <= 1; ++offset)
            {
                const std::string prefix(boundary + offset - 1, 'x');
                CheckInsertion(large, prefix + "\r\n");
                CheckInsertion(large, "\n" + prefix + "\r\n" + std::string(512, '\n') + "\r");
            }
        }
        CheckInsertion(large, std::string(256, '\n') + "\xe2\x80\xa8\xe2\x80\xa9\xc2\x85", true);
        for (const char* ending : {"\n", "\r\n", "\r"}) {
            for (size_t repeat = 1; repeat <= 512; ++repeat) {
                std::string text;
                const std::string line = std::string("alpha ") + "\xE4\xB8\xAD" + ending;
                for (size_t index = 0; index < repeat; ++index) text += line;
                text += "last";
                Scintilla::Internal::CellBuffer buffer(false, large);
                bool sequence = false;
                buffer.InsertString(0, text.data(), text.size(), sequence);
                const auto count = buffer.Lines();
                const auto last = buffer.LineStart(repeat);
                if (count != static_cast<Sci::Position>(repeat + 1) ||
                    last != static_cast<Sci::Position>(repeat * line.size())) {
                    std::fprintf(stderr, "Line index: large=%d EOL=%u repeat=%zu lines=%lld expected=%zu last=%lld expected=%zu\n",
                        large, static_cast<unsigned char>(*ending), repeat, static_cast<long long>(count), repeat + 1,
                        static_cast<long long>(last), repeat * line.size());
                    passed = false;
                    break;
                }
            }
        }
    }
    return passed ? 0 : 1;
}
