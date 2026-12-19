#include "EditorDocument.h"
#include "FileAssociations.h"
#include "ILoader.h"
#include "SimdText.h"
#include "StyleManager.h"
#include <cwctype>
#include <limits>
#include <stdexcept>
#include <chrono>
#include <utility>
#include <imm.h>
#ifdef MULTIPAD4_TESTING
#include "../tests/hooks/EditorPaint.h.01.inc"
#endif
namespace
{
LRESULT CALLBACK CompletionWindowProc(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data)
{
    auto& document = *reinterpret_cast<EditorDocument*>(data);
    if (message == WM_LBUTTONDOWN && (w & MK_CONTROL))
    {
        const auto position =
            document.Send(SCI_CHARPOSITIONFROMPOINTCLOSE, static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)));
        const auto target = document.LinkTargetAt(position);
        if (!target.empty())
        {
            if (reinterpret_cast<INT_PTR>(
                    ShellExecuteW(window, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            {
                MessageBeep(MB_ICONERROR);
            }
            return 0; // Keep Ctrl+click from adding a second caret.
        }
    }
    if (message == WM_KILLFOCUS || message == WM_IME_STARTCOMPOSITION || message == SCI_CANCEL ||
        (message == WM_KEYDOWN && w == VK_ESCAPE))
    {
        document.style.completionPending = false;
        ++document.completionEpoch;
    }
    if (message == WM_IME_STARTCOMPOSITION)
    {
        document.completionComposing = true;
    }
    if (message == WM_IME_CHAR || (message == WM_IME_COMPOSITION && (l & GCS_RESULTSTR)))
    {
        document.completionComposing = false;
    }
    if (message == WM_IME_COMPOSITION && (l & GCS_COMPSTR))
    {
        document.completionComposing = true;
    }
    if (message == WM_IME_ENDCOMPOSITION)
    {
        document.completionComposing = false;
    }
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(window, CompletionWindowProc, id);
    }
    const auto result = DefSubclassProc(window, message, w, l);
#ifdef MULTIPAD4_TESTING
    if (message == WM_PAINT && baseline::onEditorPaint)
    {
        baseline::onEditorPaint(window);
    }
#endif
    return result;
}
using LoadClock = std::chrono::steady_clock;
double LoadElapsed(LoadClock::time_point start)
{
    return std::chrono::duration<double, std::milli>(LoadClock::now() - start).count();
}
} // namespace

bool EditorChild::Create(HWND mdi, const wchar_t* title)
{
    static constexpr auto name = L"MultiPad4.MdiDocument";
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = WindowProcedure;
    type.hInstance = instance;
    type.lpszClassName = name;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    return CreateMDIWindowW(name, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN | WS_MAXIMIZE,
                            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, mdi, instance,
                            reinterpret_cast<LPARAM>(this)) != nullptr;
}

