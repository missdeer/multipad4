// The Cocoa editor supplies an upstream Document, while our lexers expect
// notepad4's split buffer API, unsigned styles and keyword attributes.
#include <array>
#include <chrono>
#include <cstring>
#include <forward_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ScintillaTypes.h"
#include "ILoader.h"
#include "ILexer.h"
#include "Debugging.h"
#include "CharacterType.h"
#include "CharacterCategoryMap.h"
#include "Position.h"
#include "SplitVector.h"
#include "Partitioning.h"
#include "RunStyles.h"
#include "CellBuffer.h"
#include "PerLine.h"
#include "CharClassify.h"
#include "Decoration.h"
#include "CaseFolder.h"
#include "Document.h"

#define Scintilla NPScintilla
#include "scintilla/include/ILexer.h"
#include "scintilla/include/Scintilla.h"
#include "scintilla/lexlib/LexerModule.h"
#undef Scintilla

namespace
{
using Position = Sci_Position;
using Class = NPScintilla::CharacterClass;

class DocumentView final : public NPScintilla::IDocument
{
    Scintilla::Internal::Document* doc;
    mutable char style = 0;

  public:
    explicit DocumentView(Scintilla::IDocument* source) : doc(static_cast<Scintilla::Internal::Document*>(source))
    {
    }

    void GetBufferView(NPScintilla::SplitView& text, NPScintilla::SplitView& styles) const noexcept override
    {
        // Expose both sides of the gap. BufferPointer() would move the entire
        // tail of the document on every edit near the start.
        text.length = styles.length = doc->Length();
        text.source = doc;
        text.provider = [](const void* source, size_t position, size_t& available) noexcept -> const char*
        {
            auto* document = static_cast<Scintilla::Internal::Document*>(const_cast<void*>(source));
            const size_t length = document->Length();
            if (position >= length)
            {
                // notepad4 fold routines read a sentinel past the last line.
                available = 1;
                return "";
            }
            const size_t gap = document->GapPosition();
            available = (position < gap ? gap : length) - position;
            return document->RangePointer(position, available);
        };
        styles.source = this;
        styles.provider = [](const void* source, size_t position, size_t& available) noexcept -> const char*
        {
            const auto* view = static_cast<const DocumentView*>(source);
            available = 1;
            view->style = view->doc->StyleAt(position);
            return &view->style;
        };
    }
    Class GetCharacterClass(unsigned int ch) const noexcept override
    {
        using Original = Scintilla::Internal::CharacterClass;
        switch (doc->WordCharacterClass(ch))
        {
        case Original::space:
            return Class::space;
        case Original::newLine:
            return Class::newLine;
        case Original::punctuation:
            return Class::punctuation;
        default:
            return Class::word;
        }
    }
    int Version() const noexcept override
    {
        return doc->Version();
    }
    void SetErrorStatus(int s) noexcept override
    {
        doc->SetErrorStatus(s);
    }
    Position Length() const noexcept override
    {
        return doc->Length();
    }
    unsigned char StyleAt(Position p) const noexcept override
    {
        return doc->StyleAt(p);
    }
    Position LineFromPosition(Position p) const noexcept override
    {
        return doc->LineFromPosition(p);
    }
    Position LineStart(Position l) const noexcept override
    {
        return doc->LineStart(l);
    }
    int GetLevel(Position l) const noexcept override
    {
        return doc->GetLevel(l);
    }
    int SetLevel(Position l, int v) override
    {
        return doc->SetLevel(l, v);
    }
    int GetLineState(Position l) const noexcept override
    {
        return doc->GetLineState(l);
    }
    int SetLineState(Position l, int v) override
    {
        return doc->SetLineState(l, v);
    }
    void StartStyling(Position p) noexcept override
    {
        doc->StartStyling(p);
    }
    bool SetStyleFor(Position len, int s) override
    {
        return doc->SetStyleFor(len, s);
    }
    bool SetStyles(Position len, const unsigned char* s) override
    {
        return doc->SetStyles(len, reinterpret_cast<const char*>(s));
    }
    void DecorationSetCurrentIndicator(int i) noexcept override
    {
        doc->DecorationSetCurrentIndicator(i);
    }
    void DecorationFillRange(Position p, int v, Position n) override
    {
        doc->DecorationFillRange(p, v, n);
    }
    void ChangeLexerState(Position a, Position b) override
    {
        doc->ChangeLexerState(a, b);
    }
    int CodePage() const noexcept override
    {
        return doc->CodePage();
    }
    bool IsDBCSLeadByte(unsigned char c) const noexcept override
    {
        return doc->IsDBCSLeadByte(c);
    }
    const char* BufferPointer() noexcept override
    {
        return doc->BufferPointer();
    }
    int GetLineIndentation(Position l) const noexcept override
    {
        return doc->GetLineIndentation(l);
    }
    Position LineEnd(Position l) const noexcept override
    {
        return doc->LineEnd(l);
    }
    Position GetRelativePosition(Position p, Position n) const noexcept override
    {
        return doc->GetRelativePosition(p, n);
    }
    int GetCharacterAndWidth(Position p, Position* width) const noexcept override
    {
        return doc->GetCharacterAndWidth(p, width);
    }
};

class Lexer final : public Scintilla::ILexer5
{
    NPScintilla::ILexer5* impl;

