#pragma once
#include "../src/win32/MainFrame.h"
#include "../src/win32/StyleManager.h"
#include "../plugins/PluginApi.h"
#include "QAArtifacts.h"
#include <cstdint>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace webtoolstest {

inline uint64_t Fnv1a64(std::string_view bytes) noexcept {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char byte : bytes) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct StyledSnapshot {
    std::string text;
    std::vector<char> styles;
    uint64_t textHash = 0;
    uint64_t styleHash = 0;
    LRESULT selStart = 0;
    LRESULT selEnd = 0;
    LRESULT selMode = 0;
};

inline StyledSnapshot CaptureStyledSnapshot(EditorDocument& document) {
    StyledSnapshot snapshot;
    const auto length = static_cast<size_t>(document.Send(SCI_GETLENGTH));
    document.Send(SCI_COLOURISE, 0, static_cast<LPARAM>(length));
    snapshot.selStart = document.Send(SCI_GETSELECTIONSTART);
    snapshot.selEnd = document.Send(SCI_GETSELECTIONEND);
    snapshot.selMode = document.Send(SCI_GETSELECTIONMODE);
    if (length == 0) {
        snapshot.textHash = Fnv1a64({});
        snapshot.styleHash = Fnv1a64({});
        return snapshot;
    }
    std::vector<char> packed(length * 2 + 2, '\0');
    Sci_TextRangeFull range{{0, static_cast<Sci_Position>(length)}, packed.data()};
    const auto read = document.Send(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range));
    if (read != static_cast<LRESULT>(length))
        throw std::runtime_error("Native SCI_GETSTYLEDTEXTFULL returned unexpected length.");
    snapshot.styles.assign(packed.data(), packed.data() + length);
    snapshot.text.assign(packed.data() + length + 1, length);
    snapshot.styleHash = Fnv1a64({snapshot.styles.data(), length});
    snapshot.textHash = Fnv1a64(snapshot.text);
    return snapshot;
}

inline void VerifyStyledLayoutEquivalence(MainFrame& frame, EditorDocument& document, const wchar_t* scheme,
                                          const std::string& input, LRESULT rangeStart, LRESULT rangeEnd,
                                          std::source_location where = std::source_location::current()) {
    auto require = [&](bool ok) {
        if (!ok) throw std::runtime_error("WebTools layout equivalence failed at line " + std::to_string(where.line()));
    };
    require(SelectDocumentScheme(document, scheme));
    document.Load({input});
    const auto docLength = document.Send(SCI_GETLENGTH);
    require(rangeStart >= 0 && rangeEnd >= rangeStart && rangeEnd <= docLength);
    document.Send(SCI_COLOURISE, 0, rangeEnd);
    const auto length = static_cast<size_t>(rangeEnd - rangeStart);

    // 1. Native editor via MPM_GETEDITORWINDOW -> non-interleaved SCI_GETSTYLEDTEXTFULL
    const auto nativeEditor = reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0));
    require(nativeEditor != nullptr && nativeEditor == document.hwnd);
    std::vector<char> nativePacked(length * 2 + 2, '\x5A');
    Sci_TextRangeFull nativeRange{{rangeStart, rangeEnd}, nativePacked.data()};
    const auto nativeRead = SendMessageW(nativeEditor, SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&nativeRange));
    require(nativeRead == static_cast<LRESULT>(length));
    require(nativePacked[length] == '\0' && nativePacked[length * 2 + 1] == '\0');
    const std::string_view nativeStyles(nativePacked.data(), length);
    const std::string_view nativeText(nativePacked.data() + length + 1, length);

    // 2. Proxy window via N++ interleaved SCI_GETSTYLEDTEXTFULL
    std::vector<char> proxyInterleaved(length * 2 + 2, '\x5A');
    Sci_TextRangeFull proxyRange{{rangeStart, rangeEnd}, proxyInterleaved.data()};
    const auto proxyRead = frame.plugins.SciMessage(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&proxyRange));
    require(proxyRead == static_cast<LRESULT>(length * 2));
    require(proxyInterleaved[length * 2] == '\0' && proxyInterleaved[length * 2 + 1] == '\0');
    for (size_t i = 0; i < length; ++i) {
        require(proxyInterleaved[2 * i] == nativeText[i]);
        require(proxyInterleaved[2 * i + 1] == nativeStyles[i]);
    }

    // 3. Legacy proxy SCI_GETTEXTRANGEFULL + per-byte SCI_GETSTYLEINDEXAT
    std::vector<char> legacyText(length + 1, '\0');
    Sci_TextRangeFull legacyRange{{rangeStart, rangeEnd}, legacyText.data()};
    require(SendMessageW(frame.plugins.proxy, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&legacyRange)) ==
            static_cast<LRESULT>(length));
    require(std::string_view(legacyText.data(), length) == nativeText);
    const auto proxyDirect =
        reinterpret_cast<SciFnDirect>(SendMessageW(frame.plugins.proxy, SCI_GETDIRECTFUNCTION, 0, 0));
    const auto proxyPointer = SendMessageW(frame.plugins.proxy, SCI_GETDIRECTPOINTER, 0, 0);
    require(proxyDirect != nullptr && proxyPointer != 0);
    for (size_t i = 0; i < length; ++i) {
        require(static_cast<char>(proxyDirect(proxyPointer, SCI_GETSTYLEINDEXAT, rangeStart + i, 0)) ==
                nativeStyles[i]);
    }
}

} // namespace webtoolstest

