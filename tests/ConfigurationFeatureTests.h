#pragma once
#include "../src/LanguageConfiguration.h"
#include "../src/ConfigurationXml.h"
#include "../src/ThemeDialog.h"
#include "../src/CompletionEngine.h"
#include "../src/FrameCommands.h"
#include "../plugins/PluginApi.h"
#include "LexerMetrics.h"
#include "LexerBaselineTests.h"
#include "StyleDialogTests.h"
#include <source_location>
#include <fstream>
#include <chrono>
#include "../src/LexerDetection.h"
inline int ReferenceCSVDelimiter(const EditorDocument& d) {
    auto endPos = d.Send(SCI_GETLINECOUNT) > 2 ? d.Send(SCI_POSITIONFROMLINE, 2) : d.Send(SCI_GETLENGTH);
    if (endPos <= 0) return 0;
    std::string text(static_cast<size_t>(endPos) + 1, '\0');
    Sci_TextRangeFull range{{0, endPos}, text.data()};
    d.Send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
    const char* ptr = text.data();
    int table[32 * 2]{};
    int offset = 0;
    const char* const end = ptr + endPos;
#if defined(_WIN64)
    uint64_t maskSet = 0;
    while (ptr < end) {
        const uint8_t ch = *ptr++;
        constexpr uint64_t mask = (1 << '\r') | (1 << '\n') | (1 << '\t') | (UINT64_C(1) << ',') | (UINT64_C(1) << ';');
        if (ch == '|' || (ch <= ';' && (mask & (UINT64_C(1) << ch)) != 0)) {
            if (ch == '\r' || ch == '\n') {
                offset = 32;
                if (ch == '\r' && *ptr == '\n') {
                    ++ptr;
                }
            } else {
                const unsigned index = offset + (ch & 31);
                maskSet |= UINT64_C(1) << index;
                table[index] += 1;
            }
        }
    }
    const uint32_t mask = static_cast<uint32_t>((maskSet & UINT32_MAX) & (maskSet >> 32));
#else
    while (ptr < end) {
        const uint8_t ch = *ptr++;
        if (ch == ',' || ch == '\t' || ch == ';' || ch == '|') {
            const unsigned index = offset + (ch & 31);
            table[index] += 1;
        } else if (ch == '\r' || ch == '\n') {
            offset = 32;
            if (ch == '\r' && *ptr == '\n') {
                ++ptr;
            }
        }
    }
    uint32_t mask = 0;
    {
        uint32_t value = ('\t') | ((',' & 31) << 8) | (('|' & 31) << 16) | ((';' & 31) << 24);
        while (value) {
            const int index = value & 0xff;
            if (table[index] && table[32 + index]) {
                mask |= 1U << index;
            }
            value >>= 8;
        }
    }
#endif // _WIN64

    constexpr uint32_t preferred = ';' | ('|' << 8) | ('\t' << 16) | (',' << 24);
    uint8_t delimiter = '\0';
    if (mask != 0) { // delimiter occurs in both row
        uint32_t value = preferred;
        int maxColumn = 0;
        while (value != 0) {
            const int index = value & 31;
            if (mask & (1U << index)) {
                const int first = table[index];
                const int second = table[32 + index];
                const int column = std::min(first, second);
                if (column > maxColumn && column >= 4 * abs(first - second)) { // 75%
                    maxColumn = column;
                    delimiter = static_cast<uint8_t>(value & 0xff);
                }
            }
            value >>= 8;
        }
    }
    if (delimiter == 0) {
        uint32_t value = preferred;
        int maxColumn = 0;
        while (value != 0) {
            const int index = value & 31;
            const int column = table[index] + table[32 + index];
            if (column > maxColumn) {
                maxColumn = column;
                delimiter = static_cast<uint8_t>(value & 0xff);
            }
            value >>= 8;
        }
    }
#if 0
	watch.Stop();
	watch.ShowLog(__func__);
#endif
    if (delimiter != 0) {
        return delimiter;
    }

    return 0;
}
inline void RunConfigurationFeatureTests(MainFrame& frame, const std::filesystem::path& directory,
                                         const std::filesystem::path& fixture) {
    auto require = [](bool ok, std::source_location location = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Configuration assertion at " + std::to_string(location.line()));
    };
    std::filesystem::create_directories(directory);
    {
        auto probe = frame.NewDocument();
        require(probe != nullptr);
        probe->path = directory / L"cached.cpp";
        probe->Load({"int value=42;\n"});
        ConfigureDocumentStyle(*probe);
        auto owner = probe->style.configuration;
        auto baseline = LexerDocumentBaseline(*probe);
        ConfigureDocumentStyle(*probe);
        require(owner == probe->style.configuration && baseline == LexerDocumentBaseline(*probe));
        probe->style.fontSize += 1;
        ConfigureDocumentStyle(*probe);
        require(owner != probe->style.configuration);
        probe->style = {};
        probe->path = L"script.unknown";
        probe->Load({"#!/usr/bin/python\nprint(42)\n"});
        ConfigureDocumentStyle(*probe);
        require(probe->style.languageId == "python");
        probe->Send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("#!/bin/bash\necho 42\n"));
        ConfigureDocumentStyle(*probe);
        require(probe->style.languageId == "bash");
        for (const auto& text :
             std::vector<std::string>{"", "a,b\nc,d", std::string(65535, 'a') + "\r\nb;c;d\r\n",
                                      std::string(200000, 'a') + ";b;c\r\n" + std::string(200000, 'a') + ";b;c"}) {
            probe->Send(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            const auto expected = ReferenceCSVDelimiter(*probe);
            require(DetectDocumentCSVDelimiter(*probe) == expected);
        }
        // Both modes use the real save path; reset only the cache to measure the old repeated preparation.
        std::ofstream report(directory / L"save-style-pairs.csv");
        report << "case,mode,sample,milliseconds,snapshot_reused\n";
        for (const auto& name : {L"cached.cpp", L"cached.py", L"cached.html"}) {
            probe->style = {};
            probe->path = directory / name;
            probe->Load({"value = 42;\n"});
            ConfigureDocumentStyle(*probe);
            for (int sample = 0; sample < 15; ++sample)
                for (bool force : {true, false}) {
                    if (force) probe->style.effectiveStyleInputs.reset();
                    auto previous = probe->style.configuration;
                    auto begin = std::chrono::steady_clock::now();
                    require(frame.SaveTo(*probe, probe->path));
                    auto ms =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                    report << ConfigurationUtf8(name) << ',' << (force ? "rebuild" : "cached") << ',' << sample << ','
                           << ms << ',' << (previous == probe->style.configuration) << '\n';
                    if (!force) require(previous == probe->style.configuration);
                }
            require(frame.SaveTo(*probe, directory / (std::wstring(name) + L".txt")));
        }
        probe->style = {};
        probe->path = L"large.csv";
        probe->Load({std::string(2 * 1024 * 1024, 'a') + ";b;c\r\n" + std::string(2 * 1024 * 1024, 'a') + ";b;c\r\n"});
        for (int sample = 0; sample < 15; ++sample)
            for (bool force : {true, false}) {
                auto begin = std::chrono::steady_clock::now();
                auto delimiter = force ? ReferenceCSVDelimiter(*probe) : DetectDocumentCSVDelimiter(*probe);
                auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                require(delimiter == ';');
                report << "large.csv," << (force ? "whole-lines" : "chunked") << ',' << sample << ',' << ms << ",0\n";
            }
        report.close();
        require(bool(report));
        probe->Send(SCI_SETSAVEPOINT);
    }
    auto write = [&](const wchar_t* name, const std::string& data) {
        auto path = directory / name;
        std::ofstream out(path, std::ios::binary);
        out << data;
        out.close();
        require(bool(out));
        return path;
    };
    auto rejects = [&](const std::string& data) {
        auto path = write(L"invalid.xml", data);
        try {
            LoadTheme(path);
            return false;
        } catch (const std::exception&) {
            return true;
        }
    };
    require(rejects("<!DOCTYPE theme SYSTEM 'file:///nonexistent'><theme version='1'/>"));
    require(rejects("<theme version='99'/>"));
    require(rejects("<NotepadPlus><LexerStyles/><GlobalStyles/></NotepadPlus>"));
    require(rejects("<theme version='1'><LexerStyles/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.number' fgColor='112233'/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.number' fontStyle='1'/></theme>"));

    require(rejects("<theme version='1'><style id='cpp.keyword' fg='zz0000'/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.keyword' foreground='112233'/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.keyword' size='-1'/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.keyword' font='bad;font'/></theme>"));
    require(rejects("<theme version='1'><style id='cpp.keyword'/><style id='cpp.keyword'/></theme>"));
    require(rejects("<theme version='1'><keywords language='cpp' slot='15'>bad</keywords></theme>"));
    require(rejects("<theme version='1'><style id='cpp.keyword' clear='bogus'/></theme>"));
    auto rejectsLegacy = [&](const wchar_t* value) {
        try {
            ValidateLegacyStyle(value);
            return false;
        } catch (const std::exception&) {
            return true;
        }
    };
    ValidateLegacyStyle(L"  ; #comment\n; fore:#0a1B2c; back:inherit; font:Consolas; size:-512; alpha:65535; "
                        L"outline:0; weight:700; charset:1; case; bold; italic; underline; strike; strikeout; "
                        L"overline; eolfilled; notbold; notitalic; x-custom:ok ; ");
    require(rejectsLegacy(L"unknownflag"));
    require(rejectsLegacy(L"fore:#12345"));
    require(rejectsLegacy(L"back:#12345g"));
    require(rejectsLegacy(L"size:-513"));
    require(rejectsLegacy(L"size:65536"));
    require(rejectsLegacy(L"size:nan"));
    require(rejectsLegacy(L"alpha:12px"));
    require(rejectsLegacy(std::wstring(L"font:").append(129, L'a').c_str()));
    require(rejectsLegacy(std::wstring(8193, L' ').c_str()));
    auto fallbackTheme = LoadTheme(
        write(L"fallbacks.xml", "<theme version='1'><style id='cpp.preprocessor' fg='112233'/><style id='cpp.string' "
                                "fg='223344'/><style id='cpp.function' fg='334455' decorations='5'/></theme>"));
    require(ThemeStyleValue(*fallbackTheme, "cpp.macro") == L"; fore:#112233");
    require(ThemeStyleValue(*fallbackTheme, "cpp.escapesequence") == L"; fore:#223344");
    require(ThemeStyleValue(*fallbackTheme, "cpp.functiondefinition") ==
            L"; fore:#334455; bold:1; italic:0; underline:1");
    auto native =
        LoadTheme(write(L"清除.xml", "<theme version='1' name='test'><style id='cpp.interface' decorations='0'/><style "
                                     "id='cpp.number' clear='fg,bg,font,size,decorations'/><x-optional/></theme>"));
    require(native->styles.at("cpp.interface").decorations == 0 && native->styles.at("cpp.number").clearForeground);
    SaveNativeTheme(*native, directory / L"roundtrip.xml");
    auto roundtrip = LoadTheme(directory / L"roundtrip.xml");
    require(ThemeStyleValue(*roundtrip, "cpp.number") == ThemeStyleValue(*native, "cpp.number"));
    HANDLE locked = CreateFileW((directory / L"roundtrip.xml").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(locked != INVALID_HANDLE_VALUE);
    bool saveRejected = false;
    try {
        SaveNativeTheme(*native, directory / L"roundtrip.xml");
    } catch (const std::exception&) {
        saveRejected = true;
    }
    CloseHandle(locked);
    require(saveRejected);
    require(LoadTheme(directory / L"roundtrip.xml")->styles.contains("cpp.interface"));
    const std::wstring wide = L"<?xml version='1.0' encoding='UTF-16'?><theme version='1' name='中文'><style "
                              L"id='cpp.number' fg='112233'/></theme>";
    std::string utf16 = "\xff\xfe";
    utf16.append(reinterpret_cast<const char*>(wide.data()), wide.size() * sizeof(wchar_t));
    require(LoadTheme(write(L"utf16.xml", utf16))->name == L"中文");
    auto theme = LoadTheme(fixture);
    require(theme->styles.at("cpp.keyword").foreground == 0x123456);
    require(theme->styles.at("cpp.comment.line").foreground == 0x993399);
    require(theme->keywords.at({"cpp", 0}).find("multipad_keyword") != std::string::npos);
    bool unsupported = false;
    for (const auto& diagnostic : theme->diagnostics)
        unsupported |= diagnostic.status == "unsupported";
    require(unsupported);
    auto base = CurrentConfiguration();
    auto changed = ConfigurationWithTheme(base, *theme);
    require(changed->languages[3]->rulesVersion != base->languages[3]->rulesVersion);
    auto oldOwner = GetCompletionCache(*base->languages[3]).owner;
    auto newOwner = GetCompletionCache(*changed->languages[3]).owner;
    require(oldOwner != newOwner && oldOwner == base->languages[3]);
    auto first = frame.NewDocument();
    auto second = frame.NewDocument();
    require(first && second);
    first->path = L"one.cpp";
    first->Load({"int value = 42; // line\n/* block */\n"});
    ConfigureDocumentStyle(*first);
    second->path = L"two.py";
    second->Load({"def example():\n    return 42\n"});
    ConfigureDocumentStyle(*second);
    auto isolated = LexerDocumentBaseline(*second);
    auto secondColor = second->Send(SCI_STYLEGETFORE, SCE_PY_NUMBER);
    first->style.semanticOverrides["editor.selection"] = L"back:#070809";
    ConfigureDocumentStyle(*first);
    require((first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK) & 0xffffff) == RGB(7, 8, 9));
    first->style.semanticOverrides.clear();
    first->style.theme = theme;
    ConfigureDocumentStyle(*first);
    char face[256]{};
    first->Send(SCI_STYLEGETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(face));
    require(std::string(face) == "Courier New");
    require(first->Send(SCI_STYLEGETFORE, SCE_C_WORD) == RGB(0x12, 0x34, 0x56));
    require(first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) == RGB(0x65, 0x43, 0x21));
    require(first->Send(SCI_STYLEGETFORE, SCE_C_COMMENTLINE) == RGB(0x99, 0x33, 0x99));
    require(first->Send(SCI_STYLEGETFORE, SCE_C_COMMENT) == RGB(0x33, 0x99, 0x33));
    require((first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK) & 0xffffff) == RGB(0x44, 0x66, 0x88));
    require((first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_CARET) & 0xffffff) == RGB(0xff, 0xaa, 0));
    require(first->Send(SCI_STYLEGETFORE, STYLE_BRACELIGHT) == RGB(0x11, 0x22, 0x33));
    require(first->Send(SCI_STYLEGETBACK, STYLE_BRACELIGHT) == RGB(0x44, 0xaa, 0x66));
    first->style.overrides[(static_cast<unsigned>(NP2LEX_GLOBAL) << 8) | 7] = L"back:#010203";
    ConfigureDocumentStyle(*first);
    require((first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK) & 0xffffff) == RGB(1, 2, 3));
    first->style.semanticOverrides["editor.selection"] = L"back:#040506";
    ConfigureDocumentStyle(*first);
    require((first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK) & 0xffffff) == RGB(4, 5, 6));
    auto validStyleSnapshot = first->style.configuration;
    auto validSelection = first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK);
    bool invalidStyleRejected = false;
    first->style.semanticOverrides["cpp.number"] = L"unknown-property:1";
    MarkDocumentStylePending(*first);
    try
    {
        EnsureDocumentStyleConfigured(*first);
    }
    catch (const std::runtime_error&)
    {
        invalidStyleRejected = true;
    }
    require(invalidStyleRejected && first->style.configuration == validStyleSnapshot &&
            first->Send(SCI_GETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK) == validSelection);
    require(first->style.pendingConfigure);
    first->style.semanticOverrides["cpp.number"] = L"fore:#010203";
    EnsureDocumentStyleConfigured(*first);
    require(!first->style.pendingConfigure && first->style.configuration != validStyleSnapshot &&
            first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) == RGB(1, 2, 3));
    first->style.overrides.clear();
    first->style.semanticOverrides.clear();
    ConfigureDocumentStyle(*first);
    require(second->Send(SCI_STYLEGETFORE, SCE_PY_NUMBER) == secondColor && LexerDocumentBaseline(*second) == isolated);
    second->style.theme = theme;
    ConfigureDocumentStyle(*second);
    require(second->Send(SCI_STYLEGETFORE, SCE_PY_NUMBER) == RGB(0xab, 0xcd, 0xef));
    require(second->Send(SCI_STYLEGETFORE, SCE_PY_IDENTIFIER) == RGB(0x77, 0x88, 0x99));
    require(second->Send(SCI_STYLEGETFORE, SCE_PY_DEFAULT) != second->Send(SCI_STYLEGETFORE, SCE_PY_IDENTIFIER));
    second->path = L"two.js";
    second->Load({"const value = 42;\n"});
    ConfigureDocumentStyle(*second);
    require(second->Send(SCI_STYLEGETFORE, SCE_JS_NUMBER) == RGB(0xfe, 0xdc, 0xba));
    require(second->Send(SCI_STYLEGETFORE, SCE_JS_TEMPLATELITERAL) == RGB(0x22, 0xaa, 0x44));
    second->style.theme.reset();
    second->path = L"two.py";
    second->Load({"def example():\n    return 42\n"});
    ConfigureDocumentStyle(*second);
    first->style.theme = native;
    ConfigureDocumentStyle(*first);
    require(!first->Send(SCI_STYLEGETBOLD, SCE_C_INTERFACE));
    auto before = LexerDocumentBaseline(*first);
    lexerMetrics::Reset();
    first->style.theme =
        LoadTheme(write(L"color-only.xml", "<theme version='1'><style id='cpp.number' fg='010203'/></theme>"));
    ConfigureDocumentStyle(*first);
    require(lexerMetrics::counters.calls == 0 && LexerDocumentBaseline(*first) == before);
    lexerMetrics::Reset();
    first->style.appliedRules = 0;
    ConfigureDocumentStyle(*first);
    require(lexerMetrics::counters.calls > 0);