  public:
    explicit Lexer(int language) : impl(Lexilla::LexerModule::Find(language)->Create())
    {
    }
    void Release() override
    {
        impl->Release();
        delete this;
    }
    void Lex(size_t start, Position length, int style, Scintilla::IDocument* source) override
    {
        DocumentView view(source);
        impl->Lex(start, length, style, &view);
    }
    void Fold(size_t start, Position length, int style, Scintilla::IDocument* source) override
    {
        DocumentView view(source);
        impl->Fold(start, length, style, &view);
    }
    Position WordListSet(int n, const char* words) override
    {
        return impl->WordListSet(n & 255, (n >> 8) & 3, words);
    }
    int Version() const override
    {
        return impl->Version();
    }
    const char* PropertyNames() override
    {
        return impl->PropertyNames();
    }
    int PropertyType(const char* key) override
    {
        return impl->PropertyType(key);
    }
    const char* DescribeProperty(const char* key) override
    {
        return impl->DescribeProperty(key);
    }
    Position PropertySet(const char* key, const char* value) override
    {
        return impl->PropertySet(key, value);
    }
    const char* DescribeWordListSets() override
    {
        return impl->DescribeWordListSets();
    }
    void* PrivateCall(int op, void* ptr) override
    {
        return impl->PrivateCall(op, ptr);
    }
    int LineEndTypesSupported() override
    {
        return impl->LineEndTypesSupported();
    }
    int AllocateSubStyles(int base, int count) override
    {
        return impl->AllocateSubStyles(base, count);
    }
    int SubStylesStart(int base) override
    {
        return impl->SubStylesStart(base);
    }
    int SubStylesLength(int base) override
    {
        return impl->SubStylesLength(base);
    }
    int StyleFromSubStyle(int style) override
    {
        return impl->StyleFromSubStyle(style);
    }
    int PrimaryStyleFromStyle(int style) override
    {
        return impl->PrimaryStyleFromStyle(style);
    }
    void FreeSubStyles() override
    {
        impl->FreeSubStyles();
    }
    void SetIdentifiers(int style, const char* s) override
    {
        impl->SetIdentifiers(style, s);
    }
    int DistanceToSecondaryStyles() override
    {
        return impl->DistanceToSecondaryStyles();
    }
    const char* GetSubStyleBases() override
    {
        return impl->GetSubStyleBases();
    }
    int NamedStyles() override
    {
        return impl->NamedStyles();
    }
    const char* NameOfStyle(int style) override
    {
        return impl->NameOfStyle(style);
    }
    const char* TagsOfStyle(int style) override
    {
        return impl->TagsOfStyle(style);
    }
    const char* DescriptionOfStyle(int style) override
    {
        return impl->DescriptionOfStyle(style);
    }
    const char* GetName() override
    {
        return impl->GetName();
    }
    int GetIdentifier() override
    {
        return impl->GetIdentifier();
    }
    const char* PropertyGet(const char* key) override
    {
        return impl->PropertyGet(key);
    }
};
} // namespace

extern "C" intptr_t MPCreateLexer(int language)
{
    return reinterpret_cast<intptr_t>(new Lexer(language));
}

#include "scintilla/include/LaTeXInput.h"

extern "C" uint32_t MPLaTeX(const char* sequence, size_t length)
{
    if (!length || length >= MaxLaTeXInputBufferLength || (sequence[0] == ':' && length < 3))
    {
        return 0;
    }
    return GetLaTeXInputUnicodeCharacter(sequence, length);
}
