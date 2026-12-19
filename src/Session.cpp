#ifdef MULTIPAD4_SESSION_CAPTURE_TEST
#include "../tests/SessionCaptureHooks.h"
#endif
#include "Session.h"
#include "LanguageConfiguration.h"
#include "ConfigurationXml.h"
#include "MainFrame.h"
#include "FrameCommands.h"
#include "ThemeDialog.h"
#include "StyleManager.h"
#include <algorithm>
#include <stdexcept>
#include <sstream>
#include <cerrno>
#include <climits>
namespace
{
constexpr wchar_t SessionOwner[] = L"MultiPad4.MDI";
long long Number(const AppSettings& profile, const std::wstring& section, const wchar_t* key, long long fallback)
{
    auto text = profile.ReadString(section.c_str(), key, std::to_wstring(fallback).c_str());
    errno = 0;
    wchar_t* end = nullptr;
    auto value = wcstoll(text.c_str(), &end, 10);
    return errno != ERANGE && end != text.c_str() && !*end ? value : fallback;
}
// Persist user configuration, never transient lexer caches or HWND-bound state.
#define SESSION_STYLE_NUMBERS(X)                                                                                       \
    X(scheme)                                                                                                          \
    X(dialect)                                                                                                         \
    X(dark)                                                                                                            \
    X(folding)                                                                                                         \
    X(matchBraces)                                                                                                     \
    X(highlightBlock)                                                                                                  \
    X(completion)                                                                                                      \
    X(completionIgnoreCase)                                                                                            \
    X(autoIndent)                                                                                                      \
    X(latex)                                                                                                           \
    X(colorCalltip)                                                                                                    \
    X(fontKind)                                                                                                        \
    X(csvConfigured)                                                                                                   \
    X(csvOptions)                                                                                                      \
    X(tabWidth)                                                                                                        \
    X(indentWidth)                                                                                                     \
    X(tabsAsSpaces)                                                                                                    \
    X(useSchemeTabs)                                                                                                   \
    X(tabsOverride)                                                                                                    \
    X(tabIndents)                                                                                                      \
    X(backspaceUnindents)                                                                                              \
    X(detectIndentation)                                                                                               \
    X(backspaceMask)                                                                                                   \
    X(wrapMode)                                                                                                        \
    X(wrapIndent)                                                                                                      \
    X(wrapSymbols)                                                                                                     \
    X(wrapSymbolsShown)                                                                                                \
    X(lineHighlight)                                                                                                   \
    X(highlightSubline)                                                                                                \
    X(longLineColumn) X(longLineMode) X(longLineEnabled) X(markOccurrences) X(fontSize) X(codeFontSize) X(textFontSize)
#define SESSION_STYLE_STRINGS(X) X(font) X(codeFont) X(textFont) X(completionFillups) X(themePath)
#define SESSION_WIDEN_IMPL(x) L##x
#define SESSION_WIDEN(x) SESSION_WIDEN_IMPL(x)
void SaveStyle(AppSettings& profile, const std::wstring& section, const DocumentStyleState& style)
{
#define WRITE_NUMBER(field)                                                                                            \
    profile.WriteString(section.c_str(), L"Style." SESSION_WIDEN(#field), std::to_wstring(style.field));
    SESSION_STYLE_NUMBERS(WRITE_NUMBER)
#undef WRITE_NUMBER
#define WRITE_STRING(field) profile.WriteString(section.c_str(), L"Style." SESSION_WIDEN(#field), style.field);
    SESSION_STYLE_STRINGS(WRITE_STRING)
#undef WRITE_STRING
    if (!style.themePath.empty())
    {
        auto relative = std::filesystem::path(style.themePath).lexically_relative(profile.path.parent_path());
        if (!relative.empty() && *relative.begin() != L"..")
        {
            profile.WriteString(section.c_str(), L"Style.themePath", relative.generic_wstring());
        }
    }
    std::wstring keys;
    profile.WriteString(section.c_str(), L"LanguageId",
                        style.scheme > 0 && style.scheme < 90 ? ConfigurationWide(LanguageCatalog()[style.scheme]->id)
                                                              : L"auto");
    std::wstring variantId;
    for (auto language : LanguageCatalog())
    {
        for (const auto& variant : language->variants)
        {
            if (variant.command == style.dialect)
            {
                variantId = ConfigurationWide(variant.id);
            }
        }
    }
    profile.WriteString(section.c_str(), L"VariantId", variantId);

    for (const auto& [id, value] : style.semanticOverrides)
    {
        keys += ConfigurationWide(id) + L" ";
        profile.WriteString(section.c_str(), (L"Style.Semantic." + ConfigurationWide(id)).c_str(), value);
    }
    profile.WriteString(section.c_str(), L"Style.SemanticKeys", keys);
    keys.clear();
    for (const auto& [key, value] : style.overrides)
    {
        keys += std::to_wstring(key) + L" ";
        profile.WriteString(section.c_str(), (L"Style.Override." + std::to_wstring(key)).c_str(), value);
    }
    profile.WriteString(section.c_str(), L"Style.OverrideKeys", keys);
    keys.clear();
    for (const auto& [key, value] : style.completionOptions)
    {
        keys += std::to_wstring(key) + L" " + std::to_wstring(value) + L" ";
    }
    profile.WriteString(section.c_str(), L"Style.CompletionOptions", keys);
}
void RestoreStyle(const AppSettings& profile, const std::wstring& section, DocumentStyleState& style)
{
#define READ_NUMBER(field)                                                                                             \
    style.field = static_cast<decltype(style.field)>(                                                                  \
        std::clamp(Number(profile, section, L"Style." SESSION_WIDEN(#field), style.field),                             \
                   static_cast<long long>(INT_MIN), static_cast<long long>(INT_MAX)));
    SESSION_STYLE_NUMBERS(READ_NUMBER)
#undef READ_NUMBER
#define READ_STRING(field)                                                                                             \
    style.field = profile.ReadString(section.c_str(), L"Style." SESSION_WIDEN(#field), style.field.c_str());
    SESSION_STYLE_STRINGS(READ_STRING)
#undef READ_STRING
    style.overrides.clear();
    style.completionOptions.clear();
    std::wistringstream overrides(profile.ReadString(section.c_str(), L"Style.OverrideKeys"));
    unsigned key;
    while (overrides >> key)
    {
        auto value = profile.ReadString(section.c_str(), (L"Style.Override." + std::to_wstring(key)).c_str());
        try
        {
            ValidateLegacyStyle(value);
            style.overrides[key] = std::move(value);
        }
        catch (const std::exception& error)
        {
            RecordConfigurationDiagnostic(profile.path, error);
        }
    }
    std::wistringstream options(profile.ReadString(section.c_str(), L"Style.CompletionOptions"));
    int option, value;
    while (options >> option >> value)
    {
        style.completionOptions[option] = value;
    }
    auto stable = profile.ReadString(section.c_str(), L"LanguageId");
    if (!stable.empty())
    {
        style.scheme = stable == L"auto" ? 0 : LanguageIndex(ConfigurationUtf8(stable));
    }
    auto variantId = profile.ReadString(section.c_str(), L"VariantId");
    if (!variantId.empty())
    {
        style.dialect = 0;
        for (auto language : LanguageCatalog())
        {
            for (const auto& variant : language->variants)
            {
                if (ConfigurationWide(variant.id) == variantId)
                {
                    style.dialect = variant.command;
                }
            }
        }
    }
    style.semanticOverrides.clear();
    std::wistringstream semantic(profile.ReadString(section.c_str(), L"Style.SemanticKeys"));
    std::wstring id;
    while (semantic >> id)
    {
        auto value = profile.ReadString(section.c_str(), (L"Style.Semantic." + id).c_str());
        try
        {
            ValidateLegacyStyle(value);
            style.semanticOverrides[ConfigurationUtf8(id)] = std::move(value);
        }
        catch (const std::exception& error)
        {
            RecordConfigurationDiagnostic(profile.path, error);
        }
    }
    for (const auto& [key, value] : style.overrides)
    {
        for (auto language : LanguageCatalog())
        {
            if (language->rid == (key >> 8))
            {
                unsigned index = key & 255;
                if (index < language->iStyleCount)
                {
                    for (const auto& category : language->categories)
                    {
                        if (category.group == ConfigurationUtf8(language->Styles[index].id))
                        {
                            style.semanticOverrides.try_emplace(category.id, value);
                        }
                    }
                }
            }
        }
    }
    if (!style.themePath.empty())
    {
        try
        {
            if (std::filesystem::path(style.themePath).is_relative())
            {
                style.themePath = (profile.path.parent_path() / style.themePath).lexically_normal().wstring();
            }
            style.theme = LoadTheme(style.themePath);
        }
        catch (const std::exception&)
        {
            style.theme.reset();
        }
    }
    style.appliedTabScheme = -1;
}
#undef SESSION_STYLE_NUMBERS
#undef SESSION_STYLE_STRINGS
#undef SESSION_WIDEN
#undef SESSION_WIDEN_IMPL
bool ValidEncoding(long long value)
{
    return (value >= 0 && value <= static_cast<int>(files::Encoding::Oem)) ||
           (value >= static_cast<int>(files::Encoding::CodePageBase) &&
            value <= static_cast<int>(files::Encoding::CodePageBase) + 65535 &&
            IsValidCodePage(static_cast<UINT>(value - static_cast<int>(files::Encoding::CodePageBase))));
}

} // namespace
void SaveRelaunchSession(MainFrame& frame, const std::filesystem::path& path, bool allDocuments, EditorDocument* active)
{
    if (!active)
    {
        active = frame.Active();
    }
    if (frame.searchDialog.hwnd)
    {
        frame.searchDialog.ReadFields();
    }
    AppSettings profile;
    profile.Initialize(true);
    profile.path = std::filesystem::absolute(path);
    profile.persistent = true;
    const bool reuse = std::filesystem::exists(profile.path);
    profile.WriteString(L"Session", L"Owner", SessionOwner);
    profile.WriteString(L"Session", L"UntitledCount", std::to_wstring(frame.untitledCount));
    size_t count = 0, activeIndex = 0;
    for (int i = 0; i < frame.tabs.GetPageCount(); ++i)
    {
        auto* d = static_cast<EditorDocument*>(frame.tabs.GetPageData(i));
        if (!allDocuments && d != active)
        {
            continue;
        }
        EnsureDocumentStyleConfigured(*d);
        if (d == active)
        {
            activeIndex = count;
        }
        auto section = L"Document" + std::to_wstring(count++);
        auto write = [&](const wchar_t* key, long long value)
        {
            profile.WriteString(section.c_str(), key, std::to_wstring(value));
        };
        profile.WriteString(section.c_str(), L"Path", d->path.wstring());
        profile.WriteString(section.c_str(), L"Untitled", d->untitled);
        // A user who declined save also declined any pending encoding/EOL edit.
        write(L"Encoding", d->encodingDirty && !d->path.empty() ? -1 : static_cast<int>(d->encoding));
        SaveStyle(profile, section, d->style);
        write(L"Eol", d->Modified() ? -1 : d->Send(SCI_GETEOLMODE));
        write(L"FastViewOffset", d->FastView() ? static_cast<long long>(d->fastView->Begin()) : 0);
        write(L"Caret", d->Send(SCI_GETCURRENTPOS));
        write(L"Anchor", d->Send(SCI_GETANCHOR));
        write(L"XOffset", d->Send(SCI_GETXOFFSET));
        write(L"ViewWhitespace", d->Send(SCI_GETVIEWWS));
        write(L"ViewEol", d->Send(SCI_GETVIEWEOL));
        write(L"IndentGuides", d->Send(SCI_GETINDENTATIONGUIDES));
        write(L"VirtualSpace", d->Send(SCI_GETVIRTUALSPACEOPTIONS));
        write(L"MoveExtendsSelection", d->Send(SCI_GETMOVEEXTENDSSELECTION));
        write(L"SelectionMode", d->Send(SCI_GETSELECTIONMODE));
        write(L"MainSelection", d->Send(SCI_GETMAINSELECTION));
        auto selections = d->Send(SCI_GETSELECTIONS);
        write(L"Selections", selections);
        for (LRESULT selection = 0; selection < selections; ++selection)
        {
            auto prefix = L"Selection" + std::to_wstring(selection);
            write((prefix + L".Caret").c_str(), d->Send(SCI_GETSELECTIONNCARET, selection));
            write((prefix + L".Anchor").c_str(), d->Send(SCI_GETSELECTIONNANCHOR, selection));
            write((prefix + L".CaretVirtual").c_str(), d->Send(SCI_GETSELECTIONNCARETVIRTUALSPACE, selection));
            write((prefix + L".AnchorVirtual").c_str(), d->Send(SCI_GETSELECTIONNANCHORVIRTUALSPACE, selection));
        }
        write(L"RectCaret", d->Send(SCI_GETRECTANGULARSELECTIONCARET));
        write(L"RectAnchor", d->Send(SCI_GETRECTANGULARSELECTIONANCHOR));
        write(L"RectCaretVirtual", d->Send(SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE));
        write(L"RectAnchorVirtual", d->Send(SCI_GETRECTANGULARSELECTIONANCHORVIRTUALSPACE));
        std::wstring collapsed;
#ifdef MULTIPAD4_SESSION_CAPTURE_TEST
#include "../tests/hooks/Session.cpp.01.inc"
#endif
        for (LRESULT line = d->Send(SCI_CONTRACTEDFOLDNEXT, 0); line >= 0;
             line = d->Send(SCI_CONTRACTEDFOLDNEXT, line + 1))
        {
            collapsed += std::to_wstring(line) + L" ";
        }
        profile.WriteString(section.c_str(), L"CollapsedFolds", collapsed);
        write(L"FirstVisibleLine", d->Send(SCI_GETFIRSTVISIBLELINE));
        write(L"Zoom", d->Send(SCI_GETZOOM));
        write(L"ReadOnly", d->Send(SCI_GETREADONLY));
        write(L"Wrap", d->Send(SCI_GETWRAPMODE));
        write(L"WrapStartIndent", d->Send(SCI_GETWRAPSTARTINDENT));
        write(L"WrapFlagLocation", d->Send(SCI_GETWRAPVISUALFLAGSLOCATION));
        write(L"MultipleSelection", d->Send(SCI_GETMULTIPLESELECTION));
        write(L"AdditionalSelectionTyping", d->Send(SCI_GETADDITIONALSELECTIONTYPING));
        write(L"Overtype", d->Send(SCI_GETOVERTYPE));
        write(L"WrapIndent", d->Send(SCI_GETWRAPINDENTMODE));
        write(L"WrapFlags", d->Send(SCI_GETWRAPVISUALFLAGS));
        write(L"LineNumbers", d->Send(SCI_GETMARGINWIDTHN, 0) != 0);
        write(L"BookmarkMargin", d->Send(SCI_GETMARGINWIDTHN, 1) != 0);
        write(L"EdgeVisible", d->Send(SCI_GETEDGEMODE) != EDGE_NONE);
        write(L"EdgeColumn", d->Send(SCI_GETEDGECOLUMN));
        write(L"EdgeMode", d->edgeMode);
        write(L"Scheme", d->style.scheme);
        write(L"Dialect", d->style.dialect);
        write(L"Dark", d->style.dark);
        write(L"Folding", d->style.folding);
        write(L"TabWidth", d->Send(SCI_GETTABWIDTH));
        write(L"IndentWidth", d->Send(SCI_GETINDENT));
        write(L"UseTabs", d->Send(SCI_GETUSETABS));
        write(L"TabIndents", d->Send(SCI_GETTABINDENTS));
        write(L"Backspace", d->Send(SCI_GETBACKSPACEUNINDENTS));
        write(L"FontKind", d->style.fontKind);
        write(L"PasteBoard", frame.runtime.pasteBoard == d->hwnd);
        profile.WriteString(section.c_str(), L"Find", d->search.findText);
        profile.WriteString(section.c_str(), L"Replace", d->search.replaceText);
        write(L"SearchFlags", d->search.flags);
        unsigned searchOptions = static_cast<unsigned>(d->search.wrap) | (static_cast<unsigned>(d->search.regex) << 1) |
                                 (static_cast<unsigned>(d->search.wildcard) << 2) |
                                 (static_cast<unsigned>(d->search.transformBackslashes) << 3) |
                                 (static_cast<unsigned>(d->search.dotMatchesNewline) << 4) |
                                 (static_cast<unsigned>(d->search.useBoostRegex) << 5) |
                                 (static_cast<unsigned>(d->search.closeAfterAction) << 6) |
                                 (static_cast<unsigned>(d->search.bookmarkMatches) << 7) |
                                 (static_cast<unsigned>(d->search.useMonospaced) << 8) |
                                 (static_cast<unsigned>(d->search.transparent) << 9) |
                                 (static_cast<unsigned>(d->search.closeAfterFind) << 10) |
                                 (static_cast<unsigned>(d->search.closeAfterReplace) << 11);
        write(L"SearchOptions", searchOptions);
#ifdef MULTIPAD4_SESSION_CAPTURE_TEST
#include "../tests/hooks/Session.cpp.02.inc"
#endif
        {
            auto saveHistory = [&](const wchar_t* prefix, const std::vector<std::wstring>& values)
            {
                const auto countKey = std::wstring(prefix) + L"Count";
                const auto count = (std::min)(values.size(), size_t(32));
                const auto previous =
                    reuse ? static_cast<size_t>(std::clamp(Number(profile, section, countKey.c_str(), 32), 0LL, 32LL))
                          : 0;
                write(countKey.c_str(), count);
                for (size_t i = 0; i < (std::max)(count, previous); ++i)
                {
                    profile.WriteString(section.c_str(), (prefix + std::to_wstring(i)).c_str(),
                                        i < count ? values[i] : L"");
                }
#ifdef MULTIPAD4_SESSION_CAPTURE_TEST
#include "../tests/hooks/Session.cpp.03.inc"
#endif
            };
            saveHistory(L"FindHistory", d->search.findHistory);
            saveHistory(L"ReplaceHistory", d->search.replaceHistory);
        }
        write(L"LineSelectionMode", d->runtime.lineSelectionMode);
        profile.WriteString(section.c_str(), L"TimestampTemplate", d->runtime.timestampTemplate);
        profile.WriteString(section.c_str(), L"DateTimeShort", d->runtime.dateTimeShort);
        profile.WriteString(section.c_str(), L"DateTimeLong", d->runtime.dateTimeLong);
        std::wstring bookmarks;
        LRESULT line = 0;
        while ((line = d->Send(SCI_MARKERNEXT, line, 1)) >= 0)
        {
            bookmarks += std::to_wstring(line++) + L" ";
        }
        profile.WriteString(section.c_str(), L"Bookmarks", bookmarks);
    }
    profile.WriteString(L"Session", L"Count", std::to_wstring(count));
    profile.WriteString(L"Session", L"Active", std::to_wstring(activeIndex));
    if (!profile.Save())
    {
        throw std::runtime_error("Cannot save the MDI relaunch session.");
    }
}
void RestoreRelaunchSession(MainFrame& frame, const std::filesystem::path& path)
{
    AppSettings profile;
    profile.Initialize(true);
    profile.path = std::filesystem::absolute(path);
    profile.persistent = true;
    if (profile.ReadString(L"Session", L"Owner") != SessionOwner)
    {
        throw std::runtime_error("This is not a MultiPad4 MDI session.");
    }
    auto count = std::clamp(Number(profile, L"Session", L"Count", 0), 0LL, 10000LL);
    auto activeIndex = Number(profile, L"Session", L"Active", 0);
    frame.untitledCount =
        max(frame.untitledCount,
            static_cast<unsigned>(std::clamp(Number(profile, L"Session", L"UntitledCount", 0), 0LL, 1000000LL)));
    EditorDocument* active = nullptr;
    for (long long i = 0; i < count; ++i)
    {
        auto section = L"Document" + std::to_wstring(i);
        auto read = [&](const wchar_t* key, long long fallback)
        {
            return Number(profile, section, key, fallback);
        };
        auto file = profile.ReadString(section.c_str(), L"Path");
        auto encoding = read(L"Encoding", -1);
        if (!ValidEncoding(encoding))
        {
            encoding = -1;
        }
        EditorDocument* d = nullptr;
        bool exists = false;
        if (!file.empty())
        {
            HANDLE probe =
                CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (probe != INVALID_HANDLE_VALUE)
            {
                BY_HANDLE_FILE_INFORMATION info{};
                exists =
                    GetFileInformationByHandle(probe, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
                CloseHandle(probe);
            }
            else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
            {
                frame.Error(std::runtime_error("Cannot access a file from the relaunch session."));
                continue;
            }
        }
        if (!file.empty() && !exists)
        {
            // Never attach a missing/unreadable path to a newly blank document:
            // the original might reappear before a subsequent ordinary Save.
            frame.Error(std::runtime_error("A file from the relaunch session is missing or is not a regular file."));
            continue;
        }
        if (exists)
        {
            if (!frame.Open(file, encoding >= 0 ? std::optional{static_cast<files::Encoding>(encoding)} : std::nullopt))
            {
                continue;
            }
            d = frame.Active();
        }
        else
        {
            d = frame.NewDocument(false);
            if (!d)
            {
                continue;
            }
            if (encoding >= 0)
            {
                d->encoding = static_cast<files::Encoding>(encoding);
            }
            d->untitled = profile.ReadString(section.c_str(), L"Untitled", d->untitled.c_str());
        }
        if (!d)
        {
            continue;
        }
        if (i == activeIndex)
        {
            active = d;
        }
        d->style.scheme = static_cast<int>(read(L"Scheme", 0));
        d->style.dialect = static_cast<int>(read(L"Dialect", 0));
        d->style.dark = read(L"Dark", 0) != 0;
        d->style.folding = read(L"Folding", 0) != 0;
        d->style.fontKind = static_cast<int>(read(L"FontKind", -1));
        RestoreStyle(profile, section, d->style);
        d->ConfigureLexer();
        d->Send(SCI_SETWRAPMODE, std::clamp(read(L"Wrap", 0), 0LL, static_cast<long long>(SC_WRAP_AUTO)));
        d->Send(SCI_SETWRAPSTARTINDENT, std::clamp(read(L"WrapStartIndent", 0), 0LL, 1000000LL));
        d->Send(SCI_SETWRAPVISUALFLAGSLOCATION, read(L"WrapFlagLocation", 0) & 3);
        d->Send(SCI_SETMULTIPLESELECTION, read(L"MultipleSelection", 1) != 0);
        d->Send(SCI_SETADDITIONALSELECTIONTYPING, read(L"AdditionalSelectionTyping", 1) != 0);
        d->Send(SCI_SETOVERTYPE, read(L"Overtype", 0) != 0);
        d->Send(SCI_SETWRAPINDENTMODE, std::clamp(read(L"WrapIndent", 0), 0LL, 3LL));
        d->Send(SCI_SETWRAPVISUALFLAGS, read(L"WrapFlags", 0));
        d->Send(SCI_SETZOOM, std::clamp(read(L"Zoom", 100), 10LL, 500LL));
        d->Send(SCI_SETMARGINWIDTHN, 0, read(L"LineNumbers", 1) ? MulDiv(54, GetDpiForWindow(d->hwnd), 96) : 0);
        d->Send(SCI_SETMARGINWIDTHN, 1, read(L"BookmarkMargin", 0) ? MulDiv(16, GetDpiForWindow(d->hwnd), 96) : 0);
        d->Send(SCI_SETTABWIDTH, std::clamp(read(L"TabWidth", 4), 1LL, 256LL));
        d->Send(SCI_SETINDENT, std::clamp(read(L"IndentWidth", 4), 0LL, 256LL));
        d->Send(SCI_SETUSETABS, read(L"UseTabs", 0));
        d->Send(SCI_SETTABINDENTS, read(L"TabIndents", 1));
        d->Send(SCI_SETBACKSPACEUNINDENTS, read(L"Backspace", 2));
        auto eol = read(L"Eol", -1);
        if (eol >= SC_EOL_CRLF && eol <= SC_EOL_LF)
        {
            d->Send(SCI_SETEOLMODE, eol);
        }
        d->edgeMode = read(L"EdgeMode", EDGE_LINE) == EDGE_BACKGROUND ? EDGE_BACKGROUND : EDGE_LINE;
        d->Send(SCI_SETEDGECOLUMN, std::clamp(read(L"EdgeColumn", 80), 0LL, 1000000LL));
        SetDocumentEdgeMode(*d, read(L"EdgeVisible", 0) ? d->edgeMode : EDGE_NONE);
        d->runtime.lineSelectionMode = static_cast<int>(std::clamp(read(L"LineSelectionMode", 1), 0LL, 2LL));
        d->runtime.timestampTemplate =
            profile.ReadString(section.c_str(), L"TimestampTemplate", d->runtime.timestampTemplate.c_str());
        d->runtime.dateTimeShort =
            profile.ReadString(section.c_str(), L"DateTimeShort", d->runtime.dateTimeShort.c_str());
        d->runtime.dateTimeLong = profile.ReadString(section.c_str(), L"DateTimeLong", d->runtime.dateTimeLong.c_str());
        if (read(L"PasteBoard", 0))
        {
            frame.runtime.pasteBoard = d->hwnd;
            frame.runtime.clipboardSequence = GetClipboardSequenceNumber();
        }
        d->search.findText = profile.ReadString(section.c_str(), L"Find");
        d->search.replaceText = profile.ReadString(section.c_str(), L"Replace");
        d->search.flags = static_cast<int>(read(L"SearchFlags", 0));
        auto searchOptions = read(L"SearchOptions", 1);
        d->search.wrap = (searchOptions & 1) != 0;
        d->search.regex = (searchOptions & 2) != 0;
        d->search.wildcard = (searchOptions & 4) != 0;
        d->search.transformBackslashes = (searchOptions & 8) != 0;
        d->search.dotMatchesNewline = (searchOptions & 16) != 0;
        d->search.useBoostRegex = (searchOptions & 32) != 0;
        d->search.closeAfterAction = (searchOptions & 64) != 0;
        d->search.bookmarkMatches = (searchOptions & 128) != 0;
        d->search.useMonospaced = (searchOptions & 256) != 0;
        d->search.transparent = (searchOptions & 512) != 0;
        d->search.closeAfterFind = (searchOptions & 1024) != 0;
        d->search.closeAfterReplace = (searchOptions & 2048) != 0;
        d->search.findHistory.clear();
        d->search.replaceHistory.clear();
        auto restoreHistory = [&](const wchar_t* prefix, std::vector<std::wstring>& values)
        {
            const auto count = std::clamp(read((std::wstring(prefix) + L"Count").c_str(), 32), 0LL, 32LL);
            for (long long i = 0; i < count; ++i)
            {
                auto value = profile.ReadString(section.c_str(), (prefix + std::to_wstring(i)).c_str());
                if (!value.empty())
                {
                    values.push_back(std::move(value));
                }
            }
        };
        restoreHistory(L"FindHistory", d->search.findHistory);
        restoreHistory(L"ReplaceHistory", d->search.replaceHistory);
        std::wistringstream bookmarks(profile.ReadString(section.c_str(), L"Bookmarks"));
        LRESULT line = 0;
        while (bookmarks >> line)
        {
            if (line >= 0 && line < d->Send(SCI_GETLINECOUNT))
            {
                d->Send(SCI_MARKERADD, line, 0);
            }
        }
        if (d->FastView())
        {
            d->fastView->Seek(static_cast<unsigned long long>((std::max)(0LL, read(L"FastViewOffset", 0))));
        }
        auto length = d->Send(SCI_GETLENGTH);
        d->Send(SCI_SETSEL, std::clamp<LRESULT>(read(L"Anchor", 0), 0, length),
                std::clamp<LRESULT>(read(L"Caret", 0), 0, length));
        d->Send(SCI_SETVIEWWS, std::clamp(read(L"ViewWhitespace", 0), 0LL, 3LL));
        d->Send(SCI_SETVIEWEOL, read(L"ViewEol", 0) != 0);
        d->Send(SCI_SETINDENTATIONGUIDES, std::clamp(read(L"IndentGuides", 0), 0LL, 3LL));
        d->Send(SCI_SETVIRTUALSPACEOPTIONS, read(L"VirtualSpace", 0) & 7);
        auto selections = std::clamp(read(L"Selections", 1), 1LL, 10000LL);
        d->Send(SCI_CLEARSELECTIONS);
        for (long long selection = 0; selection < selections; ++selection)
        {
            auto prefix = L"Selection" + std::to_wstring(selection);
            auto caret = std::clamp<LRESULT>(read((prefix + L".Caret").c_str(), read(L"Caret", 0)), 0, length);
            auto anchor = std::clamp<LRESULT>(read((prefix + L".Anchor").c_str(), read(L"Anchor", 0)), 0, length);
            if (!selection)
            {
                d->Send(SCI_SETSELECTION, caret, anchor);
            }
            else
            {
                d->Send(SCI_ADDSELECTION, caret, anchor);
            }
            d->Send(SCI_SETSELECTIONNCARETVIRTUALSPACE, selection,
                    std::clamp(read((prefix + L".CaretVirtual").c_str(), 0), 0LL, 1000000LL));
            d->Send(SCI_SETSELECTIONNANCHORVIRTUALSPACE, selection,
                    std::clamp(read((prefix + L".AnchorVirtual").c_str(), 0), 0LL, 1000000LL));
        }
        d->Send(SCI_SETMAINSELECTION, std::clamp(read(L"MainSelection", 0), 0LL, selections - 1));
        auto mode = std::clamp(read(L"SelectionMode", SC_SEL_STREAM), 0LL, 3LL);
        d->Send(SCI_CHANGESELECTIONMODE, mode);
        d->Send(SCI_SETMOVEEXTENDSSELECTION, read(L"MoveExtendsSelection", 0) != 0);
        if (mode == SC_SEL_RECTANGLE || mode == SC_SEL_THIN)
        {
            d->Send(SCI_SETRECTANGULARSELECTIONCARET, std::clamp<LRESULT>(read(L"RectCaret", 0), 0, length));
            d->Send(SCI_SETRECTANGULARSELECTIONANCHOR, std::clamp<LRESULT>(read(L"RectAnchor", 0), 0, length));
            d->Send(SCI_SETRECTANGULARSELECTIONCARETVIRTUALSPACE,
                    std::clamp(read(L"RectCaretVirtual", 0), 0LL, 1000000LL));
            d->Send(SCI_SETRECTANGULARSELECTIONANCHORVIRTUALSPACE,
                    std::clamp(read(L"RectAnchorVirtual", 0), 0LL, 1000000LL));
        }
        d->Send(SCI_COLOURISE, 0, -1);
        std::wistringstream collapsed(profile.ReadString(section.c_str(), L"CollapsedFolds"));
        while (collapsed >> line)
        {
            if (line >= 0 && line < d->Send(SCI_GETLINECOUNT) &&
                (d->Send(SCI_GETFOLDLEVEL, line) & SC_FOLDLEVELHEADERFLAG))
            {
                d->Send(SCI_FOLDLINE, line, SC_FOLDACTION_CONTRACT);
            }
        }
        d->Send(SCI_SETXOFFSET, std::clamp(read(L"XOffset", 0), 0LL, 10000000LL));
        d->Send(SCI_SETFIRSTVISIBLELINE, max(0LL, read(L"FirstVisibleLine", 0)));
        d->Send(SCI_SETREADONLY, read(L"ReadOnly", 0) != 0);
    }
    if (active)
    {
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i)
        {
            if (frame.tabs.GetPageData(i) == active)
            {
                frame.tabs.SetActivePage(i);
                break;
            }
        }
    }
    frame.Refresh();
    // Only delete internal one-shot relaunch files, never an arbitrary session
    // file supplied by a caller or a file outside the process temp directory.
    if (profile.path.filename().wstring().starts_with(L"MultiPad4-relaunch-") &&
        profile.path.parent_path() == std::filesystem::temp_directory_path())
    {
        std::error_code error;
        std::filesystem::remove(profile.path, error);
    }
}

namespace
{
constexpr std::string_view ExitSessionVersion = "MultiPad4.ExitSession.1";
enum ExitTabKind
{
    CleanTab,
    EditedTab,
    EditedMappedTab
};
constexpr uint64_t DetectExitEncoding = UINT64_MAX;
constexpr size_t SessionChunk = 1024 * 1024;

std::filesystem::path ExitSessionPath(const MainFrame& frame)
{
    auto path = frame.settings.path;
    path += L".session";
    return path;
}

bool LockExitSession(MainFrame& frame)
{
    if (frame.exitSessionLock)
    {
        return true;
    }
    auto path = ExitSessionPath(frame);
    path += L".lock";
    std::filesystem::create_directories(path.parent_path());
    HANDLE lock = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE)
    {
        if (GetLastError() == ERROR_SHARING_VIOLATION)
        {
            frame.exitSessionEligible = false;
            return false;
        }
        throw std::runtime_error("Cannot lock the session file.");
    }
    frame.exitSessionLock.reset(lock);
    return true;
}

// Keep lengths separate from the text so embedded NULs and original line endings survive.
template <size_t N> void WriteFields(const files::ChunkConsumer& consume, const uint64_t (&fields)[N])
{
    consume({reinterpret_cast<const char*>(fields), sizeof(fields)});
}

struct ExitTab
{
    std::filesystem::path path;
    std::wstring title;
    uint64_t offset, size, kind;
    std::optional<files::Encoding> encoding;
    int eol;
    bool readOnly;
};
} // namespace

bool SaveExitSession(MainFrame& frame, ExitSessionContents contents)
{
    if (!frame.exitSessionEligible || !frame.settings.persistent || !frame.settings.Get(ID_RESTORE_EXIT_SESSION))
    {
        return false;
    }
    if (!LockExitSession(frame))
    {
        return false;
    }
    SaveSessionSnapshot(frame, ExitSessionPath(frame), contents);
    return true;
}

void SaveSessionSnapshot(MainFrame& frame, const std::filesystem::path& path, ExitSessionContents contents)
{
    const int count = frame.tabs.GetPageCount();
    for (int i = 0; i < count; ++i)
    {
        EnsureDocumentStyleConfigured(*static_cast<EditorDocument*>(frame.tabs.GetPageData(i)));
    }
    files::WriteAtomicChunks(
        path,
        [&](const files::ChunkConsumer& consume)
        {
            consume(ExitSessionVersion);
            WriteFields(consume, {uint64_t(count), uint64_t(frame.tabs.GetActivePage() + 1), frame.untitledCount});
            for (int i = 0; i < count; ++i)
            {
                const auto& document = *static_cast<EditorDocument*>(frame.tabs.GetPageData(i));
                const bool includeEdits = contents == ExitSessionContents::IncludeUnsaved && document.Modified();
                const auto kind = includeEdits ? (document.FastView() ? EditedMappedTab : EditedTab) : CleanTab;
                const uint64_t size = kind == EditedMappedTab ? document.fastView->Model().FileSize()
                                      : kind == EditedTab     ? static_cast<uint64_t>(document.Send(SCI_GETLENGTH))
                                                              : 0;
                const auto& path = document.path.native();
                const auto& title = document.untitled;
                // Reopen named files using their on-disk encoding after discarding a conversion.
                const uint64_t encoding = !includeEdits && document.encodingDirty && !path.empty()
                                              ? DetectExitEncoding
                                              : static_cast<unsigned>(document.encoding);
                WriteFields(consume, {path.size(), title.size(), size, static_cast<uint64_t>(kind), encoding,
                                      static_cast<uint64_t>(document.Send(SCI_GETEOLMODE)),
                                      document.Send(SCI_GETREADONLY) != 0});
                consume({reinterpret_cast<const char*>(path.data()), path.size() * sizeof(wchar_t)});
                consume({reinterpret_cast<const char*>(title.data()), title.size() * sizeof(wchar_t)});
                if (kind == EditedMappedTab)
                {
                    document.fastView->Model().Write(consume);
                }
                else if (kind == EditedTab && size)
                {
                    const auto segments = document.Segments(0, static_cast<size_t>(size));
                    consume(segments.first);
                    if (!segments.second.empty())
                    {
                        consume(segments.second);
                    }
                }
            }
        });
}

void RestoreExitSession(MainFrame& frame)
{
    if (!frame.exitSessionEligible || !frame.settings.persistent || !frame.settings.Get(ID_RESTORE_EXIT_SESSION))
    {
        return;
    }
    // A failed restore must leave the previous snapshot available on disk.
    frame.exitSessionEligible = false;
    if (!LockExitSession(frame))
    {
        return;
    }
    const auto path = ExitSessionPath(frame);
    if (std::filesystem::exists(path))
    {
        RestoreSessionSnapshot(frame, path);
    }
    frame.exitSessionEligible = true;
}

void RestoreSessionSnapshot(MainFrame& frame, const std::filesystem::path& path)
{
    files::MappedFile snapshot(path);
    uint64_t cursor = 0;
    auto require = [](bool valid)
    {
        if (!valid)
        {
            throw std::runtime_error("The saved session is incomplete or invalid.");
        }
    };
    auto read = [&](void* dest, size_t length)
    {
        require(length <= snapshot.Size() - cursor);
        snapshot.Visit(cursor, length,
                       [&](std::string_view bytes)
                       {
                           std::memcpy(dest, bytes.data(), length);
                       });
        cursor += length;
    };
    std::string version(ExitSessionVersion.size(), '\0');
    read(version.data(), version.size());
    require(version == ExitSessionVersion);
    uint64_t header[3]{};
    read(header, sizeof(header));
    const auto [count, active, untitledCount] = header;
    require(count <= INT_MAX && active <= count && untitledCount <= UINT_MAX);
    auto readString = [&](uint64_t size)
    {
        require(size <= 32767);
        std::wstring value(static_cast<size_t>(size), L'\0');
        if (size)
        {
            read(value.data(), value.size() * sizeof(wchar_t));
        }
        require(value.find(L'\0') == std::wstring::npos);
        return value;
    };

    std::vector<ExitTab> entries;
    for (uint64_t i = 0; i < count; ++i)
    {
        uint64_t fields[7]{};
        read(fields, sizeof(fields));
        const auto [pathLength, titleLength, size, kind, encoding, eol, readOnly] = fields;
        auto file = std::filesystem::path(readString(pathLength));
        auto title = readString(titleLength);
        const bool detectEncoding = kind == CleanTab && !file.empty() && encoding == DetectExitEncoding;
        require(kind <= EditedMappedTab && (kind != CleanTab || !size) &&
                (detectEncoding || (encoding <= INT_MAX && ValidEncoding(static_cast<long long>(encoding)))) &&
                eol <= SC_EOL_LF && readOnly <= 1);
        require((file.empty() || file.is_absolute()) && size <= snapshot.Size() - cursor);
        entries.push_back({std::move(file), std::move(title), cursor, size, kind,
                           detectEncoding ? std::nullopt : std::optional(static_cast<files::Encoding>(encoding)),
                           static_cast<int>(eol), readOnly != 0});
        cursor += size;
    }
    require(cursor == snapshot.Size());

    EditorDocument* activeDocument = nullptr;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const auto& entry = entries[i];
        if (entry.kind == CleanTab && !entry.path.empty())
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(entry.path, error))
            {
                continue;
            }
            if (!frame.Open(entry.path, entry.encoding))
            {
                continue;
            }
            auto* restored = frame.Active();
            // Fast View handles this message in its window subclass.
            if (entry.readOnly)
            {
                ::SendMessageW(restored->hwnd, SCI_SETREADONLY, TRUE, 0);
            }
            if (i + 1 == active)
            {
                activeDocument = restored;
            }
            continue;
        }
        auto document = std::make_unique<EditorDocument>();
        document->path = entry.path;
        document->untitled = entry.title;
        if (!document->Create(frame.tabs, false))
        {
            throw std::runtime_error("Cannot create a restored editor.");
        }
        ApplyDocumentPreferences(frame, *document, false);
        if (entry.path.empty())
        {
            ApplyDefaultDocumentTheme(*document);
        }
        auto body = [&](const files::ChunkConsumer& consume)
        {
            for (uint64_t offset = 0; offset < entry.size;)
            {
                const auto length = static_cast<size_t>((std::min)(entry.size - offset, uint64_t(SessionChunk)));
                snapshot.Visit(entry.offset + offset, length, consume);
                offset += length;
            }
        };
        if (entry.kind == EditedMappedTab)
        {
            wchar_t directory[MAX_PATH]{}, temporary[MAX_PATH]{};
            const auto length = GetTempPathW(_countof(directory), directory);
            if (!length || length >= _countof(directory) || !GetTempFileNameW(directory, L"MPE", 0, temporary))
            {
                throw std::runtime_error("Cannot create a temporary file for the restored mapped document.");
            }
            struct TemporaryFile
            {
                const wchar_t* path;
                ~TemporaryFile()
                {
                    DeleteFileW(path);
                }
            } cleanup{temporary};
            files::WriteAtomicChunks(temporary, body);
            auto view =
                std::make_unique<FastFileView>(*document, temporary, files::ReadOptions{}, entry.encoding, true);
            view->Attach();
            view->SetReadOnly(entry.readOnly);
            document->fastView = std::move(view);
        }
        else if (entry.kind == EditedTab)
        {
            require(entry.size <= PTRDIFF_MAX);
            const auto options = entry.size >= files::LargeFileThreshold
                                     ? SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE
                                     : 0;
            document->LoadStream(static_cast<size_t>(entry.size), options,
                                 [&](const files::ChunkConsumer& consume)
                                 {
                                     body(consume);
                                     return entry.encoding.value();
                                 });
        }
        else if (i + 1 == active || active == 0)
        {
            document->ConfigureLexer();
        }
        else
        {
            MarkDocumentStylePending(*document);
        }
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): entry encoding is validated before restoration.
        document->encoding = entry.encoding.value();
        document->encodingDirty = entry.kind != CleanTab;
        document->Send(SCI_SETEOLMODE, entry.eol);
        document->Send(SCI_SETREADONLY, entry.readOnly);
        SnapshotDocument(*document);
        auto* restored = frame.AddDocument(std::move(document));
        if (!restored->path.empty() && !restored->FastView())
        {
            frame.plugins.Notify(NPPN_FILEOPENED, frame.plugins.Buffer(restored));
        }
        if (i + 1 == active)
        {
            activeDocument = restored;
        }
    }
    frame.untitledCount = (std::max)(frame.untitledCount, static_cast<unsigned>(untitledCount));
    if (activeDocument)
    {
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i)
        {
            if (frame.tabs.GetPageData(i) != activeDocument)
            {
                continue;
            }
            frame.tabs.SetActivePage(i);
            break;
        }
    }
    frame.Refresh();
}
