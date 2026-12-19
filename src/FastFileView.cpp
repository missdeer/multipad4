#include "FastFileView.h"
#include "EditorDocument.h"
#include "ILoader.h"
#include "SimdText.h"
#include "StyleManager.h"
#include "resource.h"
#include "EditClipboard.h"
#include <algorithm>
#include <stdexcept>
#include <utility>
namespace
{
constexpr size_t WindowBytes = 128 * 1024, LookBehind = 32 * 1024;
constexpr int ScrollRange = 1000000;
constexpr UINT TaskCompleted = WM_APP + 0x270;
bool Utf16(files::Encoding e)
{
    return e == files::Encoding::Utf16LE || e == files::Encoding::Utf16BE || e == files::Encoding::Utf16LEPlain ||
           e == files::Encoding::Utf16BEPlain;
}
bool Utf8(files::Encoding e)
{
    return e == files::Encoding::Utf8 || e == files::Encoding::Utf8Bom;
}
unsigned Unit(std::string_view bytes, size_t i, files::Encoding e)
{
    auto a = static_cast<unsigned char>(bytes[i]);
    if (!Utf16(e))
    {
        return a;
    }
    auto b = static_cast<unsigned char>(bytes[i + 1]);
    return e == files::Encoding::Utf16LE || e == files::Encoding::Utf16LEPlain ? a | (b << 8) : (a << 8) | b;
}
} // namespace
FastFileView::FastFileView(EditorDocument& d, const std::filesystem::path& path, const files::ReadOptions& readOptions,
                           std::optional<files::Encoding> selected, bool deleteOnClose)
    : document(d), options(readOptions), forced(selected)
{
    auto file = std::make_shared<files::MappedFile>(path, nullptr, true, deleteOnClose);
    const auto sample = file->Read(0, 4096 + files::SampleLookahead);
    std::string signature;
    if (forced)
    {
        encoding = *forced;
    }
    else if (sample.starts_with("\xFF\xFE"))
    {
        encoding = files::Encoding::Utf16LE;
    }
    else if (sample.starts_with("\xFE\xFF"))
    {
        encoding = files::Encoding::Utf16BE;
    }
    else if (sample.starts_with("\xEF\xBB\xBF"))
    {
        encoding = files::Encoding::Utf8Bom;
    }
    else
    {
        encoding = files::DetectSample(sample, sample.size() == file->Size(), options).encoding;
    }
    if (Utf8(encoding) && sample.starts_with("\xEF\xBB\xBF"))
    {
        signature = "\xEF\xBB\xBF";
    }
    if ((encoding == files::Encoding::Utf16LE || encoding == files::Encoding::Utf16LEPlain) &&
        sample.starts_with("\xFF\xFE"))
    {
        signature = "\xFF\xFE";
    }
    if ((encoding == files::Encoding::Utf16BE || encoding == files::Encoding::Utf16BEPlain) &&
        sample.starts_with("\xFE\xFF"))
    {
        signature = "\xFE\xFF";
    }
    const auto page = files::CodePage(encoding);
    if (!Utf16(encoding) && (page == CP_UTF7 || page == 50220 || page == 50221 || page == 50222))
    {
        throw std::runtime_error("This encoding requires the full editor.");
    }
    leadTable.Bind(page);
    directPositions = Utf8(encoding) || (!Utf16(encoding) && page == CP_UTF8);
    indexedPositions = Utf16(encoding) || leadTable.isGb18030 || leadTable.maxCharSize == 1 || leadTable.hasLeadBytes;
    model = std::make_unique<large::Document>(file, encoding, signature);
    const auto attributes = GetFileAttributesW(path.c_str());
    readOnly = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY);
}
void FastFileView::ReleaseBuffers() noexcept
{
    for (auto*& buffer : docBuffers)
    {
        if (buffer)
        {
            buffer->Release();
            buffer = nullptr;
        }
    }
    activeBuffer = 0;
}
FastFileView::~FastFileView()
{
    CancelTask();
    ReleaseBuffers();
    if (::IsWindow(document.hwnd))
    {
        RemoveWindowSubclass(document.hwnd, EditorProc, reinterpret_cast<UINT_PTR>(this));
    }
    if (::IsWindow(window))
    {
        DestroyWindow(window);
    }
}
std::string FastFileView::Encode(std::string_view text) const
{
    auto plain = encoding;
    if (plain == files::Encoding::Utf8Bom)
    {
        plain = files::Encoding::Utf8;
    }
    if (plain == files::Encoding::Utf16LE)
    {
        plain = files::Encoding::Utf16LEPlain;
    }
    if (plain == files::Encoding::Utf16BE)
    {
        plain = files::Encoding::Utf16BEPlain;
    }
    return files::Encode({std::string(text), plain});
}
std::string FastFileView::Decode(std::string_view raw) const
{
    return files::Decode(raw, encoding, false).utf8;
}
std::vector<FastFileView::ViewPosition> FastFileView::Positions(std::string_view raw, std::string_view text) const
{
    std::vector<ViewPosition> result;
    if (directPositions || !indexedPositions)
    {
        return result;
    }
    result.reserve(raw.size() / (Utf16(encoding) ? 2 : 1) + 1);
    size_t native = 0, utf8 = 0;
    result.push_back({0, 0});
    while (native < raw.size() && utf8 < text.size())
    {
        size_t width = 1;
        if (Utf16(encoding))
        {
            const auto c = Unit(raw, native, encoding);
            width = c >= 0xD800 && c <= 0xDBFF ? 4 : 2;
        }
        else
        {
            width = leadTable.CharWidth(raw, native);
        }
        native += width;
        ++utf8;
        while (utf8 < text.size() && (static_cast<BYTE>(text[utf8]) & 0xC0) == 0x80)
        {
            ++utf8;
        }
        result.push_back({static_cast<uint32_t>(native), static_cast<uint32_t>(utf8)});
    }
    if (native != raw.size() || utf8 != text.size())
    {
        throw std::runtime_error("Invalid viewport character boundaries.");
    }
    return result;
}
size_t FastFileView::NativePosition(size_t utf8) const
{
    utf8 = (std::min)(utf8, viewText.size());
    if (directPositions)
    {
        return utf8;
    }
    // shortcut: unusual multibyte code pages retain prefix conversion until their boundary rules are indexed.
    if (!indexedPositions)
    {
        return files::EncodedByteLength(std::string_view(viewText).substr(0, utf8), encoding, false);
    }
    auto found = std::lower_bound(positions.begin(), positions.end(), utf8,
                                  [](const auto& p, size_t value)
                                  {
                                      return p.utf8 < value;
                                  });
    if (found == positions.end() || found->utf8 != utf8)
    {
        throw std::runtime_error("Viewport edit is not on a character boundary.");
    }
    return found->native;
}
size_t FastFileView::Utf8Position(size_t native) const
{
    if (directPositions)
    {
        return native;
    }
    if (!indexedPositions)
    {
        return Decode(model->Read(begin, native)).size();
    }
    auto found = std::lower_bound(positions.begin(), positions.end(), native,
                                  [](const auto& p, size_t value)
                                  {
                                      return p.native < value;
                                  });
    if (found == positions.end() || found->native != native)
    {
        throw std::runtime_error("Viewport selection is not on a character boundary.");
    }
    return found->utf8;
}
void FastFileView::UpdatePositions(size_t first, size_t last, std::string_view raw, std::string_view text)
{
    if (directPositions || !indexedPositions)
    {
        return;
    }
    const auto nativeFirst = NativePosition(first), nativeLast = NativePosition(last);
    auto inserted = raw.empty() ? std::vector<ViewPosition>{{0, 0}} : Positions(raw, text);
    auto from = std::upper_bound(positions.begin(), positions.end(), first,
                                 [](size_t value, const auto& p)
                                 {
                                     return value < p.utf8;
                                 });
    auto to = std::upper_bound(from, positions.end(), last,
                               [](size_t value, const auto& p)
                               {
                                   return value < p.utf8;
                               });
    const auto index = static_cast<size_t>(from - positions.begin());
    positions.erase(from, to);
    for (size_t i = index; i < positions.size(); ++i)
    {
        positions[i].native = static_cast<uint32_t>(positions[i].native - (nativeLast - nativeFirst) + raw.size());
        positions[i].utf8 = static_cast<uint32_t>(positions[i].utf8 - (last - first) + text.size());
    }
    for (auto& p : inserted)
    {
        p.native += static_cast<uint32_t>(nativeFirst);
        p.utf8 += static_cast<uint32_t>(first);
    }
    positions.insert(positions.begin() + index, inserted.begin() + 1, inserted.end());
}
large::Selection FastFileView::Selection() const
{
    if (extendedSelection)
    {
        return *extendedSelection;
    }
    const auto caret = static_cast<size_t>(document.Send(SCI_GETCURRENTPOS)),
               anchor = static_cast<size_t>(document.Send(SCI_GETANCHOR));
    const auto nativeCaret = begin + NativePosition(caret);
    return {nativeCaret, caret == anchor ? nativeCaret : begin + NativePosition(anchor)};
}
void FastFileView::RestoreSelection(large::Selection selection, bool mounted)
{
    auto caret = (std::min)(selection.caret, Size()), anchor = (std::min)(selection.anchor, Size());
    if (!mounted && (caret < begin || caret > end || anchor < begin || anchor > end))
    {
        Seek((std::min)(caret, anchor));
    }
    extendedSelection.reset();
    auto position = [&](large::Position offset)
    {
        offset = (std::clamp)(offset, begin, end);
        return Utf8Position(static_cast<size_t>(offset - begin));
    };
    const auto utf8Caret = position(caret);
    document.Send(SCI_SETSEL, anchor == caret ? utf8Caret : position(anchor), utf8Caret);
    document.Send(SCI_SCROLLCARET);
    if (caret < begin || caret > end || anchor < begin || anchor > end)
    {
        extendedSelection = large::Selection{caret, anchor};
    }
}
void FastFileView::UpdateGuiFont(UINT dpi)
{
    if (guiFont.Update(dpi))
    {
        guiFont.Apply(label);
        guiFont.Apply(button);
    }
}
void FastFileView::Attach()
{
    HWND parent = GetParent(document.hwnd);
    if (document.fastView)
    {
        parent = GetParent(document.fastView->Window());
    }
    WNDCLASSW cls{};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"MultiPad4.FastFileView";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&cls);
    window = CreateWindowExW(0, cls.lpszClassName, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_VSCROLL, 0, 0, 1, 1, parent,
                             nullptr, cls.hInstance, this);
    if (!window)
    {
        throw std::runtime_error("Cannot create Fast View.");
    }
    label = CreateWindowExW(0, L"STATIC", L"Large file · Editable on demand", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0,
                            0, 1, 1, window, nullptr, cls.hInstance, nullptr);
    button = CreateWindowExW(0, L"BUTTON", L"Full editor...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 1, 1, window,
                             reinterpret_cast<HMENU>(ID_LOAD_FOR_EDITING), cls.hInstance, nullptr);
    UpdateGuiFont(GetDpiForWindow(window));
    struct PauseExisting
    {
        FastFileView* existing;
        bool previous = false;
        explicit PauseExisting(FastFileView* view) : existing(view), previous(view ? view->loading : false)
        {
            if (existing)
            {
                existing->loading = true;
            }
        }
        ~PauseExisting()
        {
            if (existing)
            {
                existing->loading = previous;
            }
        }
    } pauseExisting{document.fastView.get()};
    // Prepare the prefix before reparenting or replacing an existing viewport.
    Seek(0);
    SetParent(document.hwnd, window);
    SetWindowSubclass(document.hwnd, EditorProc, reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this));
    ShowWindow(document.hwnd, SW_SHOW);
    Layout();
    UpdateBar();
}
void FastFileView::Seek(unsigned long long offset, bool bottom, const large::Selection* target)
{
    if (!model)
    {
        return;
    }
#ifdef MULTIPAD4_TESTING
    ++SeekTestHooks::seekCalls;
#endif
    const auto requested = offset;
    offset = (std::min)(offset, Size());
    if (offset == Size())
    {
        offset = Size() > WindowBytes / 2 ? Size() - WindowBytes / 2 : 0;
    }
    auto start = offset > LookBehind ? offset - LookBehind : 0;
    const size_t unit = Utf16(encoding) ? 2 : 1;
    if (unit == 2)
    {
        start &= ~1ULL;
    }
    auto bytes = model->Read(start, WindowBytes + LookBehind + 8);
    size_t first = 0;
    for (size_t i = 0; i + unit <= bytes.size() && start + i < offset; i += unit)
    {
        const auto c = Unit(bytes, i, encoding);
        if (c == '\n' || (c == '\r' && (i + 2 * unit > bytes.size() || Unit(bytes, i + unit, encoding) != '\n')))
        {
            first = i + unit;
        }
    }
    // An oversized line is represented by bounded fragments, never scanned to EOF.
    if (!first && start)
    {
        first = static_cast<size_t>(offset - start) / unit * unit;
    }
    if (Utf8(encoding))
    {
        while (first < bytes.size() && (static_cast<unsigned char>(bytes[first]) & 0xC0) == 0x80)
        {
            ++first;
        }
    }
    if (unit == 2 && first + 2 <= bytes.size())
    {
        const auto c = Unit(bytes, first, encoding);
        if (c >= 0xDC00 && c <= 0xDFFF)
        {
            first += 2;
        }
    }
    auto count = (std::min)(WindowBytes, bytes.size() - first);
    count -= count % unit;
    size_t lastBreak = 0;
    for (size_t i = first; i + unit <= first + count; i += unit)
    {
        auto c = Unit(bytes, i, encoding);
        if (c == '\n' || (c == '\r' && (i + 2 * unit > bytes.size() || Unit(bytes, i + unit, encoding) != '\n')))
        {
            lastBreak = i + unit - first;
        }
    }
    if (start + first + count < Size())
    {
        if (lastBreak)
        {
            count = lastBreak;
        }
        else if (Utf8(encoding))
        {
            while (count && (static_cast<unsigned char>(bytes[first + count]) & 0xC0) == 0x80)
            {
                --count;
            }
        }
        else if (unit == 2 && count)
        {
            auto c = Unit(bytes, first + count - 2, encoding);
            if (c >= 0xD800 && c <= 0xDBFF)
            {
                count -= 2;
            }
        }
    }
    if (!Utf8(encoding) && unit == 1)
    {
        const auto page = files::CodePage(encoding);
        leadTable.Bind(page);
        if (leadTable.maxCharSize > 1)
        {
            bool lineBoundary = start + first == 0 || (first && (bytes[first - 1] == '\r' || bytes[first - 1] == '\n'));
            if (!lineBoundary)
            {
                throw std::runtime_error("Load for editing to navigate inside a very long multibyte line.");
            }
            if ((leadTable.hasLeadBytes || (leadTable.isGb18030 && start + first + count < Size())) &&
                !(leadTable.isAsciiCompatible && simd::IsAscii(std::string_view(bytes).substr(first, count))))
            {
                const std::string_view tailView(bytes.data() + first, bytes.size() - first);
                for (size_t pos = 0; pos < count;)
                {
                    const size_t length = leadTable.CharWidth(tailView, pos);
                    if (pos + length > count)
                    {
                        count = pos;
                        break;
                    }
                    pos += length;
                }
            }
        }
    }
    // Redirect a distant replacement selection before mounting the intermediate excerpt.
    if (target)
    {
        const auto lower = (std::min)(target->caret, target->anchor);
        const auto upper = (std::max)(target->caret, target->anchor);
        if (requested != lower && (lower < start + first || upper > start + first + count))
        {
            Seek(lower, false, target);
            return;
        }
    }
#ifdef MULTIPAD4_TESTING
    if (std::exchange(SeekTestHooks::failSeekDecode, false))
    {
        throw std::runtime_error("Injected FastFileView decode failure.");
    }
#endif
    auto decoded = Decode(std::string_view(bytes).substr(first, count));
    auto decodedPositions = Positions(std::string_view(bytes).substr(first, count), decoded);
    if (target && indexedPositions && !directPositions)
    {
        for (const auto endpoint : {target->anchor, target->caret})
        {
            if (endpoint >= start + first && endpoint <= start + first + count &&
                !std::ranges::binary_search(decodedPositions, endpoint - (start + first), {}, &ViewPosition::native))
            {
                throw std::runtime_error("Viewport selection is not on a character boundary.");
            }
        }
    }

    const bool previousLoading = loading;
    loading = true;
    struct Reset
    {
        bool& value;
        bool previous;
        ~Reset()
        {
            value = previous;
        }
    } reset{loading, previousLoading};

    const auto oldStyle = document.style;
    const auto oldLanguage = document.language;
    const auto oldEdgeMode = document.edgeMode;
    const auto oldEncoding = document.encoding;
    const auto oldEncodingDirty = document.encodingDirty;
    ++document.style.revision;

    auto restoreState = [&]() noexcept
    {
        document.style = oldStyle;
        document.language = oldLanguage;
        document.edgeMode = oldEdgeMode;
        document.encoding = oldEncoding;
        document.encodingDirty = oldEncodingDirty;
    };

    struct DocumentReference
    {
        const EditorDocument& editor;
        LRESULT value = 0;
        ~DocumentReference()
        {
            if (value)
            {
                editor.Send(SCI_RELEASEDOCUMENT, 0, value);
            }
        }
    };

    const auto oldDocument = document.Send(SCI_GETDOCPOINTER);
    const auto tabWidth = document.Send(SCI_GETTABWIDTH);
    const auto indent = document.Send(SCI_GETINDENT);
    const auto useTabs = document.Send(SCI_GETUSETABS);
    const auto eolMode = document.Send(SCI_GETEOLMODE);
    const auto targetEolMode =
        !lexerConfigured ? static_cast<LRESULT>(simd::AnalyzeLineEndings(decoded, static_cast<int>(eolMode)).iEOLMode)
                         : eolMode;
    const auto oldPosition = document.Send(SCI_GETCURRENTPOS), oldAnchor = document.Send(SCI_GETANCHOR);
    const auto oldFirstLine = document.Send(SCI_GETFIRSTVISIBLELINE), oldXOffset = document.Send(SCI_GETXOFFSET);
    document.Send(SCI_ADDREFDOCUMENT, 0, oldDocument);
    DocumentReference retained{document, oldDocument};

    auto rollbackMounted = [&]() noexcept
    {
        restoreState();
        document.Send(SCI_SETDOCPOINTER, 0, oldDocument);
        try
        {
            ConfigureDocumentStyle(document);
        }
        catch (...)
        {
        }
        document.Send(SCI_SETSEL, oldAnchor, oldPosition);
        document.Send(SCI_SETFIRSTVISIBLELINE, oldFirstLine);
        document.Send(SCI_SETXOFFSET, oldXOffset);
    };

    auto configureOnce = [&]()
    {
        if (!lexerConfigured)
        {
            document.encoding = encoding;
            document.ConfigureLexer();
            document.Send(SCI_SETMARGINWIDTHN, 0, 0);
            document.Send(SCI_SETVSCROLLBAR, FALSE);
            document.Send(SCI_SETWRAPMODE, SC_WRAP_NONE);
            lexerConfigured = true;
        }
    };

#ifdef MULTIPAD4_TESTING
    if (SeekTestHooks::strategy == SeekStrategy::Baseline)
    {
        struct WindowOwner
        {
            HWND value = nullptr;
            ~WindowOwner()
            {
                if (value)
                {
                    ::DestroyWindow(value);
                }
            }
        } staging{CreateWindowExW(0, L"Scintilla", nullptr, WS_CHILD, 0, 0, 1, 1, document.hwnd, nullptr,
                                  GetModuleHandleW(nullptr), nullptr)};
        if (!staging.value)
        {
            restoreState();
            throw std::runtime_error("Cannot create a staging editor; the current document was retained.");
        }
        ++EditorDocument::LoadTestHooks::stagingWindowCreations;
        auto stage = [&](UINT message, WPARAM w = 0, LPARAM l = 0)
        {
            return ::SendMessageW(staging.value, message, w, l);
        };
        const int docOptions = SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE;
        auto stagedDocument = stage(SCI_CREATEDOCUMENT, decoded.size(), docOptions);
        if (!stagedDocument)
        {
            restoreState();
            throw std::runtime_error("Cannot allocate the document; the current document was retained.");
        }
        ++EditorDocument::LoadTestHooks::documentAllocations;
        stage(SCI_SETDOCPOINTER, 0, stagedDocument);
        stage(SCI_RELEASEDOCUMENT, 0, stagedDocument);
        stage(SCI_SETCODEPAGE, SC_CP_UTF8);
        stage(SCI_SETUNDOCOLLECTION, FALSE);
        stage(SCI_SETSTATUS, SC_STATUS_OK);
        stage(SCI_SETMODEVENTMASK, SC_MOD_NONE);
        if (std::exchange(SeekTestHooks::failSeekLoad, false))
        {
            restoreState();
            throw std::runtime_error("Injected FastFileView load failure.");
        }
        if (!decoded.empty())
        {
            stage(SCI_APPENDTEXT, decoded.size(), reinterpret_cast<LPARAM>(decoded.data()));
        }
        const auto status = stage(SCI_GETSTATUS);
        if ((status != SC_STATUS_OK && status < SC_STATUS_WARN_START) ||
            stage(SCI_GETLENGTH) != static_cast<LRESULT>(decoded.size()))
        {
            restoreState();
            throw std::runtime_error("The complete document could not be loaded; the current document was retained.");
        }
        stage(SCI_SETMODEVENTMASK, SC_MODEVENTMASKALL);
        stage(SCI_SETSAVEPOINT);
        document.Send(SCI_SETDOCPOINTER, 0, stagedDocument);
        try
        {
            document.encoding = encoding;
            document.ConfigureLexer();
        }
        catch (...)
        {
            rollbackMounted();
            throw;
        }
        document.Send(SCI_SETUNDOCOLLECTION, FALSE);
        document.Send(SCI_SETREADONLY, readOnly ? 1 : 0);
        document.Send(SCI_SETMARGINWIDTHN, 0, 0);
        document.Send(SCI_SETVSCROLLBAR, FALSE);
        document.Send(SCI_SETWRAPMODE, SC_WRAP_NONE);
    }
    else if (SeekTestHooks::strategy == SeekStrategy::ILoader)
    {
        struct LoaderOwner
        {
            Scintilla::ILoader* value = nullptr;
            ~LoaderOwner()
            {
                if (value)
                {
                    value->Release();
                }
            }
            Scintilla::ILoader* ReleaseOwnership() noexcept
            {
                return std::exchange(value, nullptr);
            }
        };
        constexpr int docOptions = SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE;
        auto* rawLoader =
            reinterpret_cast<Scintilla::ILoader*>(document.Send(SCI_CREATELOADER, decoded.size(), docOptions));
        ++EditorDocument::LoadTestHooks::loaderCreations;
        if (rawLoader)
        {
            ++EditorDocument::LoadTestHooks::documentAllocations;
        }
        if (!rawLoader)
        {
            restoreState();
            throw std::runtime_error("Cannot allocate the document; the current document was retained.");
        }
        LoaderOwner loader{rawLoader};
        if (std::exchange(SeekTestHooks::failSeekLoad, false))
        {
            restoreState();
            throw std::runtime_error("Injected FastFileView load failure.");
        }
        const int status = loader.value->AddData(decoded.data(), static_cast<Sci_Position>(decoded.size()));
        if (status != SC_STATUS_OK)
        {
            restoreState();
            throw std::runtime_error("The complete document could not be loaded; the current document was retained.");
        }
        void* converted = loader.value->ConvertToDocument();
        if (!converted)
        {
            restoreState();
            throw std::runtime_error("The complete document could not be loaded; the current document was retained.");
        }
        loader.ReleaseOwnership();
        const auto candidateDocument = reinterpret_cast<LRESULT>(converted);
        DocumentReference candidateGuard{document, candidateDocument};
        document.Send(SCI_SETDOCPOINTER, 0, candidateDocument);
        try
        {
            if (document.Send(SCI_GETLENGTH) != static_cast<LRESULT>(decoded.size()))
            {
                throw std::runtime_error(
                    "The complete document could not be loaded; the current document was retained.");
            }
            configureOnce();
        }
        catch (...)
        {
            rollbackMounted();
            throw;
        }
        document.Send(SCI_SETTABWIDTH, tabWidth);
        document.Send(SCI_SETINDENT, indent);
        document.Send(SCI_SETUSETABS, useTabs);
        document.Send(SCI_SETEOLMODE, targetEolMode);
        document.Send(SCI_SETUNDOCOLLECTION, FALSE);
        document.Send(SCI_SETREADONLY, readOnly ? 1 : 0);
        document.Send(SCI_SETSAVEPOINT);
    }
    else
#endif
    {
        const size_t nextIndex = 1 - activeBuffer;
        if (!docBuffers[nextIndex])
        {
            constexpr int docOptions = SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE;
            const auto reserve = (std::max)(decoded.size(), WindowBytes);
            auto created = document.Send(SCI_CREATEDOCUMENT, reserve, docOptions);
            if (!created)
            {
                restoreState();
                throw std::runtime_error("Cannot allocate the document; the current document was retained.");
            }
            docBuffers[nextIndex] = reinterpret_cast<Scintilla::IDocumentEditable*>(created);
#ifdef MULTIPAD4_TESTING
            ++EditorDocument::LoadTestHooks::documentAllocations;
#endif
        }
        try
        {
#ifdef MULTIPAD4_TESTING
            if (std::exchange(SeekTestHooks::failSeekLoad, false))
            {
                throw std::runtime_error("Injected FastFileView load failure.");
            }
#endif
            if (!large::ResetHeadlessDocument(docBuffers[nextIndex], decoded, readOnly))
            {
                throw std::runtime_error(
                    "The complete document could not be loaded; the current document was retained.");
            }
        }
        catch (...)
        {
            if (auto* stale = std::exchange(docBuffers[nextIndex], nullptr))
            {
                stale->Release();
            }
            restoreState();
            throw;
        }
        document.Send(SCI_SETDOCPOINTER, 0, reinterpret_cast<LPARAM>(docBuffers[nextIndex]));
        try
        {
            if (document.Send(SCI_GETLENGTH) != static_cast<LRESULT>(decoded.size()))
            {
                throw std::runtime_error(
                    "The complete document could not be loaded; the current document was retained.");
            }
            configureOnce();
        }
        catch (...)
        {
            rollbackMounted();
            if (auto* stale = std::exchange(docBuffers[nextIndex], nullptr))
            {
                stale->Release();
            }
            throw;
        }
        document.Send(SCI_SETTABWIDTH, tabWidth);
        document.Send(SCI_SETINDENT, indent);
        document.Send(SCI_SETUSETABS, useTabs);
        document.Send(SCI_SETEOLMODE, targetEolMode);
        activeBuffer = nextIndex;
    }

    document.encodingDirty = oldEncodingDirty;
    extendedSelection.reset();
    viewText = std::move(decoded);
    positions = std::move(decodedPositions);
    begin = start + first;
    end = begin + count;
    ++document.excerptRevision;
    document.style.occurrenceNeedle.clear();
    document.style.occurrenceCursor = 0;
    document.style.occurrences = 0;
    document.style.occurrencePending = false;
    document.style.occurrenceRevision = document.style.revision;
    document.Send(SCI_GOTOPOS, bottom ? document.Send(SCI_GETLENGTH) : 0);
    UpdateBar();
    PaintMarks();
    PostMessageW(GetAncestor(document.hwnd, GA_ROOT), WM_DOCUMENT_CHANGED, 0, 0);
}
void FastFileView::UpdateBar()
{
    if (!window || !model)
    {
        return;
    }
    SCROLLINFO scroll{sizeof(scroll), SIF_RANGE | SIF_PAGE | SIF_POS};
    scroll.nMin = 0;
    scroll.nMax = ScrollRange;
    scroll.nPage = 1;
    scroll.nPos = Size() ? static_cast<int>(static_cast<long double>(begin) * ScrollRange / Size()) : 0;
    SetScrollInfo(window, SB_VERT, &scroll, TRUE);
}
void FastFileView::Layout()
{
    if (!window || !IsWindow(window) || GetParent(document.hwnd) != window)
    {
        return;
    }
    RECT bounds{};
    GetClientRect(window, &bounds);
    int height = Active() ? MulDiv(28, GetDpiForWindow(window), 96) : 0;
    int buttonWidth = MulDiv(150, GetDpiForWindow(window), 96);
    MoveWindow(label, 6, 0, (std::max)(0L, bounds.right - buttonWidth - 12), height, TRUE);
    MoveWindow(button, (std::max)(0L, bounds.right - buttonWidth), 0, buttonWidth, height, TRUE);
    MoveWindow(document.hwnd, 0, height, bounds.right, (std::max)(0L, bounds.bottom - height), TRUE);
}
void FastFileView::ShowSelection(large::Position start, large::Position length)
{
    Seek(start);
    if (start > Size() || length > Size() - start)
    {
        throw std::runtime_error("Selection is outside the document.");
    }
    RestoreSelection({start + length, start});
}
void FastFileView::LoadForEditing()
{
    if (!model)
    {
        return;
    }
    CancelTask();
    const auto selection = Selection();
    const bool modified = document.Modified();
    const auto snapshot = model->Capture();
    loading = true;
    struct Reset
    {
        bool& value;
        ~Reset()
        {
            value = false;
        }
    } reset{loading};
    document.LoadStream(
        static_cast<size_t>(Size()), SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE,
        [&](const files::ChunkConsumer& consume)
        {
            for (large::Position offset = 0; offset < large::Document::Size(snapshot);)
            {
                auto bytes = large::Document::Read(snapshot, offset, 16 * 1024 * 1024 + 8);
                size_t count = bytes.size();
                if (offset + count < large::Document::Size(snapshot))
                {
                    count -= 8;
                    if (Utf8(encoding))
                    {
                        while (count && (static_cast<unsigned char>(bytes[count]) & 0xC0) == 0x80)
                        {
                            --count;
                        }
                    }
                    else if (Utf16(encoding))
                    {
                        count &= ~size_t(1);
                        auto c = Unit(bytes, count - 2, encoding);
                        if (c >= 0xD800 && c <= 0xDBFF)
                        {
                            count -= 2;
                        }
                    }
                    else
                    {
                        leadTable.Bind(files::CodePage(encoding));
                        if ((leadTable.isGb18030 || leadTable.hasLeadBytes) &&
                            !(leadTable.isAsciiCompatible && simd::IsAscii(std::string_view(bytes.data(), count))))
                        {
                            size_t position = 0;
                            while (position < count)
                            {
                                const size_t width = leadTable.CharWidth(bytes, position);
                                if (position + width > count)
                                {
                                    count = position;
                                    break;
                                }
                                position += width;
                            }
                        }
                    }
                }
                consume(Decode(std::string_view(bytes).substr(0, count)));
                offset += count;
            }
            return encoding;
        });
    model.reset();
    ReleaseBuffers();
    positions.clear();
    document.encodingDirty = modified;
    SendMessageW(document.hwnd, SCI_SETREADONLY, readOnly, 0);
    document.Send(SCI_SETVSCROLLBAR, TRUE);
    document.Send(SCI_SETMARGINWIDTHN, 0, MulDiv(54, GetDpiForWindow(document.hwnd), 96));
    document.Send(SCI_GOTOPOS, Utf8(encoding) ? selection.caret : 0);
    ShowWindow(label, SW_HIDE);
    ShowWindow(button, SW_HIDE);
    ShowScrollBar(window, SB_VERT, FALSE);
    Layout();
}
void FastFileView::SaveCopy(const std::filesystem::path& path)
{
    Save(path, true);
}
void FastFileView::Save(const std::filesystem::path& path, bool copy)
{
    if (!model)
    {
        throw std::runtime_error("The mapped document is no longer active.");
    }
    model->Save(path, copy);
}
void FastFileView::SetReadOnly(bool value)
{
    if (value)
    {
        CancelTask();
    }
    readOnly = value;
    const auto previous = loading;
    loading = true;
    SendMessageW(document.hwnd, SCI_SETREADONLY, value, 0);
    loading = previous;
    if (label)
    {
        SetWindowTextW(label, value ? L"Large file · Read only" : L"Large file · Editable on demand");
    }
}
void FastFileView::BeginEdit()
{
    if (loading || !model || readOnly)
    {
        return;
    }
    if (!editDepth)
    {
        CancelTask();
    }
    model->Begin(Selection());
    ++editDepth;
}
void FastFileView::EndEdit()
{
    if (loading || !model || !editDepth)
    {
        return;
    }
    const auto selection = Selection();
    model->End(selection);
    --editDepth;
    if (!editDepth && viewText.size() > WindowBytes * 4)
    {
        Seek((std::min)(selection.caret, selection.anchor));
        RestoreSelection(selection);
    }
}
void FastFileView::OnModified(const SCNotification& n)
{
    if (loading || !model || !(n.modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
    {
        return;
    }
    try
    {
        const auto position = static_cast<size_t>(n.position), length = static_cast<size_t>(n.length);
        if (position > viewText.size())
        {
            throw std::runtime_error("Invalid viewport edit position.");
        }
        const auto offset = begin + NativePosition(position);
        if (n.modificationType & SC_MOD_DELETETEXT)
        {
            if (extendedSelection)
            {
                const auto selection = *extendedSelection;
                extendedSelection.reset();
                const auto first = (std::min)(selection.caret, selection.anchor),
                           last = (std::max)(selection.caret, selection.anchor);
                if (length > viewText.size() - position)
                {
                    throw std::runtime_error("Invalid viewport deletion.");
                }
                model->Replace(first, last - first, {});
                UpdatePositions(position, position + length, {}, {});
                viewText.erase(position, length);
                end = begin + NativePosition(viewText.size());
                UpdateBar();
                return;
            }
            if (length > viewText.size() - position)
            {
                throw std::runtime_error("Invalid viewport deletion.");
            }
            const auto removed =
                !directPositions && !indexedPositions
                    ? files::EncodedByteLength(std::string_view(viewText).substr(position, length), encoding, false)
                    : NativePosition(position + length) - NativePosition(position);
            model->Replace(offset, removed, {});
            UpdatePositions(position, position + length, {}, {});
            viewText.erase(position, length);
            end -= removed;
        }
        else
        {
            if (!n.text)
            {
                throw std::runtime_error("Missing viewport insertion bytes.");
            }
            auto raw = Encode(std::string_view(n.text, length));
            model->Replace(offset, 0, raw);
            UpdatePositions(position, position, raw, std::string_view(n.text, length));
            viewText.insert(position, n.text, length);
            end += raw.size();
        }
        UpdateBar();
        PostMessageW(GetAncestor(document.hwnd, GA_ROOT), WM_DOCUMENT_CHANGED, 0, 0);
    }
    catch (...)
    {
        model->Abort();
        editDepth = 0;
        Seek((std::min)(begin, Size()));
        throw;
    }
}
void FastFileView::Undo()
{
    if (!model || readOnly)
    {
        return;
    }
    CancelTask();
    if (auto selection = model->Undo())
    {
        Seek((std::min)(selection->caret, selection->anchor));
        RestoreSelection(*selection);
    }
}
void FastFileView::Redo()
{
    if (!model || readOnly)
    {
        return;
    }
    CancelTask();
    if (auto selection = model->Redo())
    {
        Seek((std::min)(selection->caret, selection->anchor));
        RestoreSelection(*selection);
    }
}
void FastFileView::CancelTask()
{
    if (completionWakeup)
    {
        completionWakeup->Invalidate();
    }
    completionWakeup.reset();
    ++workVersion;
    pendingAction.reset();
    worker.Reset();
    if (window)
    {
        KillTimer(window, 41);
    }
    resultStatus = "Search cancelled.";
    if (label && IsWindow(label))
    {
        SetWindowTextW(label, readOnly ? L"Large file · Read only" : L"Large file · Editable on demand");
    }
}
void FastFileView::Launch(Action action, std::shared_ptr<work::SearchPermit> permit)
{
    if (!model || work::SearchClosing())
    {
        return;
    }
    CancelTask();
    pendingAction.emplace(Request{model->Capture(), std::move(action), std::move(permit)});
    if (label)
    {
        SetWindowTextW(label, L"Working… Press Esc to cancel");
    }
    SetTimer(window, 41, 10, nullptr);
    StartPending();
}
void FastFileView::StartPending()
{
    if (!pendingAction || worker.Valid())
    {
        return;
    }
    if (work::SearchClosing() || pendingAction->snapshot.root != model->Capture().root)
    {
        CancelTask();
        return;
    }
    auto permit = pendingAction->permit ? pendingAction->permit : work::TrySearchPermit();
    if (!permit)
    {
        return;
    }
    if (!permit->HasCapacity())
    {
        return;
    }
    auto request = *pendingAction;
    completionWakeup = std::make_shared<CompletionWakeup>(window, TaskCompleted);
    bool notify = true;
#ifdef MULTIPAD4_TESTING
    notify = NotificationTestHooks::enabled;
#endif
    worker = work::SearchTask<TaskResult>(std::move(permit),
                                          [request = std::move(request)](const auto& stop)
                                          {
                                              TaskResult completed;
                                              completed.snapshot = request.snapshot;
                                              try
                                              {
                                                  completed = request.action(request.snapshot, stop);
                                                  completed.snapshot = request.snapshot;
                                              }
                                              catch (const std::exception& error)
                                              {
                                                  completed.error = error.what();
                                              }
                                              catch (...)
                                              {
                                                  completed.error = "Search failed.";
                                              }
#ifdef MULTIPAD4_TESTING
                                              if (NotificationTestHooks::measuring)
                                              {
                                                  NotificationTestHooks::finished = std::chrono::steady_clock::now();
                                              }
#endif
                                              return completed;
                                          },
                                          {},
                                          [wakeup = completionWakeup, notify]
                                          {
                                              if (notify)
                                              {
                                                  wakeup->Notify();
                                              }
                                          });
    if (worker.Valid())
    {
        pendingAction.reset();
        // Admission keeps its 10 ms retry; an admitted task only needs a lost-post fallback.
        SetTimer(window, 41, 1000, nullptr);
#ifdef MULTIPAD4_TESTING
        if (!NotificationTestHooks::enabled)
        {
            SetTimer(window, 41, 10, nullptr);
        }
#endif
    }
}
void FastFileView::CompleteTask()
{
    if (!model)
    {
        return;
    }
    if (work::SearchClosing())
    {
        CancelTask();
        return;
    }
    StartPending();
    if (!worker.Ready())
    {
        return;
    }
    auto completed = worker.Get();
    KillTimer(window, 41);
    if (completed.snapshot.root != model->Capture().root)
    {
        return;
    }
    if (!completed.error.empty())
    {
        resultStatus = completed.error;
        SetWindowTextW(label, files::FromUtf8(completed.error).c_str());
        return;
    }
    if (completed.apply)
    {
        completed.apply();
#ifdef MULTIPAD4_TESTING
        if (NotificationTestHooks::measuring)
        {
            NotificationTestHooks::applied = std::chrono::steady_clock::now();
        }
#endif
        return;
    }
    if (!completed.match)
    {
        resultStatus = "No match found.";
        SetWindowTextW(label, L"No match found");
        return;
    }
    ShowSelection(completed.match->position, completed.match->length);
    SetWindowTextW(label, readOnly ? L"Large file · Read only" : L"Large file · Editable on demand");
#ifdef MULTIPAD4_TESTING
    if (NotificationTestHooks::measuring)
    {
        NotificationTestHooks::applied = std::chrono::steady_clock::now();
    }
#endif
}
void FastFileView::StartGoToLine(large::Position line)
{
    Launch(
        [line](const auto& snapshot, const auto& stop) -> TaskResult
        {
            TaskResult result;
            result.match = large::Document::Match{large::Document::PositionFromLine(snapshot, line, &stop), 0};
            return result;
        });
}
void FastFileView::StartExternalMatch(large::Document::Snapshot utf8, large::Position line, large::Position lineStart,
                                      large::Position start, large::Position end)
{
    const auto codec = encoding;
    Launch(
        [codec, utf8, line, lineStart, start, end](const auto& snapshot, const auto& stop) -> TaskResult
        {
            auto encodedSize = [&](large::Position first, large::Position last)
            {
                large::Position length = 0;
                while (first < last)
                {
                    if (stop.load())
                    {
                        throw std::runtime_error("Search cancelled.");
                    }
                    auto bytes = large::Document::Read(
                        utf8, first, static_cast<size_t>((std::min)(last - first, large::Position(64 * 1024 + 4))));
                    size_t count = bytes.size();
                    if (first + count < last)
                    {
                        count -= 4;
                        while (count && (static_cast<unsigned char>(bytes[count]) & 0xC0) == 0x80)
                        {
                            --count;
                        }
                    }
                    length += files::EncodedByteLength(std::string_view(bytes).substr(0, count), codec, false);
                    first += count;
                }
                return length;
            };
            auto native = large::Document::PositionFromLine(snapshot, line, &stop) + encodedSize(lineStart, start);
            TaskResult result;
            result.match = large::Document::Match{native, static_cast<size_t>(encodedSize(start, end))};
            return result;
        });
}
namespace
{
bool SameSearch(const large::SearchOptions& a, const large::SearchOptions& b)
{
    return a.pattern == b.pattern && a.regex == b.regex && a.matchCase == b.matchCase && a.wholeWord == b.wholeWord &&
           a.wordStart == b.wordStart && a.dotAll == b.dotAll;
}
struct ReplacementResult
{
    std::shared_ptr<large::Document> branch;
    large::Selection after;
    size_t count = 0;
};
ReplacementResult ReplaceSnapshot(std::shared_ptr<large::Document> branch, const large::Document::Snapshot& snapshot,
                                  files::Encoding encoding, const large::SearchOptions& options,
                                  std::string_view replacement, bool captures, large::Position start,
                                  large::Position limit, large::Selection selection, const std::atomic<bool>* cancel)
{
    large::Search search(snapshot, encoding, options, cancel, true);
    branch->Begin(selection);
    size_t count = 0;
    try
    {
        auto position = start;
        const bool independent = !options.regex && !options.wholeWord && !options.wordStart;
        int64_t delta = 0;
        // Discover independent literal replacements in parallel, then edit one
        // private branch in global order. Context-sensitive replacements retain
        // their sequential search-after-each-edit semantics.
        std::unique_ptr<large::HitArchive> discovered;
        std::vector<large::SearchHit> page;
        size_t pageAt = 0, archiveAt = 0;
        std::optional<std::string> literal;
        if (independent && options.workers != 1 && limit - start >= 64 * 1024 * 1024)
        {
            discovered = std::make_unique<large::HitArchive>();
            search.Enumerate(start, limit, *discovered);
        }
        while (position <= limit)
        {
            std::optional<large::SearchHit> hit;
            if (discovered)
            {
                if (pageAt == page.size())
                {
                    page = discovered->Page(archiveAt, 4096);
                    archiveAt += page.size();
                    pageAt = 0;
                }
                if (!page.empty())
                {
                    hit = page[pageAt++];
                }
                if (cancel && cancel->load(std::memory_order_relaxed))
                {
                    throw std::runtime_error("Search cancelled.");
                }
            }
            else
            {
                hit = search.Next(position, limit);
            }
            if (!hit)
            {
                break;
            }
            // Delay validation until a match exists; stateful code pages retain per-match conversion.
            if (!literal && !captures && encoding <= files::Encoding::Utf16BEPlain)
            {
                literal = search.Native(replacement);
            }
            std::string expanded;
            if (!literal)
            {
                expanded = search.Native(search.Substitute(*hit, replacement, captures));
            }
            const std::string_view text = literal ? *literal : expanded;
            auto oldLength = hit->end - hit->start;
            auto target =
                independent ? static_cast<large::Position>(static_cast<int64_t>(hit->start) + delta) : hit->start;
            auto move = [&](large::Position value)
            {
                if (value <= target)
                {
                    return value;
                }
                if (value >= target + oldLength)
                {
                    return value - oldLength + text.size();
                }
                return target + text.size();
            };
            selection = {move(selection.caret), move(selection.anchor)};
            branch->Replace(target, oldLength, text);
            ++count;
            if (independent)
            {
                delta += static_cast<int64_t>(text.size()) - static_cast<int64_t>(oldLength);
                position = hit->end;
            }
            else
            {
                limit = limit - oldLength + text.size();
                position = hit->start + text.size();
                search.Rebase(branch->Capture());
                if (!oldLength)
                {
                    if (position >= limit)
                    {
                        break;
                    }
                    position = search.Advance(position);
                }
            }
        }
        branch->End(selection);
        return {std::move(branch), selection, count};
    }
    catch (...)
    {
        branch->Abort();
        throw;
    }
}
} // namespace
void FastFileView::StartFind(const std::wstring& needle, bool backwards, bool matchCase, bool wholeWord, bool wrap)
{
    StartSearch({needle, false, matchCase, wholeWord}, backwards, wrap);
}
void FastFileView::StartSearch(large::SearchOptions options, bool backwards, bool wrap, bool selectionOnly)
{
    if (options.pattern.empty())
    {
        return;
    }
    const auto selection = Selection();
    const auto snapshot = model->Capture();
    auto lower = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0;
    auto upper = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    if (selectionOnly)
    {
        const bool currentHit = lastHit && (std::min)(selection.anchor, selection.caret) == lastHit->start &&
                                (std::max)(selection.anchor, selection.caret) == lastHit->end;
        if (searchScope && currentHit && searchScope->snapshot.root == snapshot.root &&
            SameSearch(searchScope->options, options))
        {
            lower = searchScope->first;
            upper = searchScope->last;
        }
        else
        {
            searchScope = Scope{snapshot, lower, upper, options};
        }
    }
    else
    {
        searchScope.reset();
    }
    auto start =
        backwards ? (std::min)(selection.anchor, selection.caret) : (std::max)(selection.anchor, selection.caret);
    const bool skipZero = repeatZero && lastHit && lastHit->start == lastHit->end && lastHit->start == start &&
                          matchSnapshot.root == snapshot.root && SameSearch(lastOptions, options);
    auto hit = std::make_shared<std::optional<large::SearchHit>>();
    auto retained = navigationSnapshot.root == snapshot.root && SameSearch(navigationOptions, options)
                        ? std::move(navigationSearch)
                        : nullptr;
    const auto codec = encoding;
    Launch(
        [this, codec, retained = std::move(retained), options, lower, upper, start, backwards, wrap, skipZero,
         hit](const auto& source, const auto& stop) mutable -> TaskResult
        {
            auto matcher =
                retained ? std::move(retained) : std::make_shared<large::Search>(source, codec, options, nullptr, true);
            matcher->SetCancellation(&stop);
            struct ClearCancellation
            {
                large::Search& search;
                ~ClearCancellation()
                {
                    search.SetCancellation(nullptr);
                }
            } clear{*matcher};
            auto& search = *matcher;
            const auto original = start;
            bool exhausted = false;
            if (skipZero)
            {
                if (start == (backwards ? lower : upper))
                {
                    exhausted = true;
                }
                else
                {
                    start = search.Advance(start, backwards);
                }
            }
            if (!exhausted)
            {
                *hit = search.Next(start, backwards ? lower : upper, backwards);
            }
            if (!*hit && wrap && (backwards ? original < upper : original > lower))
            {
                *hit = search.Next(backwards ? upper : lower, original, backwards);
            }
            TaskResult result;
            {
                result.apply = [this, source, options, hit, skipZero, matcher]
                {
                    navigationSearch = matcher;
                    navigationSnapshot = source;
                    navigationOptions = options;
                    lastOptions = options;
                    matchSnapshot = source;
                    if (*hit || !skipZero)
                    {
                        lastHit = *hit;
                    }
                    if (*hit)
                    {
                        repeatZero = (*hit)->start == (*hit)->end;
                        ShowSelection((*hit)->start, (*hit)->end - (*hit)->start);
                        resultStatus = "Match found.";
                    }
                    else
                    {
                        resultStatus = "No further match found.";
                    }
                    SetWindowTextW(label, files::FromUtf8(resultStatus).c_str());
                };
            }
            return result;
        });
}
bool FastFileView::ReplaceMatch(const large::SearchOptions& options, std::string_view replacement, bool captures)
{
    if (readOnly || options.pattern.empty())
    {
        return false;
    }
    CancelTask();
    auto selection = Selection();
    const auto source = model->Capture();
    const auto first = (std::min)(selection.anchor, selection.caret),
               last = (std::max)(selection.anchor, selection.caret);
    if (first == last && !(lastHit && repeatZero && lastHit->start == first && matchSnapshot.root == source.root &&
                           SameSearch(lastOptions, options)))
    {
        return false;
    }
    large::Search search(source, encoding, options);
    auto hit = search.Next(first, Size());
    if (!hit || hit->start != first || hit->end != last)
    {
        return false;
    }
    auto text = search.Native(search.Substitute(*hit, replacement, captures));
    const auto position = first + text.size();
    model->Begin(selection);
    try
    {
        model->Replace(first, last - first, text);
        model->End({position, position});
    }
    catch (...)
    {
        model->Abort();
        throw;
    }
    if (searchScope && searchScope->snapshot.root == source.root && SameSearch(searchScope->options, options))
    {
        searchScope->last = searchScope->last - (last - first) + text.size();
        searchScope->snapshot = model->Capture();
    }
    Seek(first);
    RestoreSelection({position, position});
    lastOptions = options;
    lastHit = large::SearchHit{position, position, {}};
    matchSnapshot = model->Capture();
    repeatZero = first == last;
    resultStatus = "Replaced.";
    return true;
}
void FastFileView::ApplyReplacement(const large::Document::Snapshot& expected,
                                    const std::shared_ptr<large::Document>& branch, large::Selection before,
                                    large::Selection after, size_t count)
{
    auto status = std::to_string(count) + " occurrences replaced.";
    const auto labelText = files::FromUtf8(status);
    if (count)
    {
        // Mount the final excerpt once, before publishing the edit to undo history.
        model->Commit(expected, branch->Capture(), before, after,
                      [&]
                      {
                          Seek(before.caret, false, &after);
                          RestoreSelection(after, true);
                      });
    }
    repeatZero = false;
    lastHit.reset();
    document.search.matches = count;
    resultStatus = std::move(status);
    SetWindowTextW(label, labelText.c_str());
    PostMessageW(GetAncestor(document.hwnd, GA_ROOT), WM_DOCUMENT_CHANGED, 0, 0);
}
size_t FastFileView::ReplaceEvery(const large::SearchOptions& options, std::string_view replacement, bool captures,
                                  bool selectionOnly)
{
    if (readOnly || options.pattern.empty())
    {
        return 0;
    }
    CancelTask();
    const auto snapshot = model->Capture();
    const auto selection = Selection();
    auto first = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0,
         limit = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    auto changed = ReplaceSnapshot(model->Branch(snapshot), snapshot, encoding, options, replacement, captures, first,
                                   limit, selection, nullptr);
    ApplyReplacement(snapshot, changed.branch, selection, changed.after, changed.count);
    return changed.count;
}
void FastFileView::StartReplaceEvery(large::SearchOptions options, std::string replacement, bool captures,
                                     bool selectionOnly)
{
    if (readOnly)
    {
        document.search.matches = 0;
        resultStatus = "Document is read only.";
        return;
    }
    if (options.pattern.empty())
    {
        return;
    }
    auto selection = Selection();
    auto branch = model->Branch(model->Capture());
    auto first = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0,
         limit = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    const auto codec = encoding;
    Launch(
        [this, codec, options, replacement, captures, first, limit, selection, branch](const auto& snapshot,
                                                                                       const auto& stop) -> TaskResult
        {
            auto changed = ReplaceSnapshot(branch, snapshot, codec, options, replacement, captures, first, limit,
                                           selection, &stop);
            TaskResult result;
            {
                result.apply = [this, snapshot, changed, selection]
                {
                    ApplyReplacement(snapshot, changed.branch, selection, changed.after, changed.count);
                };
            }
            return result;
        });
}
std::shared_ptr<large::HitArchive> FastFileView::ArchiveMatches(const large::SearchOptions& options, bool selectionOnly)
{
    CancelTask();
    auto snapshot = model->Capture();
    auto selection = Selection();
    auto first = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0,
         limit = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    large::Search search(snapshot, encoding, options);
    auto matches = std::make_shared<large::HitArchive>();
    if (options.pattern.empty())
    {
        return matches;
    }
    search.Enumerate(first, limit, *matches);
    return matches;
}
std::vector<large::SearchHit> FastFileView::Matches(const large::SearchOptions& options, bool selectionOnly)
{
    CancelTask();
    auto snapshot = model->Capture();
    auto selection = Selection();
    auto first = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0,
         limit = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    large::Search search(snapshot, encoding, options);
    std::vector<large::SearchHit> matches;
    if (options.pattern.empty())
    {
        return matches;
    }
    while (first <= limit)
    {
        auto hit = search.Next(first, limit);
        if (!hit)
        {
            break;
        }
        matches.push_back(*hit);
        first = hit->end;
        if (first == hit->start)
        {
            if (first == limit)
            {
                break;
            }
            first = search.Advance(first);
        }
    }
    return matches;
}
void FastFileView::StartEnumerate(
    large::SearchOptions options, bool selectionOnly,
    const std::function<void(const large::Document::Snapshot&, const std::shared_ptr<large::HitArchive>&)>& completed,
    bool retainOffsets, bool indexLines, std::shared_ptr<work::SearchPermit> permit)
{
    auto selection = Selection();
    auto first = selectionOnly ? (std::min)(selection.anchor, selection.caret) : 0;
    auto limit = selectionOnly ? (std::max)(selection.anchor, selection.caret) : Size();
    auto hits = std::make_shared<large::HitArchive>(retainOffsets);
    const auto codec = encoding;
    Launch(
        [this, codec, options, first, limit, completed, hits, indexLines](const auto& snapshot,
                                                                          const auto& stop) mutable -> TaskResult
        {
            large::Search search(snapshot, codec, options, &stop, true);
            search.Enumerate(first, limit, *hits);
            // Result rows require exact line numbers; build their shared index on
            // this cancellable worker, never as a multi-gigabyte UI callback.
            if (indexLines && hits->Count())
            {
                large::Document::LineCount(snapshot, &stop);
            }
            TaskResult result;
            {
                result.apply = [this, snapshot, completed, hits]
                {
                    document.search.matches = hits->Count();
                    resultStatus = std::to_string(hits->Count()) + " matches.";
                    SetWindowTextW(label, files::FromUtf8(resultStatus).c_str());
                    completed(snapshot, hits);
                };
            }
            return result;
        },
        std::move(permit));
}
void FastFileView::SetMarks(large::Document::Snapshot snapshot, const std::vector<large::SearchHit>& matches,
                            bool bookmarks)
{
    auto archive = std::make_shared<large::HitArchive>();
    for (const auto& hit : matches)
    {
        archive->Append(hit);
    }
    SetMarks(std::move(snapshot), archive, bookmarks);
}
void FastFileView::SetMarks(large::Document::Snapshot snapshot, std::shared_ptr<large::HitArchive> matches,
                            bool bookmarks, bool purge)
{
    if (purge)
    {
        marks.clear();
    }
    std::erase_if(marks,
                  [&](const auto& group)
                  {
                      return group.snapshot.root != snapshot.root;
                  });
    if (matches->Count())
    {
        marks.push_back({std::move(snapshot), std::move(matches), bookmarks});
    }
    PaintMarks();
}
void FastFileView::PaintMarks()
{
    if (!model)
    {
        return;
    }
    document.Send(SCI_SETINDICATORCURRENT, 12);
    document.Send(SCI_INDICATORCLEARRANGE, 0, document.Send(SCI_GETLENGTH));
    document.Send(SCI_INDICSETSTYLE, 12, INDIC_ROUNDBOX);
    document.Send(SCI_INDICSETFORE, 12, RGB(235, 160, 0));
    document.Send(SCI_MARKERDELETEALL, 0);
    for (const auto& group : marks)
    {
        if (group.snapshot.root != model->Capture().root)
        {
            continue;
        }
        const auto& marked = group.hits;
        bool done = false;
        size_t checkpoint = 0;
        auto position = [&](large::Position value)
        {
            const auto native = static_cast<size_t>(value - begin);
            if (directPositions)
            {
                return native;
            }
            if (!indexedPositions)
            {
                return Utf8Position(native);
            }
            while (checkpoint + 1 < positions.size() && positions[checkpoint].native < native)
            {
                ++checkpoint;
            }
            return static_cast<size_t>(positions[checkpoint].utf8);
        };
        for (size_t firstHit = marked->FirstEndingAtOrAfter(begin); !done && firstHit < marked->Count();)
        {
            auto page = marked->Page(firstHit, (std::min)(size_t(4096), marked->Count() - firstHit));
            for (const auto& hit : page)
            {
                if (hit.start > end)
                {
                    done = true;
                    break;
                }
                auto first = position((std::max)(begin, hit.start)), last = position((std::min)(end, hit.end));
                document.Send(SCI_INDICATORFILLRANGE, first, last - first);
                if (group.bookmarks)
                {
                    document.Send(SCI_MARKERADD, document.Send(SCI_LINEFROMPOSITION, first), 0);
                }
            }
            firstHit += page.size();
        }
    }
}
LRESULT CALLBACK FastFileView::WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<FastFileView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        self = static_cast<FastFileView*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
    {
        return DefWindowProcW(window, message, w, l);
    }
    try
    {
        if (message == WM_NCDESTROY)
        {
            self->CancelTask();
            self->window = nullptr;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            return DefWindowProcW(window, message, w, l);
        }
        if (message == TaskCompleted)
        {
#ifdef MULTIPAD4_TESTING
            ++NotificationTestHooks::notifications;
#endif
            if (self->completionWakeup && self->completionWakeup->identity == w)
            {
                self->CompleteTask();
            }
            return 0;
        }
        if (message == WM_TIMER && w == 41)
        {
#ifdef MULTIPAD4_TESTING
            ++NotificationTestHooks::timers;
#endif
            self->CompleteTask();
            return 0;
        }
        if (message == WM_DPICHANGED || message == WM_DPICHANGED_AFTERPARENT || message == WM_SETTINGCHANGE)
        {
            self->UpdateGuiFont(message == WM_DPICHANGED ? HIWORD(w) : GetDpiForWindow(window));
            self->Layout();
        }
        if (message == WM_SIZE)
        {
            self->Layout();
            return 0;
        }
        if (message == WM_SETFOCUS)
        {
            SetFocus(self->document.hwnd);
            return 0;
        }
        if (message == WM_NOTIFY)
        {
            const auto* notification = reinterpret_cast<SCNotification*>(l);
            if (notification && notification->nmhdr.hwndFrom == self->document.hwnd)
            {
                self->OnModified(*notification);
            }
            return SendMessageW(GetParent(window), message, w, l);
        }
        if (message == WM_COMMAND && LOWORD(w) == ID_LOAD_FOR_EDITING)
        {
            PostMessageW(GetAncestor(window, GA_ROOT), WM_COMMAND, ID_LOAD_FOR_EDITING, 0);
            return 0;
        }
        if (message == WM_VSCROLL && self->Active())
        {
            auto offset = self->begin;
            switch (LOWORD(w))
            {
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO scroll{sizeof(scroll), SIF_TRACKPOS};
                GetScrollInfo(window, SB_VERT, &scroll);
                offset = static_cast<unsigned long long>(static_cast<long double>(scroll.nTrackPos) * self->Size() /
                                                         ScrollRange);
                break;
            }
            case SB_TOP:
                offset = 0;
                break;
            case SB_BOTTOM:
                offset = self->Size();
                break;
            case SB_LINEUP:
            case SB_PAGEUP:
            {
                if (self->document.Send(SCI_GETFIRSTVISIBLELINE) > 0)
                {
                    auto step = LOWORD(w) == SB_LINEUP ? 1 : self->document.Send(SCI_LINESONSCREEN);
                    self->document.Send(SCI_LINESCROLL, 0, -step);
                    return 0;
                }
                offset = offset > WindowBytes / 2 ? offset - WindowBytes / 2 : 0;
                break;
            }
            case SB_LINEDOWN:
            case SB_PAGEDOWN:
            {
                auto step = LOWORD(w) == SB_LINEDOWN ? 1 : self->document.Send(SCI_LINESONSCREEN);
                if (self->document.Send(SCI_GETFIRSTVISIBLELINE) + self->document.Send(SCI_LINESONSCREEN) <
                    self->document.Send(SCI_GETLINECOUNT) - 1)
                {
                    self->document.Send(SCI_LINESCROLL, 0, step);
                    return 0;
                }
                offset = (std::min)(self->Size(), self->end);
                break;
            }
            default:
                return 0;
            }
            self->Seek(offset, LOWORD(w) == SB_BOTTOM);
            return 0;
        }
    }
    catch (const std::exception& error)
    {
        MessageBoxW(window, files::FromUtf8(error.what()).c_str(), L"Fast View", MB_OK | MB_ICONERROR);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
bool FastFileView::HandleMessage(UINT message, WPARAM w, LPARAM, LRESULT& output)
{
    if (loading || !model)
    {
        return false;
    }
    const bool copyCommand = message == SCI_COPY || message == SCI_CUT || message == WM_COPY || message == WM_CUT ||
                             (message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && (w == 'C' || w == 'X'));
    if (extendedSelection && copyCommand)
    {
        const auto selection = *extendedSelection;
        const auto first = (std::min)(selection.caret, selection.anchor),
                   last = (std::max)(selection.caret, selection.anchor);
        large::Search reader(model->Capture(), encoding, {L""});
        auto wide = files::FromUtf8(reader.Utf8(first, last - first));
        auto memory = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
        if (!memory)
        {
            throw std::bad_alloc();
        }
        auto* pointer = static_cast<wchar_t*>(GlobalLock(memory));
        if (!pointer)
        {
            GlobalFree(memory);
            throw std::runtime_error("Cannot prepare clipboard selection.");
        }
        memcpy(pointer, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(memory);
        if (!OpenEditClipboard(document.hwnd))
        {
            GlobalFree(memory);
            throw std::runtime_error("Cannot open clipboard.");
        }
        const auto ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
        CloseClipboard();
        if (!ok)
        {
            GlobalFree(memory);
            throw std::runtime_error("Cannot write clipboard selection.");
        }
        if (!readOnly && (message == SCI_CUT || message == WM_CUT || (message == WM_KEYDOWN && w == 'X')))
        {
            model->Begin(selection);
            try
            {
                model->Replace(first, last - first, {});
                model->End({first, first});
            }
            catch (...)
            {
                model->Abort();
                throw;
            }
            Seek(first);
            RestoreSelection({first, first});
        }
        output = 0;
        return true;
    }
    if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == SCI_SETSEL ||
        (message == WM_KEYDOWN && (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN || w == VK_HOME ||
                                   w == VK_END || w == VK_PRIOR || w == VK_NEXT)))
    {
        extendedSelection.reset();
    }
    if (message == SCI_SETREADONLY)
    {
        SetReadOnly(w != 0);
        output = 0;
        return true;
    }
    if (message == SCI_UNDO || message == WM_UNDO)
    {
        Undo();
        output = 0;
        return true;
    }
    if (message == SCI_REDO)
    {
        Redo();
        output = 0;
        return true;
    }
    if (message == SCI_CANUNDO)
    {
        output = CanUndo();
        return true;
    }
    if (message == SCI_CANREDO)
    {
        output = CanRedo();
        return true;
    }
    if (message == SCI_GETMODIFY)
    {
        output = Modified();
        return true;
    }
    if (message == WM_KEYDOWN && w == VK_ESCAPE)
    {
        CancelTask();
        output = 0;
        return true;
    }
    if (message == SCI_SELECTALL || (message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && w == 'A'))
    {
        MessageBoxW(document.hwnd,
                    L"Use the full editor to select the entire file. Selected visible text can be copied directly.",
                    L"Large file", MB_OK | MB_ICONINFORMATION);
        output = 0;
        return true;
    }
    if (message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000))
    {
        if (w == 'Z' || w == 'Y')
        {
            if (w == 'Y' || (GetKeyState(VK_SHIFT) & 0x8000))
            {
                Redo();
            }
            else
            {
                Undo();
            }
            output = 0;
            return true;
        }
        if (w == VK_HOME || w == VK_END)
        {
            Seek(w == VK_HOME ? 0 : Size(), w == VK_END);
            output = 0;
            return true;
        }
    }
    if (message == WM_KEYDOWN && (w == VK_DELETE || w == VK_BACK) && document.Send(SCI_GETSELECTIONEMPTY))
    {
        auto position = document.Send(SCI_GETCURRENTPOS);
        if (w == VK_DELETE && position == document.Send(SCI_GETLENGTH) && end < Size())
        {
            auto target = end;
            Seek(target);
            RestoreSelection({target, target});
        }
        if (w == VK_BACK && position == 0 && begin)
        {
            auto target = begin;
            Seek(target > WindowBytes / 2 ? target - WindowBytes / 2 : 0);
            RestoreSelection({target, target});
        }
    }
    if ((message == WM_KEYDOWN && (w == VK_NEXT || w == VK_DOWN)) ||
        (message == WM_MOUSEWHEEL && GET_WHEEL_DELTA_WPARAM(w) < 0))
    {
        auto first = document.Send(SCI_GETFIRSTVISIBLELINE), screen = document.Send(SCI_LINESONSCREEN),
             lines = document.Send(SCI_GETLINECOUNT);
        bool atEnd = first + screen >= lines - 1;
        if (message == WM_KEYDOWN && w == VK_DOWN)
        {
            atEnd = document.Send(SCI_LINEFROMPOSITION, document.Send(SCI_GETCURRENTPOS)) >= lines - 1;
        }
        if (atEnd && end < Size())
        {
            Seek(end);
            output = 0;
            return true;
        }
    }
    if ((message == WM_KEYDOWN && (w == VK_PRIOR || w == VK_UP)) ||
        (message == WM_MOUSEWHEEL && GET_WHEEL_DELTA_WPARAM(w) > 0))
    {
        bool atStart = !document.Send(SCI_GETFIRSTVISIBLELINE);
        if (message == WM_KEYDOWN && w == VK_UP)
        {
            atStart = document.Send(SCI_LINEFROMPOSITION, document.Send(SCI_GETCURRENTPOS)) == 0;
        }
        if (atStart && begin)
        {
            auto target = begin;
            Seek(target > WindowBytes / 2 ? target - WindowBytes / 2 : 0);
            RestoreSelection({target, target});
            output = 0;
            return true;
        }
    }
    return false;
}
LRESULT CALLBACK FastFileView::EditorProc(HWND editor, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
{
    auto& self = *reinterpret_cast<FastFileView*>(data);
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(editor, EditorProc, reinterpret_cast<UINT_PTR>(&self));
        return DefSubclassProc(editor, message, w, l);
    }
    if (self.loading || !self.Active())
    {
        return DefSubclassProc(editor, message, w, l);
    }
    try
    {
        LRESULT output = 0;
        if (self.HandleMessage(message, w, l, output))
        {
            return output;
        }
        if (message == SCI_BEGINUNDOACTION)
        {
            self.BeginEdit();
            return DefSubclassProc(editor, message, w, l);
        }
        if (message == SCI_ENDUNDOACTION)
        {
            auto value = DefSubclassProc(editor, message, w, l);
            self.EndEdit();
            return value;
        }
        const bool editing =
            message == WM_CHAR || message == WM_UNICHAR || message == WM_KEYDOWN || message == WM_IME_COMPOSITION ||
            message == WM_IME_CHAR || message == WM_PASTE || message == WM_CUT || message == WM_CLEAR ||
            message == SCI_REPLACESEL || message == SCI_REPLACETARGET || message == SCI_REPLACETARGETRE ||
            message == SCI_APPENDTEXT || message == SCI_ADDTEXT || message == SCI_INSERTTEXT ||
            message == SCI_CLEARALL || message == SCI_CLEAR || message == SCI_CUT || message == SCI_PASTE ||
            message == SCI_NEWLINE || message == SCI_TAB || message == SCI_BACKTAB;
        if (editing)
        {
            self.BeginEdit();
        }
        const auto value = DefSubclassProc(editor, message, w, l);
        if (editing)
        {
            self.EndEdit();
        }
        return value;
    }
    catch (const std::exception& error)
    {
        if (self.model)
        {
            self.model->Abort();
            self.editDepth = 0;
        }
        MessageBoxW(editor, files::FromUtf8(error.what()).c_str(), L"Large file", MB_OK | MB_ICONERROR);
        return 0;
    }
}