void EditorChild::UpdateLayout()
{
    RECT area{};
    GetClientRect(m_hWnd, &area);
    if (m_hWndClient)
    {
        SetWindowPos(m_hWndClient, nullptr, 0, 0, area.right, area.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void EditorChild::Notify(const NMHDR& notification)
{
    if (document && notification.hwndFrom == document->hwnd)
    {
        const auto& sci = reinterpret_cast<const SCNotification&>(notification);
        if (!SendMessageW(owner, WM_APP + 0x120, 0, reinterpret_cast<LPARAM>(&sci)))
        {
            HandleStyleNotification(*document, sci);
        }
        if (sci.nmhdr.code == SCN_SAVEPOINTLEFT || sci.nmhdr.code == SCN_SAVEPOINTREACHED)
        {
            document->titleDirty = true;
        }
        if (sci.nmhdr.code == SCN_MODIFIED && (sci.modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) &&
            sci.position <= document->Send(SCI_GETLINEENDPOSITION, 0))
        {
            ++document->excerptRevision;
        }
    }
    if (notification.code == SCN_SAVEPOINTLEFT || notification.code == SCN_SAVEPOINTREACHED ||
        notification.code == SCN_ZOOM)
    {
        PostMessageW(owner, WM_DOCUMENT_CHANGED, 0, 0);
    }
    else if (notification.code == SCN_UPDATEUI)
    {
        PostMessageW(owner, WM_DOCUMENT_CHANGED, 1, 0);
    }
}

LRESULT CALLBACK EditorChild::WindowProcedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
    {
        auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        auto* mdi = static_cast<const MDICREATESTRUCTW*>(create->lpCreateParams);
        auto* self = reinterpret_cast<EditorChild*>(mdi->lParam);
        self->m_hWnd = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<EditorChild*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self)
    {
        switch (message)
        {
        case WM_CLOSE:
            PostMessageW(self->owner, WM_CLOSE_TAB, reinterpret_cast<WPARAM>(window), 0);
            return 0;
        case WM_CONTEXTMENU:
            // Default MDI forwarding replaces the editor HWND with the MDI client.
            if (self->document && reinterpret_cast<HWND>(w) == self->m_hWndClient)
            {
                return SendMessageW(self->owner, message, reinterpret_cast<WPARAM>(self->document->hwnd), l);
            }
            break;
        case WM_NOTIFY:
            self->Notify(*reinterpret_cast<const NMHDR*>(l));
            break;
        case WM_SIZE:
            DefMDIChildProcW(window, message, w, l);
            self->UpdateLayout();
            return 0;
        case WM_SETFOCUS:
            if (self->m_hWndClient)
            {
                SetFocus(self->m_hWndClient);
            }
            break;
        case WM_MDIACTIVATE:
            if (reinterpret_cast<HWND>(l) == window)
            {
                SendMessageW(self->owner, WM_TAB_ACTIVATED, 0, l);
            }
            PostMessageW(self->owner, WM_DOCUMENT_CHANGED, 0, 0);
            break;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            break;
        }
    }
    return DefMDIChildProcW(window, message, w, l);
}

void EditorChild::UpdateFileIcon()
{
    const int resource = DocumentIconResourceId(document->path);
    const UINT dpi = GetDpiForWindow(owner);
    if (resource == fileIconResource && dpi == fileIconDpi)
    {
        return;
    }
    const auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource), IMAGE_ICON,
                                                    GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                                    GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
    if (!icon)
    {
        return;
    }
    SendMessageW(m_hWnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    if (fileIcon)
    {
        DestroyIcon(fileIcon);
    }
    fileIcon = icon;
    fileIconResource = resource;
    fileIconDpi = dpi;
    ::DrawMenuBar(owner);
}
std::wstring EditorDocument::Title() const
{
    return (Modified() ? L"* " : L"") + (path.empty() ? untitled : path.filename().wstring());
}
std::wstring EditorDocument::LinkTargetAt(LRESULT position) const
{
    if (position < 0 || position >= Send(SCI_GETLENGTH) || !Send(SCI_INDICATORVALUEAT, INDICATOR_LINK, position))
    {
        return {};
    }
    const auto begin = Send(SCI_INDICATORSTART, INDICATOR_LINK, position);
    const auto end = Send(SCI_INDICATOREND, INDICATOR_LINK, position);
    if (end <= begin || end - begin > 32767)
    {
        return {};
    }
    auto target = files::FromUtf8(Range(static_cast<size_t>(begin), static_cast<size_t>(end - begin)));
    if (_wcsnicmp(target.c_str(), L"https://", 8) == 0 || _wcsnicmp(target.c_str(), L"http://", 7) == 0)
    {
        return target;
    }
    if (target.find(L'@') != std::wstring::npos && target.find_first_of(L":/?#&=\\") == std::wstring::npos)
    {
        std::wstring mail = L"mailto:";
        for (wchar_t ch : target)
        {
            if (ch == L'%')
            {
                mail += L"%25";
            }
            else if (ch == L'+')
            {
                mail += L"%2B";
            }
            else
            {
                mail += ch;
            }
        }
        return mail;
    }
    if (target.starts_with(L"www."))
    {
        return L"https://" + target;
    }
    return {};
}
bool EditorDocument::Create(HWND parent, bool configure)
{
    hwnd = CreateWindowExW(0, L"Scintilla", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, parent,
                           nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd)
    {
        return false;
    }
    if (!SetWindowSubclass(hwnd, CompletionWindowProc, 1, reinterpret_cast<DWORD_PTR>(this)))
    {
        DestroyWindow(hwnd);
        hwnd = nullptr;
        return false;
    }
    directFunction = reinterpret_cast<SciFnDirect>(::SendMessageW(hwnd, SCI_GETDIRECTFUNCTION, 0, 0));
    directPointer = ::SendMessageW(hwnd, SCI_GETDIRECTPOINTER, 0, 0);
    editorThread = GetCurrentThreadId();
    Send(SCI_SETCODEPAGE, SC_CP_UTF8);
    Send(SCI_SETADDITIONALSELECTIONTYPING, TRUE);
    Send(SCI_SETVIRTUALSPACEOPTIONS, SCVS_RECTANGULARSELECTION);
    Send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
    Send(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
    Send(SCI_STYLESETFORE, STYLE_DEFAULT, RGB(32, 36, 42));
    Send(SCI_STYLESETBACK, STYLE_DEFAULT, RGB(255, 255, 255));
    Send(SCI_STYLECLEARALL);
    Send(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
    Send(SCI_SETMARGINWIDTHN, 0, MulDiv(54, GetDpiForWindow(hwnd), 96));
    Send(SCI_STYLESETFORE, STYLE_LINENUMBER, RGB(130, 138, 148));
    Send(SCI_STYLESETBACK, STYLE_LINENUMBER, RGB(245, 246, 248));
    Send(SCI_SETTABWIDTH, 4);
    Send(SCI_SETUSETABS, FALSE);
    Send(SCI_SETINDENTATIONGUIDES, SC_IV_LOOKBOTH);
    Send(SCI_SETEDGECOLUMN, 80);
    Send(SCI_SETEDGECOLOUR, RGB(220, 220, 220));
    Send(SCI_MARKERDEFINE, 0, SC_MARK_BOOKMARK);
    Send(SCI_MARKERSETBACKTRANSLUCENT, 0, 0xFFB46400);
    Send(SCI_SETMARGINTYPEN, 1, SC_MARGIN_SYMBOL);
    Send(SCI_SETMARGINMASKN, 1, 1);
    Send(SCI_SETCARETLINEVISIBLEALWAYS, TRUE);
    Send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0xFFFDF7F2);
    Send(SCI_SETSCROLLWIDTHTRACKING, TRUE);
    Send(SCI_SETSCROLLWIDTH, 1);
    Send(SCI_SETEOLMODE, SC_EOL_CRLF);
    if (configure)
    {
        ConfigureLexer();
    }
    return true;
}
void EditorDocument::Load(const files::Text& text, int additionalDocumentOptions)
{
    auto options = additionalDocumentOptions;
    if (text.utf8.size() >= files::LargeFileThreshold || (options & SC_DOCUMENTOPTION_TEXT_LARGE))
    {
        options |= SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE;
    }
    LoadStream(text.utf8.size(), options,
               [&](const files::ChunkConsumer& consume)
               {
                   consume(text.utf8);
                   return text.encoding;
               });
}
void EditorDocument::LoadFile(const std::filesystem::path& source, const files::ReadOptions& options,
                              std::optional<files::Encoding> forced)
{
    const auto size = std::filesystem::file_size(source);
    if (size > static_cast<unsigned long long>(PTRDIFF_MAX))
    {
        throw std::runtime_error("File exceeds available address space.");
    }
    LoadStreamCandidate(static_cast<size_t>(size), SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE,
                        [&](const files::ChunkConsumer& consume, const std::function<void()>& resetCandidate)
                        {
                            return files::ReadChunks(source, consume, options, forced, &loadMetrics.fileRead,
                                                     resetCandidate);
                        });
}
void EditorDocument::LoadStream(size_t reserve, int additionalDocumentOptions,
                                const std::function<files::Encoding(const files::ChunkConsumer&)>& produce)
{
    LoadStreamCandidate(reserve, additionalDocumentOptions,
                        [&](const files::ChunkConsumer& consume, const std::function<void()>&)
                        {
                            return produce(consume);
                        });
}
void EditorDocument::LoadStreamCandidate(
    size_t reserve, int additionalDocumentOptions,
    const std::function<files::Encoding(const files::ChunkConsumer&, const std::function<void()>&)>& produce)
{
    if (editorThread && GetCurrentThreadId() != editorThread)
    {
        throw std::runtime_error("Document must be loaded on its owning thread.");
    }
    const auto oldStyle = style;
    const auto oldLanguage = language;
    const auto oldEdgeMode = edgeMode;
    const auto oldMetrics = loadMetrics;
    ++style.revision;
    loadMetrics.fileRead = {};
    auto options = additionalDocumentOptions;
    // Leave bounded editing slack: an exact-sized gap buffer would otherwise
    // copy the entire multi-gigabyte allocation on the first typed character.
    if ((options & SC_DOCUMENTOPTION_TEXT_LARGE) && reserve >= files::LargeFileThreshold &&
        reserve <= static_cast<size_t>(PTRDIFF_MAX) - 16 * 1024 * 1024)
    {
        reserve += 16 * 1024 * 1024;
    }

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

    LoadMetrics nextMetrics{};
    auto tick = LoadClock::now();
    auto* rawLoader = reinterpret_cast<Scintilla::ILoader*>(Send(SCI_CREATELOADER, reserve, options));
    nextMetrics.allocation = LoadElapsed(tick);
#ifdef MULTIPAD4_TESTING
    ++LoadTestHooks::loaderCreations;
    if (rawLoader)
    {
        ++LoadTestHooks::documentAllocations;
    }
#endif
    if (!rawLoader)
    {
        style = oldStyle;
        loadMetrics = oldMetrics;
        throw std::runtime_error("Cannot allocate the document; the current document was retained.");
    }
    LoaderOwner loader{rawLoader};

    simd::LineEndings endings{};
    size_t loaded = 0;
    bool previousCR = false;
#ifdef MULTIPAD4_TESTING
    int chunkNumber = 0;
#endif
    files::Encoding loadedEncoding = files::Encoding::Utf8;
    auto resetCandidate = [&]()
    {
        if (loader.value)
        {
            loader.value->Release();
            loader.value = nullptr;
        }
        endings = {};
        loaded = 0;
        previousCR = false;
        nextMetrics.lineScan = 0;
        nextMetrics.insertion = 0;
#ifdef MULTIPAD4_TESTING
        chunkNumber = 0;
#endif
        auto allocStart = LoadClock::now();
        auto* nextLoader = reinterpret_cast<Scintilla::ILoader*>(Send(SCI_CREATELOADER, reserve, options));
        nextMetrics.allocation += LoadElapsed(allocStart);
#ifdef MULTIPAD4_TESTING
        ++LoadTestHooks::loaderCreations;
        if (nextLoader)
        {
            ++LoadTestHooks::documentAllocations;
        }
#endif
        if (!nextLoader)
        {
            throw std::runtime_error("Cannot allocate the document; the current document was retained.");
        }
        loader.value = nextLoader;
    };
    tick = LoadClock::now();
    try
    {
        loadedEncoding = produce(
            [&](std::string_view chunk)
            {
                auto scanStart = LoadClock::now();
                auto part = simd::AnalyzeLineEndings(chunk);
                for (int i = 0; i < 3; ++i)
                {
                    endings.linesCount[i] += part.linesCount[i];
                }
                if (previousCR && !chunk.empty() && chunk.front() == '\n')
                {
                    --endings.linesCount[SC_EOL_CR];
                    --endings.linesCount[SC_EOL_LF];
                    ++endings.linesCount[SC_EOL_CRLF];
                }
                if (!chunk.empty())
                {
                    previousCR = chunk.back() == '\r';
                }
                nextMetrics.lineScan += LoadElapsed(scanStart);

                auto insertStart = LoadClock::now();
                constexpr size_t MaxSciChunk = static_cast<size_t>((std::numeric_limits<Sci_Position>::max)());
                auto addPiece = [&](const char* data, size_t size)
                {
                    int status = loader.value->AddData(data, static_cast<Sci_Position>(size));
#ifdef MULTIPAD4_TESTING
                    ++chunkNumber;
                    if (LoadTestHooks::failAddDataOnChunk > 0 && chunkNumber == LoadTestHooks::failAddDataOnChunk)
                    {
                        LoadTestHooks::failAddDataOnChunk = 0;
                        status = LoadTestHooks::failAddDataStatus;
                    }
#endif
                    if (status != SC_STATUS_OK)
                    {
                        throw std::runtime_error(
                            "The complete document could not be loaded; the current document was retained.");
                    }
                };
                if (chunk.empty())
                {
                    addPiece("", 0);
                }
                else
                {
                    for (size_t offset = 0; offset < chunk.size();)
                    {
                        const auto partSize = (std::min)(chunk.size() - offset, MaxSciChunk);
                        addPiece(chunk.data() + offset, partSize);
                        offset += partSize;
                    }
                }
                nextMetrics.insertion += LoadElapsed(insertStart);
                loaded += chunk.size();
            },
            resetCandidate);
    }
    catch (...)
    {
        style = oldStyle;
        loadMetrics = oldMetrics;
        throw;
    }
    nextMetrics.readDecode = LoadElapsed(tick) - nextMetrics.lineScan - nextMetrics.insertion;

    void* converted = loader.value->ConvertToDocument();
#ifdef MULTIPAD4_TESTING
    if (std::exchange(LoadTestHooks::failConvertToDocument, false))
    {
        converted = nullptr;
    }
#endif
    if (!converted)
    {
        style = oldStyle;
        loadMetrics = oldMetrics;
        throw std::runtime_error("The complete document could not be loaded; the current document was retained.");
    }
    loader.ReleaseOwnership();
    const auto candidateDocument = reinterpret_cast<LRESULT>(converted);
    DocumentReference candidateGuard{*this, candidateDocument};

    endings.iEOLMode = static_cast<int>(Send(SCI_GETEOLMODE));
    for (int i = 0; i < 3; ++i)
    {
        if (endings.linesCount[i] > endings.linesCount[endings.iEOLMode])
        {
            endings.iEOLMode = i;
        }
    }

    const auto oldDocument = Send(SCI_GETDOCPOINTER), readOnly = Send(SCI_GETREADONLY);
    const auto tabWidth = Send(SCI_GETTABWIDTH), indent = Send(SCI_GETINDENT), useTabs = Send(SCI_GETUSETABS);
    const auto oldPosition = Send(SCI_GETCURRENTPOS), oldAnchor = Send(SCI_GETANCHOR);
    const auto oldFirstLine = Send(SCI_GETFIRSTVISIBLELINE), oldXOffset = Send(SCI_GETXOFFSET);
    const auto changeHistory = Send(SCI_GETCHANGEHISTORY), undoSelection = Send(SCI_GETUNDOSELECTIONHISTORY);
    Send(SCI_ADDREFDOCUMENT, 0, oldDocument);
    DocumentReference retained{*this, oldDocument};

    style.highlightBlockValid = false;
    style.highlightBlockStart = -1;
    style.highlightBlockEnd = -1;

    Send(SCI_SETDOCPOINTER, 0, candidateDocument);
    auto rollbackMount = [&]() noexcept
    {
        style = oldStyle;
        language = oldLanguage;
        edgeMode = oldEdgeMode;
        loadMetrics = oldMetrics;
        Send(SCI_SETDOCPOINTER, 0, oldDocument);
        try
        {
            ConfigureDocumentStyle(*this);
        }
        catch (...)
        {
        }
        Send(SCI_SETSEL, oldAnchor, oldPosition);
        Send(SCI_SETFIRSTVISIBLELINE, oldFirstLine);
        Send(SCI_SETXOFFSET, oldXOffset);
    };
    try
    {
        auto mountedLength = Send(SCI_GETLENGTH);
#ifdef MULTIPAD4_TESTING
        if (std::exchange(LoadTestHooks::corruptLoadedLength, false))
        {
            ++mountedLength;
        }
#endif
        if (mountedLength != static_cast<LRESULT>(loaded))
        {
            throw std::runtime_error("The complete document could not be loaded; the current document was retained.");
        }
        Send(SCI_SETCODEPAGE, SC_CP_UTF8);
        tick = LoadClock::now();
        ConfigureLexer();
        nextMetrics.configure = LoadElapsed(tick);
    }
    catch (...)
    {
        rollbackMount();
        throw;
    }

    if (oldStyle.appliedTabScheme >= 0)
    {
        Send(SCI_SETTABWIDTH, tabWidth);
        Send(SCI_SETINDENT, indent);
        Send(SCI_SETUSETABS, useTabs);
    }
    Send(SCI_SETREADONLY, readOnly);
    Send(SCI_SETCHANGEHISTORY, LargeFile() ? 0 : changeHistory);
    Send(SCI_SETUNDOSELECTIONHISTORY, LargeFile() ? 0 : undoSelection);
    style.autoClosers.clear();
    style.colorStart = style.colorEnd = -1;
    style.calltipHex.clear();
    style.calltipColor = 0;
    encodingDirty = false;
    ++excerptRevision;
    titleDirty = true;
    encoding = loadedEncoding;
    dbcsLeadTable.Invalidate();
    Send(SCI_SETEOLMODE, endings.iEOLMode);
    Send(SCI_SETUNDOCOLLECTION, TRUE);
    Send(SCI_EMPTYUNDOBUFFER);
    Send(SCI_SETSAVEPOINT);
    Send(SCI_GOTOPOS, 0);
    style.occurrenceNeedle.clear();
    style.occurrenceCursor = 0;
    style.occurrences = 0;
    style.occurrencePending = false;
    style.occurrenceRevision = style.revision;
    nextMetrics.fileRead = loadMetrics.fileRead;
    nextMetrics.endings = endings;
    nextMetrics.revision = style.revision;
    nextMetrics.document = Send(SCI_GETDOCPOINTER);
    loadMetrics = nextMetrics;
}
void EditorDocument::SetEncoding(files::Encoding value)
{
    if (FastView())
    {
        if (encoding == value)
        {
            return;
        }
        throw std::runtime_error("Use the full editor to convert the file encoding.");
    }
    if (encoding != value)
    {
        encoding = value;
        dbcsLeadTable.Invalidate();
        encodingDirty = true;
    }
}
std::string EditorDocument::Text() const
{
    if (FastView())
    {
        throw std::runtime_error("Use the full editor for this whole-document command.");
    }
    auto n = static_cast<size_t>(Send(SCI_GETLENGTH));
    std::string text(n + 1, '\0');
    Send(SCI_GETTEXT, n + 1, reinterpret_cast<LPARAM>(text.data()));
    text.resize(n);
    return text;
}
void EditorDocument::ConfigureLexer()
{
#ifdef MULTIPAD4_TESTING
    ++LoadTestHooks::configureLexerCalls;
#endif
    ConfigureDocumentStyle(*this);
#ifdef MULTIPAD4_TESTING
    if (std::exchange(LoadTestHooks::failConfigureLexer, false))
    {
        throw std::runtime_error("Injected ConfigureLexer failure.");
    }
#endif
}

std::string EditorDocument::Range(size_t start, size_t length) const
{
    const size_t total = static_cast<size_t>(Send(SCI_GETLENGTH));
    start = (std::min)(start, total);
    length = (std::min)(length, total - start);
    std::string result(length + 1, '\0');
    Sci_TextRangeFull range{{static_cast<Sci_Position>(start), static_cast<Sci_Position>(start + length)},
                            result.data()};
    Send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
    result.resize(length);
    return result;
}
EditorDocument::BufferSegments EditorDocument::Segments(size_t start, size_t length) const
{
    if (editorThread && GetCurrentThreadId() != editorThread)
    {
        throw std::runtime_error("Segmented buffer access requires the owning thread.");
    }
    const size_t total = static_cast<size_t>(Send(SCI_GETLENGTH));
    start = (std::min)(start, total);
    length = (std::min)(length, total - start);
    if (length == 0)
    {
        return {};
    }
    const size_t end = start + length;
    const auto rawGap = Send(SCI_GETGAPPOSITION);
    const size_t gap = rawGap > 0 ? (std::min)(static_cast<size_t>(rawGap), total) : 0;
    if (end <= gap || start >= gap)
    {
        const auto* ptr = reinterpret_cast<const char*>(
            Send(SCI_GETRANGEPOINTER, static_cast<WPARAM>(start), static_cast<LPARAM>(length)));
        if (!ptr)
        {
            throw std::runtime_error("Cannot read document segment.");
        }
        return {{ptr, length}, {}};
    }
    const size_t firstLength = gap - start;
    const size_t secondLength = end - gap;
    const auto* firstPtr = reinterpret_cast<const char*>(
        Send(SCI_GETRANGEPOINTER, static_cast<WPARAM>(start), static_cast<LPARAM>(firstLength)));
    const auto* secondPtr = reinterpret_cast<const char*>(
        Send(SCI_GETRANGEPOINTER, static_cast<WPARAM>(gap), static_cast<LPARAM>(secondLength)));
    if (!firstPtr || !secondPtr)
    {
        throw std::runtime_error("Cannot read document segment.");
    }
    return {{firstPtr, firstLength}, {secondPtr, secondLength}};
}
void EditorDocument::SaveStreaming(const std::filesystem::path& destination) const
{
    if (FastView())
    {
        fastView->SaveCopy(destination);
        return;
    }
    files::WriteAtomicChunks(destination,
                             [&](const files::ChunkConsumer& consume)
                             {
                                 const auto length = static_cast<size_t>(Send(SCI_GETLENGTH));
                                 const auto segments = Segments(0, length);
                                 const unsigned page = files::CodePage(encoding);
                                 if (files::IsStatefulCodePage(page))
                                 {
                                     std::string full;
                                     full.reserve(length);
                                     full.append(segments.first);
                                     full.append(segments.second);
                                     files::EncodeChunks({std::move(full), encoding}, consume);
                                     return;
                                 }
                                 if (encoding == files::Encoding::Utf8Bom)
                                 {
                                     consume("\xEF\xBB\xBF");
                                 }
                                 else if (encoding == files::Encoding::Utf16LE)
                                 {
                                     consume("\xFF\xFE");
                                 }
                                 else if (encoding == files::Encoding::Utf16BE)
                                 {
                                     consume("\xFE\xFF");
                                 }

                                 auto plainEncoding = encoding;
                                 if (plainEncoding == files::Encoding::Utf8Bom)
                                 {
                                     plainEncoding = files::Encoding::Utf8;
                                 }
                                 if (plainEncoding == files::Encoding::Utf16LE)
                                 {
                                     plainEncoding = files::Encoding::Utf16LEPlain;
                                 }
                                 if (plainEncoding == files::Encoding::Utf16BE)
                                 {
                                     plainEncoding = files::Encoding::Utf16BEPlain;
                                 }

                                 if (segments.second.empty())
                                 {
                                     if (!segments.first.empty())
                                     {
                                         files::EncodeChunks(segments.first, plainEncoding, consume);
                                     }
                                     return;
                                 }
                                 if (segments.first.empty())
                                 {
                                     files::EncodeChunks(segments.second, plainEncoding, consume);
                                     return;
                                 }

                                 size_t splitFirst = segments.first.size();
                                 size_t check = splitFirst;
                                 size_t contBack = 0;
                                 while (check > 0 && contBack < 3 &&
                                        (static_cast<unsigned char>(segments.first[check - 1]) & 0xC0) == 0x80)
                                 {
                                     --check;
                                     ++contBack;
                                 }
                                 if (check > 0)
                                 {
                                     const unsigned char lead = static_cast<unsigned char>(segments.first[check - 1]);
                                     const size_t expected = lead < 0x80             ? 1
                                                             : (lead & 0xE0) == 0xC0 ? 2
                                                             : (lead & 0xF0) == 0xE0 ? 3
                                                             : (lead & 0xF8) == 0xF0 ? 4
                                                                                     : 1;
                                     if (expected > 1 + contBack)
                                     {
                                         splitFirst = check - 1;
                                     }
                                 }
                                 size_t splitSecond = 0;
                                 if (splitFirst < segments.first.size())
                                 {
                                     while (splitSecond < segments.second.size() && splitSecond < 3 &&
                                            (static_cast<unsigned char>(segments.second[splitSecond]) & 0xC0) == 0x80)
                                     {
                                         ++splitSecond;
                                     }
                                 }
                                 const auto head = segments.first.substr(0, splitFirst);
                                 if (!head.empty())
                                 {
                                     files::EncodeChunks(head, plainEncoding, consume);
                                 }
                                 if (splitFirst < segments.first.size())
                                 {
                                     std::string seam;
                                     seam.reserve((segments.first.size() - splitFirst) + splitSecond);
                                     seam.append(segments.first.substr(splitFirst));
                                     seam.append(segments.second.substr(0, splitSecond));
                                     files::EncodeChunks(std::string_view(seam), plainEncoding, consume);
                                 }
                                 const auto tail = segments.second.substr(splitSecond);
                                 if (!tail.empty())
                                 {
                                     files::EncodeChunks(tail, plainEncoding, consume);
                                 }
                             });
}

void EditorDocument::OpenFastFile(const std::filesystem::path& source, const files::ReadOptions& options,
                                  std::optional<files::Encoding> forced)
{
    auto open = [&](std::optional<files::Encoding> selected)
    {
        auto view = std::make_unique<FastFileView>(*this, source, options, selected);
        view->Attach();
        fastView = std::move(view);
    };
    try
    {
        open(forced);
    }
    catch (const files::InvalidByteSequence&)
    {
        if (forced)
        {
            throw;
        }
        open(files::Latin1);
    }
}