inline void RunWebToolsPluginTests(MainFrame& frame, EditorDocument& document) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Web Tools plugin assertion at line " + std::to_string(where.line()));
    };
    for (UINT original : {IDM_EDIT_CODE_COMPRESS, IDM_EDIT_CODE_PRETTY, CMD_EVALUATE_JS_EXPR,
                          IDM_EDIT_XHTML_ESCAPE_CHAR, IDM_EDIT_XHTML_UNESCAPE_CHAR,
                          IDM_EDIT_URLENCODE, IDM_EDIT_URLCOMPONENTENCODE, IDM_EDIT_URLDECODE}) {
        require(GetMenuState(frame.GetMenu(), original, MF_BYCOMMAND) == UINT(-1));
        require(!frame.State(original).supported);
    }
    const auto plugin = std::find_if(frame.plugins.plugins.begin(), frame.plugins.plugins.end(),
        [](const PluginHost::Plugin& candidate) { return candidate.module == L"WebTools.dll"; });
#ifdef MULTIPAD4_TEST_WEB_TOOLS
    const bool installed = frame.plugins.onlyModule == L"__bundled__" || frame.plugins.onlyModule == L"WebTools.dll";
#else
    const bool installed = false;
#endif
    require((plugin != frame.plugins.plugins.end()) == installed);
    if (!installed) return;
    require(plugin->name == L"&Web Tools" && plugin->count == 10 && GetMenuItemCount(plugin->submenu) == 10);
    auto command = [&](int position) { return GetMenuItemID(plugin->submenu, position); };
    auto run = [&](int position) { frame.SendMessage(WM_COMMAND, command(position)); };
    auto shortcut = [&](UINT key, UINT modifier) {
        BYTE original[256]{}, keys[256]{};
        require(GetKeyboardState(original) != FALSE);
        keys[modifier] = keys[VK_SHIFT] = 0x80;
        require(SetKeyboardState(keys) != FALSE);
        MSG message{};
        message.hwnd = document.hwnd;
        message.message = modifier == VK_MENU ? WM_SYSKEYDOWN : WM_KEYDOWN;
        message.wParam = key;
        message.lParam = modifier == VK_MENU ? 1L << 29 : 0;
        const bool handled = frame.PreTranslateMessage(&message) != FALSE;
        require(SetKeyboardState(original) != FALSE);
        require(handled);
    };
    auto load = [&](const char* text) {
        document.Load({text});
        document.Send(SCI_SELECTALL);
    };
    auto enabled = [&](int position) {
        frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(plugin->submenu));
        return !(GetMenuState(plugin->submenu, command(position), MF_BYCOMMAND) & (MF_GRAYED | MF_DISABLED));
    };
    require(command(2) == 0 && command(6) == 0);
    auto localizedCommands = reinterpret_cast<PFUNCGETFUNCSARRAY>(GetProcAddress(plugin->library, "getFuncsArray"));
    require(localizedCommands != nullptr);
    const auto language = GetThreadUILanguage();
    SetThreadUILanguage(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED));
    int count = 0;
    const std::wstring chinese = localizedCommands(&count)[0]._itemName;
    SetThreadUILanguage(language);
    localizedCommands(&count);
    require(chinese == L"CSS/JS/JSON 压缩(&C)");

    load("中文 /?");
    require(enabled(8) && !enabled(0));
    run(8);
    require(document.Text() == "%E4%B8%AD%E6%96%87%20%2F%3F");
    shortcut('R', VK_CONTROL);
    require(document.Text() == "中文 /?");
    document.Send(SCI_UNDO);
    require(document.Text() == "%E4%B8%AD%E6%96%87%20%2F%3F");
    load("https://example.test/a b");
    shortcut('E', VK_CONTROL);
    require(document.Text() == "https://example.test/a%20b");

    for (int position : {7, 8}) {
        const std::string original("\0a b\0\0tail\0", 11);
        document.Load({original});
        document.Send(SCI_SELECTALL);
        run(position);
        require(document.Text() == std::string("\0a%20b\0\0tail\0", 13));
        run(9);
        require(document.Text() == original);
        document.Send(SCI_UNDO);
        require(document.Text() == std::string("\0a%20b\0\0tail\0", 13));
    }

    load("<中文>&\"'");
    shortcut('X', VK_MENU);
    require(document.Text() == "&lt;中文&gt;&amp;&quot;&apos;");
    shortcut('H', VK_MENU);
    require(document.Text() == "<中文>&\"'");
    load("< _ &");
    document.Send(SCI_SETMULTIPLESELECTION, TRUE);
    document.Send(SCI_SETSEL, 1, 0);
    document.Send(SCI_ADDSELECTION, 5, 4);
    run(4);
    require(document.Text() == "&lt; _ &amp;" && document.Send(SCI_GETSELECTIONS) == 2);
    document.Send(SCI_SETMULTIPLESELECTION, FALSE);

    load("({toString:function(){return '中文';}})");
    CLSID scriptClass{};
    if (SUCCEEDED(CLSIDFromProgID(L"JavaScript", &scriptClass))) {
        run(3);
        require(document.Text().ends_with(" 中文"));
        load("(()");
        run(3);
        require(document.Text() == "(()" && !document.Modified());
    }

    load("{ \"x\": [1, 2] }");
    require(SelectDocumentScheme(document, L"JSON"));
    CaptureQAPopup(frame, plugin->submenu, L"Web-Tools-plugin-menu");
    document.Send(SCI_GOTOPOS, 0);
    const auto originalConfiguration = document.style.configuration;
    const int scheme = document.style.resolvedScheme;
    auto alternateConfiguration = std::make_shared<ConfigurationSnapshot>(*originalConfiguration);
    auto alternateLexer = std::make_shared<LanguageDefinition>(*originalConfiguration->catalog[scheme]);
    alternateLexer->lexerAttr &= ~LexerAttr_CodePretty;
    alternateConfiguration->languages[scheme] = alternateLexer;
    alternateConfiguration->catalog[scheme] = alternateLexer.get();
    document.style.configuration = alternateConfiguration;
    require(!enabled(0) && !enabled(1));
    run(0);
    require(document.Text() == R"({ "x": [1, 2] })");
    document.style.configuration = originalConfiguration;
    require(enabled(0) && !enabled(8));
    run(0);
    require(document.Text() == R"({"x":[1,2]})");
    run(1);
    require(document.Text().find_first_of("\r\n") != std::string::npos);
    run(0);
    require(document.Text() == R"({"x":[1,2]})");

    document.Send(SCI_SETREADONLY, TRUE);
    require(!enabled(0) && !enabled(8));
    run(1);
    require(document.Text() == R"({"x":[1,2]})");
    document.Send(SCI_SETREADONLY, FALSE);

    // Verify native non-interleaved SCI_GETSTYLEDTEXTFULL matches proxy interleaved layout and legacy byte queries.
    {
        const std::string mixedJs =
            "// 中文注释 😀\r\nfunction greet(name) { const s = \"hello 中文 😀\"; return s + name; }\r\n";
        webtoolstest::VerifyStyledLayoutEquivalence(frame, document, L"JavaScript", mixedJs, 0,
                                                    static_cast<LRESULT>(mixedJs.size()));
        webtoolstest::VerifyStyledLayoutEquivalence(frame, document, L"JavaScript", mixedJs, 6,
                                                    static_cast<LRESULT>(mixedJs.size()) - 5);

        const std::string mixedCss =
            "/* 样式 😀 */\r\n.card > .title + span { width: calc(100% - 8px); color: red !important; }\r\n";
        webtoolstest::VerifyStyledLayoutEquivalence(frame, document, L"CSS", mixedCss, 0,
                                                    static_cast<LRESULT>(mixedCss.size()));

        const std::string mixedJson = "{\"k\":\"中文😀\",\"arr\":[1,2,true,null]}\n";
        webtoolstest::VerifyStyledLayoutEquivalence(frame, document, L"JSON", mixedJson, 0,
                                                    static_cast<LRESULT>(mixedJson.size()));
    }

    // Verify formatting output, styled text/style hashes before & after, selection preservation, and single undo.
    {
        struct FormatCase {
            const wchar_t* scheme;
            std::string input;
            int eolMode;
            LRESULT selAnchor;
            LRESULT selCaret;
            int cmdPosition;
            bool expectModified;
            std::string expectedExact;
        };
        const std::vector<FormatCase> cases{
            {L"JSON", R"({"b":[1,2],"a":"中文😀"})", SC_EOL_LF, 0, 0, 1, true, ""},
            {L"JSON", "{\"a\": 1}", SC_EOL_LF, 3, 3, 1, true, "{\n    \"a\": 1\n}\n"},
            {L"JSON", "{\n    \"a\": 1\n}\n", SC_EOL_LF, 3, 3, 1, false, "{\n    \"a\": 1\n}\n"},
            {L"JSON", R"({"a":1,"b":[2,3]})", SC_EOL_LF, 3, 3, 0, false, R"({"a":1,"b":[2,3]})"},
            {L"JSON", "/* c */\r\n{\r\n  \"a\" : [ 1 , 2 ] // tail\r\n}", SC_EOL_CRLF, 0, 0, 0, true, "{\"a\":[1,2]}"},
            {L"JavaScript",
             "// head 😀\r\nfunction f(a,b){if(a===1&&b!==2){return a+b;}else{return \"中文\";}}\r\n",
             SC_EOL_CRLF, 0, 0, 1, true, ""},
            {L"JavaScript",
             "const prefix = 1;\nfunction g( x , y ) { /* c */ return x + y ; }\nconst suffix = 2;\n",
             SC_EOL_LF, 18, 64, 0, true,
             "const prefix = 1;\nfunction g(x,y){return x+y;}\nconst suffix = 2;\n"},
            {L"JavaScript",
             "const keep = 1;\nconst x = { a : 1 , b : 2 };\n",
             SC_EOL_LF, 44, 26, 0, true,
             "const keep = 1;\nconst x = {a:1,b:2};\n"},
            {L"CSS",
             "/* c */.a>.b+span{width:calc(10px + 2px);content:\"中文😀\";color:red!important;}\r\n",
             SC_EOL_CRLF, 0, 0, 1, true, ""},
            {L"CSS",
             "/* c */\n.a > .b + span {\n  width: calc(10px + 2px);\n  color: red !important;\n}\n",
             SC_EOL_LF, 0, 0, 0, true,
             ".a>.b+span{width:calc(10px + 2px);color:red!important;}"},
        };

        document.Send(SCI_SETUNDOSELECTIONHISTORY, SC_UNDO_SELECTION_HISTORY_ENABLED);
        for (const auto& tc : cases) {
            require(SelectDocumentScheme(document, tc.scheme));
            document.Load({tc.input});
            document.Send(SCI_SETEOLMODE, tc.eolMode);
            document.Send(SCI_SETTABWIDTH, 4);
            document.Send(SCI_SETUSETABS, FALSE);
            document.Send(SCI_EMPTYUNDOBUFFER);
            document.Send(SCI_SETSAVEPOINT);
            document.Send(SCI_SETSEL, tc.selAnchor, tc.selCaret);
            const auto before = webtoolstest::CaptureStyledSnapshot(document);
            const auto rawSelStart = document.Send(SCI_GETSELECTIONSTART);
            const auto rawSelEnd = document.Send(SCI_GETSELECTIONEND);
            const bool wholeDoc = (rawSelStart == rawSelEnd);
            const auto prefixBefore = wholeDoc ? std::string{} : tc.input.substr(0, static_cast<size_t>(rawSelStart));
            const auto suffixBefore = wholeDoc ? std::string{} : tc.input.substr(static_cast<size_t>(rawSelEnd));

            run(tc.cmdPosition);
            const auto after = webtoolstest::CaptureStyledSnapshot(document);
            if (!tc.expectModified) {
                require(!document.Modified());
                require(after.text == before.text);
                require(after.textHash == before.textHash);
                require(after.styleHash == before.styleHash);
                require(after.selStart == before.selStart && after.selEnd == before.selEnd);
                require(!document.Send(SCI_CANUNDO));
            } else {
                require(after.text != before.text);
                require(after.textHash != before.textHash);
                if (!tc.expectedExact.empty() && after.text != tc.expectedExact) {
                    fprintf(stderr, "Case mismatch: input=[%s]\nactual=[%s]\nexpected=[%s]\n",
                            tc.input.c_str(), after.text.c_str(), tc.expectedExact.c_str());
                    require(false);
                }
                if (wholeDoc) {
                    require(after.selStart == 0 && after.selEnd == static_cast<LRESULT>(after.text.size()));
                } else {
                    require(after.text.starts_with(prefixBefore));
                    require(after.text.ends_with(suffixBefore));
                    const auto replacedLen = static_cast<LRESULT>(after.text.size() - prefixBefore.size() - suffixBefore.size());
                    require(after.selStart == rawSelStart && after.selEnd == rawSelStart + replacedLen);
                }
                // Style buffer is valid and matches text length after restyling.
                require(after.styles.size() == after.text.size());

                // Single undo restores exact bytes, styles, and selection.
                require(document.Send(SCI_CANUNDO) != 0);
                document.Send(SCI_UNDO);
                require(!document.Send(SCI_CANUNDO));
                const auto undone = webtoolstest::CaptureStyledSnapshot(document);
                require(undone.text == before.text);
                require(undone.textHash == before.textHash);
                require(undone.styleHash == before.styleHash);
                require(undone.selStart == before.selStart && undone.selEnd == before.selEnd);
            }
        }

        // Empty document is a safe no-op.
        require(SelectDocumentScheme(document, L"JSON"));
        document.Load({""});
        document.Send(SCI_EMPTYUNDOBUFFER);
        document.Send(SCI_SETSAVEPOINT);
        run(1);
        require(document.Text().empty() && !document.Modified() && !document.Send(SCI_CANUNDO));
    }

    // Verify active document binding across two open documents.
    {
        auto* second = frame.NewDocument();
        require(second != nullptr && second != &document);
        const std::string docAText = ".box{color:red;margin:0;}";
        const std::string docBText = "{\"k\":1,\"v\":[2,3]}";
        require(SelectDocumentScheme(document, L"CSS"));
        document.Load({docAText});
        const auto docABefore = webtoolstest::CaptureStyledSnapshot(document);

        require(SelectDocumentScheme(*second, L"JSON"));
        second->Load({docBText});
        const auto docBBefore = webtoolstest::CaptureStyledSnapshot(*second);

        auto activateDoc = [&](EditorDocument* target) {
            for (int i = 0; i < frame.tabs.GetPageCount(); ++i) {
                if (frame.tabs.GetPageData(i) == target) {
                    frame.tabs.SetActivePage(i);
                    frame.Refresh();
                    return;
                }
            }
            require(false);
        };

        // Format second (active); document (background) must remain completely untouched.
        activateDoc(second);
        require(reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0)) == second->hwnd);
        run(1);
        const auto docBAfterPretty = webtoolstest::CaptureStyledSnapshot(*second);
        require(docBAfterPretty.text.find('\n') != std::string::npos);
        const auto docAUnchanged = webtoolstest::CaptureStyledSnapshot(document);
        require(docAUnchanged.text == docABefore.text && docAUnchanged.styleHash == docABefore.styleHash);

        // Switch active document to first; format first; second must remain untouched.
        activateDoc(&document);
        require(reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0)) == document.hwnd);
        run(1);
        const auto docAAfterPretty = webtoolstest::CaptureStyledSnapshot(document);
        require(docAAfterPretty.text.find('\n') != std::string::npos);
        const auto docBStill = webtoolstest::CaptureStyledSnapshot(*second);
        require(docBStill.text == docBAfterPretty.text && docBStill.styleHash == docBAfterPretty.styleHash);

        // Clean up the temporary second document and restore active document.
        second->Send(SCI_SETSAVEPOINT);
        second->encodingDirty = false;
        const int secondPos = frame.tabs.Position(second);
        require(secondPos >= 0 && frame.Close(secondPos, false));
        activateDoc(&document);
        require(docBBefore.text == docBText);
    }

    document.Send(SCI_SETSAVEPOINT);
    document.encodingDirty = false;
    document.style.scheme = 0;
    document.ConfigureLexer();
}