#ifdef MULTIPAD4_LEXER_METRICS
    require(lexerMetrics::counters.fetchedBytes > 0);
#endif
    auto previous = CurrentConfiguration();
    const auto cache1 = CurrentThemeKnownStyleCacheState();
    require(cache1.valid && cache1.snapshotVersion == previous->version && cache1.styleCount > 0);
    (void)LoadTheme(fixture);
    const auto cache2 = CurrentThemeKnownStyleCacheState();
    require(cache2.valid && cache2.rebuildCount == cache1.rebuildCount);
    require(!ReloadLanguageConfiguration(write(L"invalid-language.xml", "<languages version='99'/>")));
    require(CurrentConfiguration() == previous);
    const auto cacheAfterFailedReload = CurrentThemeKnownStyleCacheState();
    require(cacheAfterFailedReload.valid && cacheAfterFailedReload.rebuildCount == cache1.rebuildCount);
    auto defaultXml = EmbeddedConfiguration(5520);
    auto location = defaultXml.find("cppm; hxx");
    require(location != std::string::npos);
    defaultXml.replace(location, 4, "testextension");
    auto modified = write(L"languages.xml", defaultXml);
    require(ReloadLanguageConfiguration(modified));
    require(CurrentConfiguration() != previous);
    require(CurrentConfiguration()->version > previous->version);
    require(!CurrentThemeKnownStyleCacheState().valid);
    const auto reloadedTheme = LoadTheme(fixture);
    require(reloadedTheme->styles.at("cpp.keyword").foreground == 0x123456);
    const auto cache3 = CurrentThemeKnownStyleCacheState();
    require(cache3.valid && cache3.snapshotVersion == CurrentConfiguration()->version &&
            cache3.rebuildCount == cache1.rebuildCount + 1);
    (void)LoadTheme(fixture);
    require(CurrentThemeKnownStyleCacheState().rebuildCount == cache3.rebuildCount);
    require(std::wstring(previous->languages[3]->pszDefExt).find(L"testextension") == std::wstring::npos);
    require(first->style.configuration != CurrentConfiguration());
    ConfigureDocumentStyle(*first);
    require(first->style.configuration->languages[3] == CurrentConfiguration()->languages[3]);
    require(ReloadLanguageConfiguration());
    // Partial overlays distinguish missing, explicit empty, append and inherit.
    auto user = directory / L"user";
    std::filesystem::create_directories(user / L"config/languages");
    SetConfigurationUserDirectory(user);
    auto overlay = user / L"config/languages/custom.xml";
    {
        std::ofstream file(overlay);
        file << "<language-overrides version='1'><language id='cpp'><extensions>customext</extensions><slot index='0' "
                "mode='append'>overlay_keyword</slot><field name='defaultTabWidth' "
                "value='2'/></language></language-overrides>";
    }
    require(ReloadLanguageConfiguration());
    require(Language("cpp").defaultTabWidth == 2);
    require(std::wstring(Language("cpp").pszDefExt) == L"customext");
    require(std::string(Language("cpp").pszKeyWords[0]).find("overlay_keyword") != std::string::npos);
    auto overlaySnapshot = CurrentConfiguration();
    {
        std::ofstream file(overlay);
        file << "<language-overrides version='1'><language id='cpp'><slot index='0' "
                "mode='replace'></slot></language></language-overrides>";
    }
    require(ReloadLanguageConfiguration());
    require(Language("cpp").pszKeyWords[0] && !*Language("cpp").pszKeyWords[0]);
    require(overlaySnapshot->languages[3]->rulesVersion != Language("cpp").rulesVersion);
    {
        std::ofstream file(overlay);
        file << "<language-overrides version='1'><language id='cpp'><slot index='0' "
                "mode='inherit'/></language></language-overrides>";
    }
    require(ReloadLanguageConfiguration());
    require(std::string(Language("cpp").pszKeyWords[0]) == previous->languages[3]->pszKeyWords[0]);
    SetConfigurationUserDirectory(directory);
    require(ReloadLanguageConfiguration());
    frame.tabs.SetActivePage(frame.tabs.GetPageCount() - 2);
    require(frame.Active() == first);
    using StyleDialogTest::RunCommand;
    auto preferences = write(L"Settings.ini", "[Language Styles.cpp]\ncpp.number=fore:#010203\n");
    std::string darkIni = "[C/C++ Source]\nNumber=fore:#010203\n";
    auto darkProfile = write(L"MultiPad4 DarkTheme.ini", darkIni);
    LoadStylePreferences(preferences);
    first->style.theme.reset();
    first->style.themePath.clear();
    for (bool dark : {false, true}) {
        first->style.dark = dark;
        ConfigureDocumentStyle(*first);
        require(first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) != RGB(1, 2, 3));
    }
    first->style.dark = false;
    ConfigureDocumentStyle(*first);
    // The real modal UI previews one document and restores it on Cancel.
    auto originalColor = first->Send(SCI_STYLEGETBACK, STYLE_DEFAULT);
    qaArtifactDirectory = directory / L"visual";
    RunCommand(
        frame, IDT_VIEW_SCHEMECONFIG,
        [&](HWND dialog) {
            auto index = SendDlgItemMessageW(dialog, IDC_THEME_LIST, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                             reinterpret_cast<LPARAM>(L"MultiPad4 Dark"));
            require(index >= 0);
            SendDlgItemMessageW(dialog, IDC_THEME_LIST, CB_SETCURSEL, index, 0);
            SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_THEME_LIST, CBN_SELCHANGE), 0);
            require(first->Send(SCI_STYLEGETBACK, STYLE_DEFAULT) != originalColor);
            require(second->Send(SCI_STYLEGETFORE, SCE_PY_NUMBER) == secondColor);
        },
        IDCANCEL);
    require(!first->style.theme && first->Send(SCI_STYLEGETBACK, STYLE_DEFAULT) == originalColor);
    RunCommand(frame, IDM_VIEW_SCHEME_CONFIG, [&](HWND dialog) {
        auto index = SendDlgItemMessageW(dialog, IDC_THEME_LIST, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                         reinterpret_cast<LPARAM>(L"MultiPad4 Dark"));
        require(index >= 0);
        SendDlgItemMessageW(dialog, IDC_THEME_LIST, CB_SETCURSEL, index, 0);
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_THEME_LIST, CBN_SELCHANGE), 0);
        CheckDlgButton(dialog, IDC_THEME_ALL, BST_UNCHECKED);
    });
    require(first->style.theme && std::filesystem::exists(first->style.themePath));
    require(!second->style.theme);
    // Exercise actual configurator controls, scoped preview, persistence and re-opening.
    auto select = [&](HWND dialog, int control, int index, UINT notification) {
        SendDlgItemMessageW(dialog, control, control == IDC_THEME_STYLES ? LB_SETCURSEL : CB_SETCURSEL, index, 0);
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(control, notification), 0);
    };
    auto editStyle = [&](HWND dialog) {
        select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
        auto index = SendDlgItemMessageW(dialog, IDC_THEME_STYLES, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                         reinterpret_cast<LPARAM>(L"Number"));
        require(index >= 0);
        select(dialog, IDC_THEME_STYLES, static_cast<int>(index), LBN_SELCHANGE);
        SetDlgItemTextW(dialog, IDC_THEME_FOREGROUND, L"#2468AC");
        SetDlgItemTextW(dialog, IDC_THEME_BACKGROUND, L"#F1F2F3");
        SetDlgItemTextW(dialog, IDC_THEME_FONT_NAME, L"Courier New");
        SetDlgItemTextW(dialog, IDC_THEME_FONT_SIZE, L"15");
        CheckDlgButton(dialog, IDC_THEME_BOLD, BST_CHECKED);
        CheckDlgButton(dialog, IDC_THEME_ITALIC, BST_CHECKED);
        CheckDlgButton(dialog, IDC_THEME_UNDERLINE, BST_UNCHECKED);
        SetDlgItemTextW(dialog, IDC_THEME_EXTENSIONS, L"multipad_style_test");
        select(dialog, IDC_THEME_KEYWORD_MODE, 1, CBN_SELCHANGE);
        SetDlgItemTextW(dialog, IDC_THEME_KEYWORDS, L"configurator_keyword");
        SendMessageW(dialog, WM_COMMAND, IDC_THEME_PREVIEW, 0);
        require(first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) == RGB(0x24, 0x68, 0xAC));
        require(first->Send(SCI_STYLEGETBACK, SCE_C_NUMBER) == RGB(0xF1, 0xF2, 0xF3));
        require(first->Send(SCI_STYLEGETSIZE, SCE_C_NUMBER) == 15 && first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) &&
                first->Send(SCI_STYLEGETITALIC, SCE_C_NUMBER));
        require(std::string(GetDocumentLexer(*first)->pszKeyWords[0]).find("configurator_keyword") !=
                std::string::npos);
        require(second->Send(SCI_STYLEGETFORE, SCE_PY_NUMBER) == secondColor);
        CaptureQAWindow(dialog, L"language-style-configurator");
    };
    auto savedTheme = first->style.theme;
    auto savedThemePath = first->style.themePath;
    auto savedNumber = first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER);
    RunCommand(frame, IDM_VIEW_SCHEME_CONFIG, editStyle, IDCANCEL);
    require(first->style.theme == savedTheme && first->style.themePath == savedThemePath &&
            first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) == savedNumber);
    RunCommand(frame, IDM_VIEW_SCHEME_CONFIG, [&](HWND dialog) {
        editStyle(dialog);
        CheckDlgButton(dialog, IDC_THEME_ALL, BST_UNCHECKED);
    });
    require(!ThemeScopeAll());
    auto editedTheme = LoadTheme(first->style.themePath);
    require(editedTheme->styles.at("cpp.number").foreground == 0x2468AC &&
            editedTheme->styles.at("cpp.number").decorations == 3);
    require(editedTheme->extensions.at("cpp") == L"multipad_style_test");
    first->style.theme = editedTheme;
    first->style.scheme = 0;
    first->path = L"example.multipad_style_test";
    ConfigureDocumentStyle(*first);
    require(GetDocumentLexer(*first)->id == "cpp");
    RunCommand(
        frame, IDM_VIEW_SCHEME_CONFIG,
        [&](HWND dialog) {
            select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
            auto index = SendDlgItemMessageW(dialog, IDC_THEME_STYLES, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                             reinterpret_cast<LPARAM>(L"Number"));
            require(index >= 0);
            select(dialog, IDC_THEME_STYLES, static_cast<int>(index), LBN_SELCHANGE);
            wchar_t color[32]{};
            GetDlgItemTextW(dialog, IDC_THEME_FOREGROUND, color, 32);
            require(wcscmp(color, L"#2468AC") == 0);
            // Invalid edits never publish a partial candidate; a corrected edit can be retried.
            auto valid = first->style.theme;
            SetDlgItemTextW(dialog, IDC_THEME_FOREGROUND, L"#XYZ");
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_PREVIEW, 0);
            require(first->style.theme == valid);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_STYLE_RESET, 0);
            require(!first->style.theme->styles.contains("cpp.number"));
        },
        IDCANCEL);
    require(first->style.theme == editedTheme);
    {
        auto legacyTheme = LoadTheme(
            write(L"legacy-reset.xml", "<theme version='1' name='Legacy Reset'><style id='editor.default' fg='101010' "
                                       "bg='FFFFFF'/><style id='cpp.number' legacy='fore:#12AB34'/></theme>"));
        first->style.theme = legacyTheme;
        ConfigureDocumentStyle(*first);
        require(first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) == RGB(0x12, 0xAB, 0x34));
        RunCommand(
            frame, IDM_VIEW_SCHEME_CONFIG,
            [&](HWND dialog) {
                select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
                auto index = SendDlgItemMessageW(dialog, IDC_THEME_STYLES, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                                 reinterpret_cast<LPARAM>(L"Number"));
                require(index >= 0);
                select(dialog, IDC_THEME_STYLES, static_cast<int>(index), LBN_SELCHANGE);
                require(first->style.theme && first->style.theme->legacy.contains("cpp.number") &&
                        first->style.theme->parsedLegacy.contains("cpp.number"));
                SendMessageW(dialog, WM_COMMAND, IDC_THEME_STYLE_RESET, 0);
                require(!first->style.theme->legacy.contains("cpp.number") &&
                        !first->style.theme->parsedLegacy.contains("cpp.number"));
                require(first->Send(SCI_STYLEGETFORE, SCE_C_NUMBER) != RGB(0x12, 0xAB, 0x34));
            },
            IDCANCEL);
        require(first->style.theme == legacyTheme);

        // Bold and numeric weight preserve declaration and layer precedence across legacy, decorations, overrides, and ThemeDialog.
        auto weightDecoTheme = LoadTheme(
            write(L"legacy-weight-deco.xml", "<theme version='1' name='Weight Precedence'><style id='editor.default' "
                                             "fg='101010' bg='FFFFFF'/><style id='cpp.number' legacy='weight:400' "
                                             "decorations='1'/><style id='cpp.keyword' legacy='weight:600'/></theme>"));
        first->style.theme = weightDecoTheme;
        ConfigureDocumentStyle(*first);
        require(first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) &&
                first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == FW_BOLD);
        require(first->Send(SCI_STYLEGETBOLD, SCE_C_WORD) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_WORD) == 600);

        first->style.semanticOverrides["cpp.number"] = L"bold; weight:400";
        ConfigureDocumentStyle(*first);
        require(!first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == 400);

        first->style.semanticOverrides["cpp.number"] = L"weight:400; bold";
        ConfigureDocumentStyle(*first);
        require(first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) &&
                first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == FW_BOLD);

        first->style.semanticOverrides["cpp.keyword"] = L"bold:0";
        ConfigureDocumentStyle(*first);
        require(!first->Send(SCI_STYLEGETBOLD, SCE_C_WORD) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_WORD) == FW_NORMAL);

        first->style.semanticOverrides["cpp.number"] = L"weight:500";
        ConfigureDocumentStyle(*first);
        require(first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == 500);
        first->style.semanticOverrides.clear();

        auto legacyWeightOnly = LoadTheme(
            write(L"legacy-weight-only.xml",
                  "<theme version='1' name='Legacy Weight'><style id='editor.default' fg='101010' bg='FFFFFF'/><style "
                  "id='cpp.number' legacy='weight:400'/><style id='cpp.keyword' legacy='weight:600'/></theme>"));
        first->style.theme = legacyWeightOnly;
        ConfigureDocumentStyle(*first);
        require(!first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == 400);
        require(first->Send(SCI_STYLEGETBOLD, SCE_C_WORD) && first->Send(SCI_STYLEGETWEIGHT, SCE_C_WORD) == 600);
        RunCommand(
            frame, IDM_VIEW_SCHEME_CONFIG,
            [&](HWND dialog) {
                select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
                auto numIdx = SendDlgItemMessageW(dialog, IDC_THEME_STYLES, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                                  reinterpret_cast<LPARAM>(L"Number"));
                require(numIdx >= 0);
                select(dialog, IDC_THEME_STYLES, static_cast<int>(numIdx), LBN_SELCHANGE);
                CheckDlgButton(dialog, IDC_THEME_BOLD, BST_CHECKED);
                SendMessageW(dialog, WM_COMMAND, IDC_THEME_BOLD, 0);
                require(first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER) &&
                        first->Send(SCI_STYLEGETWEIGHT, SCE_C_NUMBER) == FW_BOLD);

                auto kwIdx = SendDlgItemMessageW(dialog, IDC_THEME_STYLES, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                                 reinterpret_cast<LPARAM>(L"Keyword"));
                require(kwIdx >= 0);
                select(dialog, IDC_THEME_STYLES, static_cast<int>(kwIdx), LBN_SELCHANGE);
                CheckDlgButton(dialog, IDC_THEME_BOLD, BST_UNCHECKED);
                SendMessageW(dialog, WM_COMMAND, IDC_THEME_BOLD, 0);
                require(!first->Send(SCI_STYLEGETBOLD, SCE_C_WORD) &&
                        first->Send(SCI_STYLEGETWEIGHT, SCE_C_WORD) == FW_NORMAL);
            },
            IDCANCEL);

        first->style.theme = editedTheme;
        ConfigureDocumentStyle(*first);
    }
    RunCommand(frame, IDM_VIEW_SCHEME_CONFIG, [&](HWND dialog) {
        select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
        select(dialog, IDC_THEME_KEYWORD_MODE, 2, CBN_SELCHANGE);
        SetDlgItemTextW(dialog, IDC_THEME_KEYWORDS, L"only_keyword");
        SendMessageW(dialog, WM_COMMAND, IDC_THEME_PREVIEW, 0);
        require(std::string(GetDocumentLexer(*first)->pszKeyWords[0]) == "only_keyword");
        // Switching themes keeps this dialog's unsaved edits in memory.
        auto current = SendDlgItemMessageW(dialog, IDC_THEME_LIST, CB_GETCURSEL, 0, 0);
        select(dialog, IDC_THEME_LIST, 0, CBN_SELCHANGE);
        select(dialog, IDC_THEME_LIST, static_cast<int>(current), CBN_SELCHANGE);
        require(std::string(GetDocumentLexer(*first)->pszKeyWords[0]) == "only_keyword");
        select(dialog, IDC_THEME_KEYWORD_MODE, 0, CBN_SELCHANGE);
        SetDlgItemTextW(dialog, IDC_THEME_KEYWORDS, L"");
        SendMessageW(dialog, WM_COMMAND, IDC_THEME_PREVIEW, 0);
        require(std::string(GetDocumentLexer(*first)->pszKeyWords[0]) == Language("cpp").pszKeyWords[0]);
        CheckDlgButton(dialog, IDC_THEME_ALL, BST_CHECKED);
    });
    require(ThemeScopeAll() && second->style.theme == first->style.theme);
    {
        const auto removed = L"Tabs.Scheme." + std::to_wstring(second->style.appliedTabScheme);
        const auto kept = L"Tabs.Scheme." + std::to_wstring(first->style.appliedTabScheme);
        require(removed != kept);
        AppSettings seed;
        seed.path = preferences;
        seed.WriteRawString(removed.c_str(), L"Override", L"1");
        require(seed.Save());
        StyleDialogTest::Run(frame, *second, IDD_TABSETTINGS,
                             [](HWND dialog)
                             {
                                 CheckDlgButton(dialog, IDC_SCHEME_USE_GLOBAL_TAB, BST_UNCHECKED);
                             });
        StyleDialogTest::Run(frame, *second, IDD_TABSETTINGS,
                             [](HWND dialog)
                             {
                                 CheckDlgButton(dialog, IDC_SCHEME_USE_GLOBAL_TAB, BST_CHECKED);
                             });
        StyleDialogTest::Run(frame, *first, IDD_TABSETTINGS,
                             [](HWND dialog)
                             {
                                 SetDlgItemInt(dialog, IDC_GLOBAL_TAB_WIDTH, 5, FALSE);
                                 CheckDlgButton(dialog, IDC_SCHEME_USE_GLOBAL_TAB, BST_UNCHECKED);
                                 SetDlgItemInt(dialog, IDC_SCHEME_TAB_WIDTH, 7, FALSE);
                             });
        RunCommand(frame, IDM_VIEW_SCHEME_FAVORITE,
                   [](HWND dialog)
                   {
                       HWND tree = GetDlgItem(dialog, IDC_STYLELIST);
                       TreeView_SetCheckState(tree, TreeView_GetRoot(tree), TRUE);
                   });
        SetCustomColorForTest(RGB(0x12, 0x34, 0x56));

        // Discard the failed writer so its pending INI changes cannot mask lost module state.
        const auto file = CreateFileW(preferences.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        require(file != INVALID_HANDLE_VALUE);
        {
            UniqueHandle lock(file);
            struct RestoreSettings
            {
                MainFrame& frame;
                AppSettings settings;
                ~RestoreSettings()
                {
                    frame.settings = std::move(settings);
                }
            } restore{frame, std::move(frame.settings)};
            frame.settings = AppSettings{};
            frame.settings.path = preferences;
            require(!SaveStylePreferences(frame.settings));
            lock.reset();
            // Changing the UI language must not flush the failed writer's pending deletion.
            RunCommand(frame, IDM_LANG_JAPANESE,
                       [](HWND)
                       {
                       },
                       IDNO);
        }
        AppSettings retry;
        retry.path = preferences;
        require(retry.Get(IDM_LANG_USER_DEFAULT) == IDM_LANG_JAPANESE);
        require(retry.HasSection(removed.c_str()));
        require(SaveStylePreferences(retry));
        AppSettings check;
        check.path = preferences;
        require(!check.ReadRawString(L"Configuration", L"Theme").empty());
        require(check.ReadRawString(L"Custom Colors", L"01") == L"#123456");
        require(!check.ReadRawString(L"Style Preferences", L"Favorites").empty());
        require(check.ReadInt(L"Tabs", L"Width") == 5 && check.ReadInt(kept.c_str(), L"Width") == 7);
        require(!check.HasSection(removed.c_str()));

        AppSettings clean;
        clean.path = directory / L"clean.ini";
        std::filesystem::remove(clean.path);
        require(SaveStylePreferences(clean));
        require(!clean.HasSection(L"Configuration") && !clean.HasSection(L"Custom Colors") &&
                !clean.HasSection(L"Style Preferences") && !clean.HasSection(L"Tabs"));
        // A later full save must preserve an override reintroduced by another writer.
        check.WriteRawString(removed.c_str(), L"Override", L"1");
        require(check.Save());
        SaveStylePreferences(preferences);
        AppSettings external;
        external.path = preferences;
        require(external.HasSection(removed.c_str()));
    }
    LoadThemePreferences(preferences);
    wchar_t ignored[32]{};
    GetPrivateProfileStringW(L"Language Styles.cpp", L"cpp.number", L"", ignored, _countof(ignored),
                             preferences.c_str());
    require(wcscmp(ignored, L"fore:#010203") == 0 && files::Read(darkProfile).utf8 == darkIni);
    // Concurrent update to another section survives SaveStylePreferences on the same profile.
    {
        AppSettings external;
        external.Initialize(true);
        external.path = preferences;
        external.persistent = true;
        external.WriteRawString(L"Tabs.Scheme.99", L"Override", L"1");
        external.WriteRawString(L"Tabs.Scheme.99", L"Width", L"3");
        require(external.Save());
        SaveStylePreferences(preferences);
        AppSettings check;
        check.Initialize(true);
        check.path = preferences;
        check.persistent = true;
        require(check.ReadInt(L"Tabs.Scheme.99", L"Width", 0) == 3);
        require(check.ReadRawString(L"Language Styles.cpp", L"cpp.number") == L"fore:#010203");
    }
    EditorDocument future;
    ApplyDefaultDocumentTheme(future);
    require(future.style.theme && future.style.theme->extensions.at("cpp") == L"multipad_style_test");
    first->style.theme = editedTheme;

    // Product UI: effective values, compact layout, reversible live edits and disclosure.
    RunCommand(
        frame, IDM_VIEW_SCHEME_CONFIG,
        [&](HWND dialog) {
            require(!IsWindowEnabled(GetDlgItem(dialog, IDOK)));
            require(!IsWindowVisible(GetDlgItem(dialog, IDC_THEME_KEYWORDS)));
            CheckDlgButton(dialog, IDC_THEME_ALL, BST_UNCHECKED);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_ALL, 0);

            require(SendDlgItemMessageW(dialog, IDC_THEME_FONT_NAME, CB_GETCOUNT, 0, 0) > 10);
            select(dialog, IDC_THEME_LANGUAGE, LanguageIndex("cpp"), CBN_SELCHANGE);
            require(IsWindowEnabled(GetDlgItem(dialog, IDOK)));
            auto list = GetDlgItem(dialog, IDC_THEME_STYLES);
            auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
            auto index =
                SendMessageW(list, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(L"Number"));
            require(index >= 0);
            select(dialog, IDC_THEME_STYLES, static_cast<int>(index), LBN_SELCHANGE);
            wchar_t font[256]{};
            GetDlgItemTextW(dialog, IDC_THEME_FONT_NAME, font, 256);
            require(*font);
            wchar_t swatch[128]{};
            GetDlgItemTextW(dialog, IDC_THEME_PICK_FORE, swatch, 128);
            require(wcsstr(swatch, L"#2468AC"));
            // Clicks update immediately, including toggling back to the original value.
            CheckDlgButton(dialog, IDC_THEME_BOLD, BST_UNCHECKED);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_BOLD, 0);
            require(!first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER));
            CheckDlgButton(dialog, IDC_THEME_BOLD, BST_CHECKED);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_BOLD, 0);
            require(first->Send(SCI_STYLEGETBOLD, SCE_C_NUMBER));
            for (const wchar_t* size : {L"16", L"15"}) {
                SetDlgItemTextW(dialog, IDC_THEME_FONT_SIZE, size);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_THEME_FONT_SIZE, CBN_EDITCHANGE), 0);
                SendMessageW(dialog, WM_TIMER, 1, 0);
                require(first->Send(SCI_STYLEGETSIZE, SCE_C_NUMBER) == _wtoi(size));
            }
            CheckDlgButton(dialog, IDC_THEME_DETAILS, BST_CHECKED);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_DETAILS, 0);
            require(SendMessageW(list, LB_GETCOUNT, 0, 0) > count);
            for (LRESULT i = 0; i < SendMessageW(list, LB_GETCOUNT, 0, 0); ++i) {
                wchar_t label[256]{};
                SendMessageW(list, LB_GETTEXT, i, reinterpret_cast<LPARAM>(label));
                require(!wcschr(label, L'.'));
            }
            RECT compact{}, expanded{};
            GetWindowRect(dialog, &compact);
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_ADVANCED, 0);
            GetWindowRect(dialog, &expanded);
            require(expanded.bottom - expanded.top > compact.bottom - compact.top &&
                    IsWindowVisible(GetDlgItem(dialog, IDC_THEME_KEYWORDS)));
            CaptureQAWindow(dialog, L"language-style-advanced");
            SendMessageW(dialog, WM_COMMAND, IDC_THEME_ADVANCED, 0);
            GetWindowRect(dialog, &expanded);
            require(expanded.bottom - expanded.top == compact.bottom - compact.top &&
                    !IsWindowVisible(GetDlgItem(dialog, IDC_THEME_KEYWORDS)));
        },
        IDCANCEL);
    {
        struct RestoreLanguage {
            LANGID saved = GetThreadUILanguage();
            ~RestoreLanguage() { SetThreadUILanguage(saved); }
        } restoreLanguage;
        SetThreadUILanguage(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED));
        RunCommand(
            frame, IDM_VIEW_SCHEME_CONFIG,
            [&](HWND dialog) {
                wchar_t caption[128]{};
                GetWindowTextW(dialog, caption, 128);
                require(wcscmp(caption, L"语言与样式") == 0);
                select(dialog, IDC_THEME_LANGUAGE, 0, CBN_SELCHANGE);
                CaptureQAWindow(dialog, L"language-style-chinese");
            },
            IDCANCEL);
    }
    require(rejects("<theme version='1'><extensions language='global'>bad</extensions></theme>"));
    require(rejects("<theme version='1'><extensions language='cpp'>bad/path</extensions></theme>"));
    first->path = L"one.cpp";
    // Restore mutations at the fixture level and compare incremental lexing to a fresh document.
    first->style.theme.reset();
    first->Load({"int main() {\n/* comment */\nreturn 42;\n}\n"});
    ConfigureDocumentStyle(*first);
    first->Send(SCI_SETTARGETSTART, 14);
    first->Send(SCI_SETTARGETEND, 15);
    first->Send(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(" "));
    first->Send(SCI_COLOURISE, 14, -1);
    second->path = first->path;
    second->style = {};
    second->Load({first->Text()});
    ConfigureDocumentStyle(*second);
    require(LexerDocumentBaseline(*first) == LexerDocumentBaseline(*second));
    const std::pair<const wchar_t*, const char*> edits[] = {
        {L"quote.cpp", "int value;\nconst char* text = \"value\";\n/* nested\ncomment */\n"},
        {L"quote.py", "def example(value):\n    return f\"outer {f'inner {value}'}\"\n"},
        {L"quote.js", "const value = `outer ${`inner ${1}`}`;\n/* comment */\n"},
        {L"quote.html", "<script>const value = `text ${1}`;</script>\n<!-- comment -->\n"}};
    for (const auto& [filename, text] : edits) {
        first->path = filename;
        first->style = {};
        first->Load({text});
        ConfigureDocumentStyle(*first);
        auto content = first->Text();
        auto at = content.find_first_of("\"`'");
        require(at != std::string::npos);
        first->Send(SCI_SETTARGETSTART, at);
        first->Send(SCI_SETTARGETEND, at + 1);
        first->Send(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
        first->Send(SCI_COLOURISE, at, -1);
        second->path = filename;
        second->style = {};
        second->Load({first->Text()});
        ConfigureDocumentStyle(*second);
        require(LexerDocumentBaseline(*first) == LexerDocumentBaseline(*second));
    }
    first->path = L"visual.cpp";
    first->style = {};
    first->Load({"int main() {\n    // line comment\n    /* block comment */\n    const char* text = \"example\";\n    "
                 "return 42;\n}\n"});
    ConfigureDocumentStyle(*first);
    qaArtifactDirectory = directory / L"visual";
    frame.tabs.SetActivePage(frame.tabs.GetPageCount() - 2);
    auto child = frame.tabs.GetPageHWND(frame.tabs.GetPageCount() - 2);
    SendMessageW(frame.m_hWndMDIClient, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(child), 0);
    frame.MDIMaximize(child);
    frame.ShowWindow(SW_SHOWNORMAL);
    frame.Refresh();
    first->style.theme = DefaultTheme(false);
    ConfigureDocumentStyle(*first);
    CaptureQAWindow(first->hwnd, L"theme-light");
    first->style.theme = DefaultTheme(true);
    ConfigureDocumentStyle(*first);
    CaptureQAWindow(first->hwnd, L"theme-dark");
    first->style.theme = theme;
    ConfigureDocumentStyle(*first);
    first->Send(SCI_SETSEL, 0, 3);
    CaptureQAWindow(first->hwnd, L"theme-import");
    first->Send(SCI_SETZOOM, 150);
    CaptureQAWindow(first->hwnd, L"theme-150-percent");
    first->Send(SCI_SETZOOM, 100);
    qaArtifactDirectory.clear();
    first->Send(SCI_SETSAVEPOINT);
    second->Send(SCI_SETSAVEPOINT);
    lexerMetrics::enabled = false;

    // P1-07: Generated defaults/theme equivalence, shared snapshots, deferred hidden tabs, viewport styling & XML fallback checks.
    {
        auto xmlSnapshot = DecodeEmbeddedLanguagesXmlForTest();
        auto genSnapshot = CurrentConfiguration();
        require(xmlSnapshot != nullptr && genSnapshot != nullptr);
        require(xmlSnapshot->rulesVersion == genSnapshot->rulesVersion);
        require(xmlSnapshot->commandLanguages && genSnapshot->commandLanguages &&
                *xmlSnapshot->commandLanguages == *genSnapshot->commandLanguages);
        require(xmlSnapshot->dialects && genSnapshot->dialects &&
                xmlSnapshot->dialects->words == genSnapshot->dialects->words);
        for (size_t i = 0; i < 90; ++i) {
            const auto& a = *xmlSnapshot->languages[i];
            const auto& b = *genSnapshot->languages[i];
            require(a.id == b.id && a.defaultDialect == b.defaultDialect && a.defaultCommand == b.defaultCommand);
            require(a.rulesVersion == b.rulesVersion && a.iLexer == b.iLexer && a.rid == b.rid);
            require(a.lexerAttr == b.lexerAttr && a.keywordAttr == b.keywordAttr && a.keywordCount == b.keywordCount);
            require(a.keywords == b.keywords && a.extraWords == b.extraWords && a.aliases == b.aliases);
            require(a.Styles.size() == b.Styles.size() && a.categories.size() == b.categories.size() &&
                    a.variants.size() == b.variants.size());
            for (size_t s = 0; s < a.Styles.size(); ++s) {
                require(a.Styles[s].iStyle == b.Styles[s].iStyle && a.Styles[s].rid == b.Styles[s].rid &&
                        a.Styles[s].id == b.Styles[s].id && a.Styles[s].utf8Id == b.Styles[s].utf8Id &&
                        a.Styles[s].name == b.Styles[s].name && a.Styles[s].value == b.Styles[s].value);
            }
        }
        for (bool darkMode : {false, true}) {
            const auto themePath = ConfigurationDirectory() / L"themes" / (darkMode ? L"dark.xml" : L"light.xml");
            auto xmlTheme = DecodeEmbeddedThemeXmlForTest(darkMode, themePath);
            auto loadedTheme = LoadTheme(themePath);
            require(xmlTheme->name == loadedTheme->name && xmlTheme->version == loadedTheme->version);
            require(xmlTheme->legacy == loadedTheme->legacy && xmlTheme->styles.size() == loadedTheme->styles.size());
            require(xmlTheme->diagnostics.size() == loadedTheme->diagnostics.size());
            for (const auto& [id, leg] : xmlTheme->legacy) {
                (void)leg;
                require(ThemeStyleValue(*xmlTheme, id) == ThemeStyleValue(*loadedTheme, id));
            }
        }

        // Shared immutable ConfigurationSnapshot across tabs while local overrides stay isolated.
        auto* tabA = frame.NewDocument();
        auto* tabB = frame.NewDocument();
        auto* tabC = frame.NewDocument();
        require(tabA && tabB && tabC);
        tabA->path = directory / L"shared_a.cpp";
        tabB->path = directory / L"shared_b.cpp";
        tabC->path = directory / L"shared_c.cpp";
        tabA->Load({"int alpha = 1;\n"});
        tabB->Load({"int beta = 2;\n"});
        tabC->Load({"int gamma = 3;\n"});
        tabA->style.theme = DefaultTheme(false);
        tabB->style.theme = DefaultTheme(false);
        tabC->style.theme = DefaultTheme(false);
        ConfigureDocumentStyle(*tabA);
        ConfigureDocumentStyle(*tabB);
        ConfigureDocumentStyle(*tabC);
        require(tabA->style.configuration == tabB->style.configuration);
        tabB->style.semanticOverrides["cpp.number"] = L"fore:#123456";
        ConfigureDocumentStyle(*tabB);
        require(tabA->style.configuration != tabB->style.configuration);
        tabB->style.semanticOverrides.clear();
        ConfigureDocumentStyle(*tabB);
        require(tabA->style.configuration == tabB->style.configuration);

        // Defer hidden tabs on global style change; flush before activation, plugin read, and save.
        const int idxC = frame.tabs.Position(tabC);
        require(idxC >= 0);
        frame.tabs.SetActivePage(idxC);
        frame.Refresh();
        tabC->style.dark = !tabC->style.dark;
        RememberDocumentPreferences(frame, *tabC, IDM_VIEW_STYLE_THEME_DARK);
        require(!tabC->style.pendingConfigure);
        require(tabA->style.pendingConfigure && tabB->style.pendingConfigure);
        require(tabB->Send(SCI_STYLEGETBACK, STYLE_DEFAULT) != tabC->Send(SCI_STYLEGETBACK, STYLE_DEFAULT));

        const auto bufA = frame.plugins.Buffer(tabA);
        require(bufA != 0);
        const auto hwndA = reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETBUFFEREDITORWINDOW, bufA, 0));
        require(hwndA == tabA->hwnd);
        require(!tabA->style.pendingConfigure);
        require(tabA->Send(SCI_STYLEGETBACK, STYLE_DEFAULT) == tabC->Send(SCI_STYLEGETBACK, STYLE_DEFAULT));

        const int idxB = frame.tabs.Position(tabB);
        require(idxB >= 0 && tabB->style.pendingConfigure);
        frame.tabs.SetActivePage(idxB);
        frame.Refresh();
        require(!tabB->style.pendingConfigure);
        require(tabB->Send(SCI_STYLEGETBACK, STYLE_DEFAULT) == tabC->Send(SCI_STYLEGETBACK, STYLE_DEFAULT));

        // Restore dark preference back to light for clean state, deferring hidden tabA, then flush on SaveTo.
        tabB->style.dark = !tabB->style.dark;
        RememberDocumentPreferences(frame, *tabB, IDM_VIEW_STYLE_THEME_DARK);
        require(tabA->style.pendingConfigure);
        require(frame.SaveTo(*tabA, directory / L"flushed_on_save.cpp"));
        require(!tabA->style.pendingConfigure);

        // Large-normal file viewport styling (>64 KiB) + explicit full colourise equivalence.
        std::string bigCpp;
        bigCpp.reserve(160 * 1024);
        for (int line = 0; line < 4000; ++line)
            bigCpp += "int var_" + std::to_string(line) + " = " + std::to_string(line) + "; // line\n";
        tabC->Load({bigCpp});
        ConfigureDocumentStyle(*tabC);
        require(tabC->Send(SCI_GETIDLESTYLING) == SC_IDLESTYLING_AFTERVISIBLE);
        require(tabC->Send(SCI_GETENDSTYLED) < tabC->Send(SCI_GETLENGTH));
        // HWND queries used by GitBlame/LSP must configure styles without lexing the tail.
        frame.tabs.SetActivePage(idxC);
        frame.Refresh();
        const auto bufferC = frame.plugins.Buffer(tabC);
        auto queryEditor = [&]() {
            const auto endStyled = tabC->Send(SCI_GETENDSTYLED);
            require(endStyled < tabC->Send(SCI_GETLENGTH));
            require(reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0)) == tabC->hwnd);
            require(reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETBUFFEREDITORWINDOW, bufferC, 0)) == tabC->hwnd);
            require(tabC->Send(SCI_GETENDSTYLED) == endStyled);
        };
        queryEditor();
        tabC->Send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("// edited\n"));
        queryEditor();

        // Before-close queries on a deferred hidden buffer retain viewport-only styling.
        tabA->Load({bigCpp});
        MarkDocumentStylePending(*tabA);
        require(reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETBUFFEREDITORWINDOW, bufA, 0)) == tabA->hwnd);
        require(!tabA->style.pendingConfigure);
        require(tabA->Send(SCI_GETLEXER) == tabC->Send(SCI_GETLEXER));
        require(tabA->Send(SCI_GETENDSTYLED) < tabA->Send(SCI_GETLENGTH));

        // Styled consumers explicitly configure metadata and colourise their requested range.
        MultiPadLexerMetadata metadata{};
        require(frame.plugins.Message(MPM_GETLEXERMETADATA, 0, reinterpret_cast<LPARAM>(&metadata)) != 0);
        require(metadata.iLexer == tabC->Send(SCI_GETLEXER));
        EnsureDocumentStyleConfigured(*tabC, true);
        require(tabC->Send(SCI_GETENDSTYLED) >= tabC->Send(SCI_GETLENGTH));
        frame.tabs.SetActivePage(idxB);
        frame.Refresh();

        // External modified XML detection & invalid XML fallback.
        {
            auto originalBytes = files::Read(ConfigurationDirectory() / L"themes/light.xml", {false, false}).utf8;
            auto pos = originalBytes.rfind("</theme>");
            require(pos != std::string::npos);
            originalBytes.insert(pos, "  <style id=\"cpp.number\" fg=\"13579B\"/>\n");
            const auto customThemePath = write(L"modified_light.xml", originalBytes);
            auto modifiedTheme = LoadTheme(customThemePath);
            require(ThemeStyleValue(*modifiedTheme, "cpp.number").find(L"13579B") != std::wstring::npos);
        }
        const auto badLangXml = write(L"bad_lang.xml", "<languages version=\"1\"><broken");
        const auto diagCountBefore = ConfigurationDiagnostics().size();
        require(!ReloadLanguageConfiguration(badLangXml));
        require(ConfigurationDiagnostics().size() > diagCountBefore);
        require(CurrentConfiguration() == genSnapshot);

        // Sequential root overrides preserve global size before relative language size evaluation.
        tabA->style.overrides[(static_cast<unsigned>(NP2LEX_GLOBAL) << 8) | 0] = L"size:14";
        tabA->style.semanticOverrides["global.defaultcodestyle"] = L"size:+2";
        ConfigureDocumentStyle(*tabA);
        require(tabA->Send(SCI_STYLEGETSIZE, STYLE_DEFAULT) == 16);
        require(tabA->Send(SCI_STYLEGETSIZE, SCE_C_NUMBER) == 16);
        require(tabA->Send(SCI_STYLEGETSIZE, STYLE_LINENUMBER) == 14);
        tabA->style.overrides.clear();
        tabA->style.semanticOverrides.clear();

        tabA->style.semanticOverrides["global.defaultcodestyle"] = L"size:14";
        tabA->style.semanticOverrides["cpp.default"] = L"size:+2";
        ConfigureDocumentStyle(*tabA);
        require(tabA->Send(SCI_STYLEGETSIZE, SCE_C_NUMBER) == 16);
        require(tabA->Send(SCI_STYLEGETSIZE, STYLE_LINENUMBER) == 14);
        tabA->style.semanticOverrides.clear();

        tabA->style.overrides[(static_cast<unsigned>(NP2LEX_GLOBAL) << 8) | 0] = L"size:12";
        tabA->style.semanticOverrides["cpp.default"] = L"size:+3";
        ConfigureDocumentStyle(*tabA);
        require(tabA->Send(SCI_STYLEGETSIZE, SCE_C_NUMBER) == 15);
        require(tabA->Send(SCI_STYLEGETSIZE, STYLE_LINENUMBER) == 13);
        tabA->style.overrides.clear();
        tabA->style.semanticOverrides.clear();
        ConfigureDocumentStyle(*tabA);

        // Opening a file preserves configured global/scheme indentation when no indentation or modeline overrides it.
        {
            const bool savedDetect = frame.defaultStyle.detectIndentation;
            frame.defaultStyle.detectIndentation = false;
            const auto tabPrefs = write(L"tab-open-settings.ini", "[Tabs]\nWidth=7\nIndent=3\nSpaces=0\n");
            LoadStylePreferences(tabPrefs);
            const auto openFile = write(L"open-indent-preserved.cpp", "int value = 1;\n");
            require(frame.Open(openFile));
            auto* opened = frame.Active();
            require(opened != nullptr && opened->path == std::filesystem::weakly_canonical(openFile));
            require(opened->Send(SCI_GETTABWIDTH) == 7 && opened->Send(SCI_GETINDENT) == 3 &&
                    opened->Send(SCI_GETUSETABS) == 1);
            const int openIdx = frame.tabs.Position(opened);
            if (openIdx >= 0) frame.Close(openIdx, false);
            frame.defaultStyle.detectIndentation = savedDetect;
            LoadStylePreferences(preferences);
        }

        // Document completion styles scanned ranges beyond SCI_GETENDSTYLED before applying comment/string masks.
        {
            std::string corpus = "comp_\n";
            for (int i = 0; i < 600; ++i)
                corpus += "int pad_line_" + std::to_string(i) + " = 0;\n";
            corpus += "// comp_comment_near\n\"comp_string_near\";\nint comp_code_near = 1;\n";
            for (int i = 0; i < 3600; ++i)
                corpus += "int far_pad_" + std::to_string(i) + " = 0;\n";
            corpus += "// comp_comment_far\n\"comp_string_far\";\nint comp_code_far = 2;\n";
            require(corpus.size() > 64 * 1024);

            tabA->path = L"comp_deferred.cpp";
            SelectDocumentScheme(*tabA, L"cpp");
            tabA->style.completion = true;
            tabA->style.completionOptions[IDC_AUTOC_SCAN_DOCUMENT_WORDS] = 1;
            tabA->style.completionOptions[IDC_SCAN_WORD_INSIDE_COMMONT] = 0;
            tabA->style.completionOptions[IDC_SCAN_WORD_INSIDE_STRING] = 0;
            tabA->style.completionOptions[IDC_SCAN_WORD_INSIDE_PLAINTEXT] = 0;
            tabA->style.completionOptions[IDC_AUTOC_MIN_WORD_LENGTH] = 1;
            tabA->style.completionOptions[IDC_AUTOC_ONLY_DOCUMENT_WORDS] = 1;
            tabA->style.completionOptions[IDC_AUTOC_ENGLISH_IME_ONLY] = 0;
            tabA->Load({corpus});
            ConfigureDocumentStyle(*tabA);
            const auto commentNearPos = static_cast<LRESULT>(corpus.find("comp_comment_near"));
            require(tabA->Send(SCI_GETENDSTYLED) < commentNearPos);

            tabA->Send(SCI_GOTOPOS, 5);
            SetFocus(tabA->hwnd);
            SCNotification typed{};
            typed.nmhdr.code = SCN_CHARADDED;
            typed.ch = '_';
            typed.characterSource = SC_CHARACTERSOURCE_DIRECT_INPUT;
            HandleStyleNotification(*tabA, typed);
            require(tabA->Send(SCI_AUTOCACTIVE) != 0);
            const auto savedAutoHide = tabA->Send(SCI_AUTOCGETAUTOHIDE);
            tabA->Send(SCI_AUTOCSETAUTOHIDE, FALSE);
            auto selectText = [&](const char* candidate) {
                tabA->Send(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>(candidate));
                const LRESULT len = tabA->Send(SCI_AUTOCGETCURRENTTEXT);
                if (len <= 0) return std::string{};
                std::string value(static_cast<size_t>(len) + 1, '\0');
                tabA->Send(SCI_AUTOCGETCURRENTTEXT, 0, reinterpret_cast<LPARAM>(value.data()));
                value.resize(static_cast<size_t>(len));
                return value;
            };
            require(selectText("comp_code_near") == "comp_code_near");
            require(selectText("comp_comment_near") != "comp_comment_near");
            require(selectText("comp_string_near") != "comp_string_near");
            tabA->Send(SCI_AUTOCSETAUTOHIDE, savedAutoHide);
            tabA->Send(SCI_AUTOCCANCEL);

            // Explicit full-document completion also excludes unstyled comments/strings beyond 64 KiB.
            tabA->Load({corpus});
            ConfigureDocumentStyle(*tabA);
            require(tabA->Send(SCI_GETENDSTYLED) < commentNearPos);
            tabA->Send(SCI_GOTOPOS, 5);
            ExecuteStyleCommand(frame, *tabA, IDM_EDIT_COMPLETEWORD);
            require(tabA->Send(SCI_AUTOCACTIVE) != 0);
            tabA->Send(SCI_AUTOCSETAUTOHIDE, FALSE);
            require(selectText("comp_code_near") == "comp_code_near");
            require(selectText("comp_code_far") == "comp_code_far");
            require(selectText("comp_comment_near") != "comp_comment_near");
            require(selectText("comp_string_near") != "comp_string_near");
            require(selectText("comp_comment_far") != "comp_comment_far");
            require(selectText("comp_string_far") != "comp_string_far");
            tabA->Send(SCI_AUTOCSETAUTOHIDE, savedAutoHide);
            tabA->Send(SCI_AUTOCCANCEL);

            // Bounded interactive scans skip unstyled matches on >64 KiB single lines without blocking UI styling.
            std::string longLineCorpus = "comp_\n";
            for (int i = 0; i < 600; ++i)
                longLineCorpus += "int long_pad_" + std::to_string(i) + " = 0;\n";
            const auto longCommentStart = longLineCorpus.size();
            longLineCorpus += "// " + std::string(70000, ' ') + " comp_long_comment\n";
            const auto longCommentEnd = longLineCorpus.size();
            for (int i = 0; i < 600; ++i)
                longLineCorpus += "int long_tail_" + std::to_string(i) + " = 0;\n";
            tabA->Load({longLineCorpus});
            ConfigureDocumentStyle(*tabA);
            tabA->Send(SCI_GOTOPOS, 5);
            const auto styledBeforeLong = tabA->Send(SCI_GETENDSTYLED);
            require(styledBeforeLong < static_cast<LRESULT>(longCommentStart));
            const auto& cache = GetCompletionCache(*GetDocumentLexer(*tabA));
            uint32_t ignoredStyles[8]{};
            for (unsigned i = 0; i < 8; ++i)
                ignoredStyles[i] = cache.IgnoreWordStyleMask[i] | cache.CommentStyleMask[i] |
                                   cache.AllStringStyleMask[i] | cache.PlainTextStyleMask[i];
            std::vector<std::string> collected;
            AddDocumentCompletionWords(
                *tabA, "comp_", false, 0, 500, ignoredStyles, [&](std::string w) { collected.push_back(std::move(w)); },
                128 * 1024);
            require(tabA->Send(SCI_GETENDSTYLED) == styledBeforeLong);
            require(std::find(collected.begin(), collected.end(), "comp_long_comment") == collected.end());

            // Unbounded scan styles across the long line and still excludes the comment candidate.
            collected.clear();
            AddDocumentCompletionWords(
                *tabA, "comp_", false, 0, 500, ignoredStyles, [&](std::string w) { collected.push_back(std::move(w)); },
                SIZE_MAX);
            require(tabA->Send(SCI_GETENDSTYLED) >= static_cast<LRESULT>(longCommentEnd));
            require(std::find(collected.begin(), collected.end(), "comp_long_comment") == collected.end());
        }

        tabA->Send(SCI_SETSAVEPOINT);
        tabB->Send(SCI_SETSAVEPOINT);
        tabC->Send(SCI_SETSAVEPOINT);
        const auto closeIfOpen = [&](EditorDocument* target) {
            const int idx = frame.tabs.Position(target);
            if (idx >= 0) frame.Close(idx, false);
        };
        closeIfOpen(tabC);
        closeIfOpen(tabB);
        closeIfOpen(tabA);
    }
}
