#pragma once
#include "../src/win32/EditClipboard.h"
#include "../src/win32/EditorCommands.h"
#include "../src/win32/resource.h"
#include "EditScopeTests.h"
#include <source_location>
#include <stdexcept>
#include <chrono>
#include <fstream>
#include "AutocompletePrefixTests.h"
inline void RunEditorFeatureTests(EditorDocument &document) {
    RunAutocompletePrefixTests(document);
    document.Load({"ab ab AB ab"});
    document.search = {};
    document.search.findText = L"ab";
    document.search.replaceText = L"xy";
    document.search.flags = SCFIND_MATCHCASE;
    document.search.wrap = false;
    document.Send(SCI_SETSEL, 0, 0);
    for (LRESULT position : {0, 3, 9}) {
        if (!document.FindNext() || document.Send(SCI_GETSELECTIONSTART) != position)
            throw std::runtime_error("Cached literal Find Next regression");
    }
    document.Send(SCI_SETSAVEPOINT);
    if (document.ReplaceAll() != 3 || document.Text() != "xy xy AB xy")
        throw std::runtime_error("Cached literal Replace All regression");
    document.Send(SCI_UNDO);
    if (document.Text() != "ab ab AB ab" || document.Send(SCI_GETMODIFY))
        throw std::runtime_error("Cached literal replacement undo regression");
    auto require = [](bool condition, std::source_location where = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("Advanced edit assertion at line " + std::to_string(where.line()));
    };
    auto load = [&](const char *text) {
        document.Send(SCI_SETREADONLY, FALSE);
        document.Load({text});
        document.search = {};
        document.Send(SCI_SELECTALL);
    };
    wchar_t selectionBenchmark[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"MULTIPAD4_SELECTION_BENCHMARK", selectionBenchmark, MAX_PATH)) {
        std::ofstream output{std::filesystem::path(selectionBenchmark)};
        output << "count,round,key_us,delete_us\n";
        document.Send(SCI_SETMULTIPLESELECTION, 1);
        document.Send(SCI_SETADDITIONALSELECTIONTYPING, 1);
        for (int count : {1, 10, 100, 1000, 10000}) {
            std::string text;
            for (int i = 0; i < count; ++i) text += "ab\n";
            load(text.c_str());
            for (int round = -3; round < 30; ++round) {
                document.Send(SCI_SETSELECTION, 1, 1);
                for (int i = 1; i < count; ++i) document.Send(SCI_ADDSELECTION, i * 3 + 1, i * 3 + 1);
                const auto start = std::chrono::steady_clock::now();
                ::SendMessageW(document.hwnd, WM_CHAR, 'x', 0);
                const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
                require(document.Send(SCI_GETSELECTIONS) == count);
                const auto deleteStart = std::chrono::steady_clock::now();
                document.Send(SCI_DELETEBACK);
                const double deleteUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - deleteStart).count();
                require(document.Text() == text);
                document.Send(SCI_EMPTYUNDOBUFFER);
                if (round >= 0) output << count << ',' << round << ',' << us << ',' << deleteUs << '\n';
            }
        }
        document.Send(SCI_SETMULTIPLESELECTION, 0);
        document.Send(SCI_SETADDITIONALSELECTIONTYPING, 0);
    }
    // Exercise the large-selection path through typing, deletion and undo/redo.
    const auto multiple = document.Send(SCI_GETMULTIPLESELECTION);
    const auto additional = document.Send(SCI_GETADDITIONALSELECTIONTYPING);
    std::string manyLines, insertedLines;
    for (int i = 0; i < 100; ++i) { manyLines += "ab\n"; insertedLines += "axb\n"; }
    load(manyLines.c_str());
    document.Send(SCI_SETMULTIPLESELECTION, 1);
    document.Send(SCI_SETADDITIONALSELECTIONTYPING, 1);
    document.Send(SCI_SETSELECTION, 1, 1);
    for (int i = 1; i < 100; ++i) document.Send(SCI_ADDSELECTION, i * 3 + 1, i * 3 + 1);
    document.Send(SCI_ROTATESELECTION);
    ::SendMessageW(document.hwnd, WM_CHAR, 'x', 0);
    if (document.Text() != insertedLines || document.Send(SCI_GETSELECTIONS) != 100)
        throw std::runtime_error("Selection typing: count=" + std::to_string(document.Send(SCI_GETSELECTIONS)) + " text=" + document.Text().substr(0, 30));
    document.Send(SCI_UNDO);
    require(document.Text() == manyLines);
    document.Send(SCI_REDO);
    require(document.Text() == insertedLines);
    document.Send(SCI_SETSELECTION, 2, 2);
    for (int i = 1; i < 100; ++i) document.Send(SCI_ADDSELECTION, i * 4 + 2, i * 4 + 2);
    document.Send(SCI_DELETEBACK);
    require(document.Text() == manyLines);
    document.Send(SCI_COPYTEXT, 1, reinterpret_cast<LPARAM>("x"));
    document.Send(SCI_PASTE);
    require(document.Text() == insertedLines);
    document.Send(SCI_SETMULTIPLESELECTION, multiple);
    document.Send(SCI_SETADDITIONALSELECTIONTYPING, additional);
    load("公司\r\n财务\r\n\r\naa");
    document.Send(SCI_COPYTEXT, 2, reinterpret_cast<LPARAM>("aa"));
    document.Send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
    document.Send(SCI_SETRECTANGULARSELECTIONANCHOR, 0);
    document.Send(SCI_SETRECTANGULARSELECTIONCARET, document.Send(SCI_POSITIONFROMLINE, 2));
    ExecuteEditorCommand(document, IDM_EDIT_PASTE);
    require(document.Text() == "aa公司\r\naa财务\r\naa\r\naa");
    document.Send(SCI_UNDO);
    require(document.Text() == "公司\r\n财务\r\n\r\naa");
    document.Send(SCI_SETSELECTIONMODE, SC_SEL_STREAM);
    // Exercise the upstream backspace/virtual-space refactor through the host.
    const auto backspaceUnindents = document.Send(SCI_GETBACKSPACEUNINDENTS);
    const auto indent = document.Send(SCI_GETINDENT);
    const auto virtualSpace = document.Send(SCI_GETVIRTUALSPACEOPTIONS);
    load("    value");
    document.Send(SCI_SETINDENT, 4);
    document.Send(SCI_SETBACKSPACEUNINDENTS, 1);
    document.Send(SCI_GOTOPOS, 4);
    document.Send(SCI_DELETEBACK);
    require(document.Text() == "value" && document.Send(SCI_GETCURRENTPOS) == 0);
    document.Send(SCI_UNDO);
    require(document.Text() == "    value");
    load("x");
    document.Send(SCI_SETVIRTUALSPACEOPTIONS, SCVS_USERACCESSIBLE);
    document.Send(SCI_SETSEL, 1, 1);
    document.Send(SCI_SETSELECTIONNCARETVIRTUALSPACE, 0, 3);
    document.Send(SCI_SETSELECTIONNANCHORVIRTUALSPACE, 0, 3);
    document.Send(SCI_DELETEBACK);
    require(document.Text() == "x" && document.Send(SCI_GETSELECTIONNCARETVIRTUALSPACE, 0) == 2);
    ::SendMessageW(document.hwnd, WM_CHAR, 'y', 0);
    require(document.Text() == "x  y");
    document.Send(SCI_SETBACKSPACEUNINDENTS, backspaceUnindents);
    document.Send(SCI_SETINDENT, indent);
    document.Send(SCI_SETVIRTUALSPACEOPTIONS, virtualSpace);
    // Loading uses the majority EOL and retains the preference on a tie.
    load("first\nsecond\r\nthird\r\n");
    require(document.Send(SCI_GETLINECOUNT) == 4 && document.Send(SCI_GETEOLMODE) == SC_EOL_CRLF);
    document.Send(SCI_SETEOLMODE, SC_EOL_CR);
    load("a\rb\n");
    require(document.Send(SCI_GETEOLMODE) == SC_EOL_CR && document.Send(SCI_GETLINECOUNT) == 3);
    load("no newline");
    require(document.Send(SCI_GETEOLMODE) == SC_EOL_CR);
    load("  α  \r\n  β\t\r\n");
    require(ExecuteEditorCommand(document, IDM_EDIT_TRIMLINES));
    require(document.Text() == "  α\r\n  β\r\n");
    document.Send(SCI_UNDO);
    require(document.Text() == "  α  \r\n  β\t\r\n");
    load("😀alpha\nβeta");
    ExecuteEditorCommand(document, IDM_EDIT_STRIP1STCHAR);
    require(document.Text() == "alpha\neta");
    load("one\ntwo\none");
    ExecuteEditorCommand(document, IDM_EDIT_REMOVEDUPLICATELINE);
    require(document.Text() == "two");
    load("a\n");
    ExecuteEditorCommand(document, IDM_EDIT_ESCAPECCHARS);
    require(document.Text() == "a\\n");
    ExecuteEditorCommand(document, IDM_EDIT_UNESCAPECCHARS);
    require(document.Text() == "a\n");
    load("aBc");
    ExecuteEditorCommand(document, IDM_EDIT_INVERTCASE);
    require(document.Text() == "AbC");
    load("中");
    ExecuteEditorCommand(document, IDM_EDIT_CHAR2HEX);
    require(document.Text() == "\\u4E2D");
    ExecuteEditorCommand(document, IDM_EDIT_HEX2CHAR);
    require(document.Text() == "中");
    load("é");
    document.encoding = files::FromCodePage(1252);
    ExecuteEditorCommand(document, IDM_EDIT_SHOW_HEX);
    require(document.Text() == "é[E9]");
    document.encoding = files::Encoding::Utf8;
    load("-0xFF");
    ExecuteEditorCommand(document, IDM_EDIT_NUM2DEC);
    require(document.Text() == "-255");
    load("42");
    ExecuteEditorCommand(document, IDM_EDIT_NUM2BIN);
    require(document.Text() == "0b101010");
    load("0xFF 0o10 0b11 256");
    ExecuteEditorCommand(document, IDM_EDIT_NUM2BIN);
    require(document.Text() == "0b11111111 0b1000 0b11 0b1_00000000");
    load("0012");
    ExecuteEditorCommand(document, CMD_INCREASENUM);
    require(document.Text() == "0013");
    load("4294967295");
    ExecuteEditorCommand(document, CMD_INCREASENUM);
    require(document.Text() == "4294967295");
    load("0");
    ExecuteEditorCommand(document, CMD_DECREASENUM);
    require(document.Text() == "0");
    for (UINT command : {IDM_EDIT_NUM2BIN, IDM_EDIT_NUM2OCT, IDM_EDIT_NUM2DEC, IDM_EDIT_NUM2HEX}) {
        document.Load({std::string("\0" "12\0\0" "0xff\0tail\0", 15)});
        document.Send(SCI_SELECTALL);
        ExecuteEditorCommand(document, command);
        const auto text = document.Text();
        require(std::count(text.begin(), text.end(), '\0') == 5 && text.ends_with(std::string("\0tail\0", 6)));
        document.Send(SCI_UNDO);
        require(document.Text() == std::string("\0" "12\0\0" "0xff\0tail\0", 15));
    }
    document.Load({std::string("12\0tail", 7)});
    document.Send(SCI_SELECTALL);
    ExecuteEditorCommand(document, IDM_EDIT_NUM2HEX);
    require(document.Text() == std::string("0xc\0tail", 8));
    load("abc123 abc456\n中文");
    document.Send(SCI_GOTOPOS, 0);
    document.search.regex = true;
    document.search.findText = L"abc([0-9]+)";
    document.search.replaceText = L"value=\\1";
    require(document.ReplaceAll() == 2);
    require(document.Text() == "value=123 value=456\n中文");
    document.Send(SCI_UNDO);
    require(document.Text() == "abc123 abc456\n中文");
    load("prefix123 prefixABC");
    document.search.regex = true;
    document.search.useBoostRegex = true;
    document.search.findText = L"(?<=prefix)[0-9]+";
    document.Send(SCI_GOTOPOS, 0);
    require(document.FindNext());
    require(document.Send(SCI_GETSELECTIONSTART) == 6);
    load("first\nsecond\n");
    document.Send(SCI_GOTOPOS, 0);
    document.search.regex = true;
    document.search.findText = L"^";
    document.search.replaceText = L">";
    require(document.ReplaceAll() >= 2);
    require(document.Text().starts_with(">first\n>second"));
    load("a1 a2 ab\nA3");
    document.search.wildcard = true;
    document.search.findText = L"a?";
    document.search.flags = SCFIND_MATCHCASE;
    require(document.FindAll() == 3);
    require(document.FindAll(true) == 3);
    require(document.Send(SCI_GETSELECTIONS) == 3);
    require(document.Send(SCI_INDICATORVALUEAT, 12, 0) != 0);
    load("ab");
    document.search.regex = true;
    document.search.wrap = false;
    document.search.findText = L"(?=.)";
    document.search.useBoostRegex = true;
    document.Send(SCI_GOTOPOS, 0);
    require(document.FindNext());
    require(document.Send(SCI_GETCURRENTPOS) == 0);
    require(document.FindNext());
    require(document.Send(SCI_GETCURRENTPOS) == 1);
    require(!document.FindNext());
    document.search.lastMatchStart = document.search.lastMatchEnd = -1;
    document.search.findText = L"$";
    document.Send(SCI_GOTOPOS, 0);
    require(document.FindNext());
    require(!document.FindNext());
    require(!document.FindNext());
    document.search.findText = L"[";
    bool invalid = false;
    try {
        document.ReplaceAll();
    } catch (const std::exception &) {
        invalid = true;
    }
    require(invalid);
    require(document.Text() == "ab");
    {
        // Empty input invalid regex throws before opening an undo action; zero-match ReplaceAll preserves undo.
        load("");
        document.search.regex = true;
        document.search.useBoostRegex = true;
        document.search.findText = L"[";
        bool emptyInvalid = false;
        try {
            document.ReplaceAll();
        } catch (const std::runtime_error &) {
            emptyInvalid = true;
        }
        require(emptyInvalid && !document.Send(SCI_CANUNDO));
        load("alpha");
        document.Send(SCI_APPENDTEXT, 5, reinterpret_cast<LPARAM>(" beta"));
        require(document.Send(SCI_CANUNDO));
        document.search.regex = false;
        document.search.findText = L"absent";
        document.search.replaceText = L"replaced";
        document.search.lastMatchStart = 2;
        document.search.lastMatchEnd = 4;
        require(document.ReplaceAll() == 0);
        require(document.search.lastMatchStart == -1 && document.search.lastMatchEnd == -1);
        require(document.Text() == "alpha beta" && document.Send(SCI_CANUNDO));
        document.Send(SCI_UNDO);
        require(document.Text() == "alpha");
        // Mid-search regex failure closes its undo group cleanly.
        const std::string complexInput = "x\n" + std::string(100, 'a') + "!";
        load(complexInput.c_str());
        document.search.regex = true;
        document.search.useBoostRegex = true;
        document.search.findText = L"x|(?:a+)+$";
        document.search.replaceText = L"_";
        bool complexFailed = false;
        try {
            document.ReplaceAll();
        } catch (const std::runtime_error &) {
            complexFailed = true;
        }
        require(complexFailed && document.Send(SCI_CANUNDO));
        document.Send(SCI_UNDO);
        require(document.Text() == complexInput);
        // FindAll preserves pre-exception state on invalid regex and clears indicators/bookmarks on zero matches.
        load("alpha beta\ngamma");
        document.Send(SCI_SETINDICATORCURRENT, 12);
        document.Send(SCI_INDICATORFILLRANGE, 0, 5);
        document.Send(SCI_MARKERADD, 0, 0);
        document.Send(SCI_SETMULTIPLESELECTION, FALSE);
        document.Send(SCI_SETSEL, 1, 4);
        document.Send(SCI_SETINDICATORCURRENT, 3);
        document.Send(SCI_SETSEARCHFLAGS, SCFIND_WHOLEWORD);
        document.Send(SCI_SETTARGETRANGE, 1, 3);
        document.search.matches = 9;
        document.search.regex = true;
        document.search.useBoostRegex = true;
        document.search.findText = L"[";
        bool findAllInvalid = false;
        try {
            document.FindAll(true, true);
        } catch (const std::runtime_error &) {
            findAllInvalid = true;
        }
        require(findAllInvalid && document.search.matches == 9);
        require(document.Send(SCI_INDICATORVALUEAT, 12, 0) != 0 && (document.Send(SCI_MARKERGET, 0) & 1) != 0);
        require(document.Send(SCI_GETSELECTIONSTART) == 1 && document.Send(SCI_GETSELECTIONEND) == 4);
        require(!document.Send(SCI_GETMULTIPLESELECTION));
        require(document.Send(SCI_GETINDICATORCURRENT) == 3 && document.Send(SCI_GETSEARCHFLAGS) == SCFIND_WHOLEWORD);
        require(document.Send(SCI_GETTARGETSTART) == 1 && document.Send(SCI_GETTARGETEND) == 3);
        for (bool useRegex : {false, true}) {
            document.Send(SCI_SETINDICATORCURRENT, 12);
            document.Send(SCI_INDICATORFILLRANGE, 0, 5);
            document.Send(SCI_MARKERADD, 0, 0);
            document.Send(SCI_SETMULTIPLESELECTION, FALSE);
            document.Send(SCI_SETSEL, 1, 4);
            document.Send(SCI_SETINDICATORCURRENT, 3);
            document.Send(SCI_SETSEARCHFLAGS, SCFIND_WHOLEWORD);
            document.Send(SCI_SETTARGETRANGE, 1, 3);
            document.search.matches = 9;
            document.search.regex = useRegex;
            document.search.useBoostRegex = useRegex;
            document.search.findText = useRegex ? L"absent[0-9]+" : L"absent";
            require(document.FindAll(true, true) == 0 && document.search.matches == 0);
            require(document.Send(SCI_INDICATORVALUEAT, 12, 0) == 0 && document.Send(SCI_MARKERGET, 0) == 0);
            require(document.Send(SCI_GETSELECTIONSTART) == 1 && document.Send(SCI_GETSELECTIONEND) == 4);
            require(!document.Send(SCI_GETMULTIPLESELECTION));
            require(document.Send(SCI_GETINDICATORCURRENT) == 3 &&
                    document.Send(SCI_GETSEARCHFLAGS) == SCFIND_WHOLEWORD);
            require(document.Send(SCI_GETTARGETSTART) == 1 && document.Send(SCI_GETTARGETEND) == 3);
        }
        // Sparse/late first match reuse in FindAll, ReplaceAll, and CollectMatches.
        const std::string sparse = std::string(128 * 1024, 'x') + "\n中文😀 tail_hit\nend_hit";
        load(sparse.c_str());
        document.search.regex = true;
        document.search.useBoostRegex = true;
        document.search.findText = L"[a-z]+_hit";
        document.search.replaceText = L"REPL";
        auto collected = document.CollectMatches();
        require(collected.size() == 2);
        require(document.FindAll(true, true) == 2 && document.Send(SCI_GETSELECTIONS) == 2);
        require(document.Send(SCI_GETSELECTIONNSTART, 0) == collected[0].start &&
                document.Send(SCI_GETSELECTIONNEND, 0) == collected[0].end);
        require(document.Send(SCI_GETSELECTIONNSTART, 1) == collected[1].start &&
                document.Send(SCI_GETSELECTIONNEND, 1) == collected[1].end);
        require(document.Send(SCI_INDICATORVALUEAT, 12, collected[0].start) != 0 &&
                document.Send(SCI_INDICATORVALUEAT, 12, collected[1].start) != 0);
        require((document.Send(SCI_MARKERGET, 1) & 1) != 0 && (document.Send(SCI_MARKERGET, 2) & 1) != 0);
        require(document.ReplaceAll() == 2);
        require(document.Text() == std::string(128 * 1024, 'x') + "\n中文😀 REPL\nREPL");
        document.Send(SCI_UNDO);
        require(document.Text() == sparse);
        document.search.findText = L"missing[0-9]+";
        require(document.CollectMatches().empty());
        document.Send(SCI_SETMULTIPLESELECTION, FALSE);
    }
    load("one\ttwo\nthree");
    document.search.transformBackslashes = true;
    document.search.findText = L"\\t";
    document.Send(SCI_GOTOPOS, 0);
    require(document.FindNext());
    require(document.Send(SCI_GETSELECTIONSTART) == 3);
    load("text");
    ExecuteEditorCommand(document, IDM_INSERT_UNICODE_ZWJ);
    require(document.Text() == "\xE2\x80\x8D");
    load("hello");
    ExecuteEditorCommand(document, IDM_EDIT_SHOW_HEX);
    require(document.Text() == "hello[68 65 6C 6C 6F]");
    load("$Date: old $\n$Date: second $");
    document.Send(SCI_GOTOPOS, 0);
    ExecuteEditorCommand(document, CMD_TIMESTAMPS);
    require(document.Text().find("old") == std::string::npos);
    require(document.Text().find("second") == std::string::npos);
    load("");
    ExecuteEditorCommand(document, IDM_EDIT_INSERT_GUID);
    require(document.Text().size() == 36);
    require(document.Text()[8] == '-' && document.Text()[13] == '-');
    require(document.Text().find_first_of("{}ABCDEF") == std::string::npos);
    load("");
    ExecuteEditorCommand(document, IDM_EDIT_INSERT_LOC_DATETIME);
    require(document.Text().size() == 19 && document.Text()[4] == '-' && document.Text()[10] == ' ');
    load("");
    ExecuteEditorCommand(document, IDM_EDIT_INSERT_UTC_DATETIME);
    require(document.Text().size() == 20 && document.Text()[10] == 'T' && document.Text().back() == 'Z');
    load("");
    document.runtime.dateTimeShort = L"%Y-%m";
    ExecuteEditorCommand(document, IDM_EDIT_INSERT_SHORTDATE);
    require(document.Text().size() == 7 && document.Text()[4] == '-');
    document.runtime.dateTimeShort.clear();
    load("retain");
    document.runtime.dateTimeShort = std::wstring(1000, L'x');
    bool longTemplate = false;
    try {
        ExecuteEditorCommand(document, IDM_EDIT_INSERT_SHORTDATE);
    } catch (const std::exception &) {
        longTemplate = true;
    }
    require(longTemplate && document.Text() == "retain");
    document.runtime.dateTimeShort.clear();
    load("é");
    document.search.findText = L"\\xC3\\xA9";
    document.search.transformBackslashes = true;
    document.Send(SCI_GOTOPOS, 0);
    require(document.FindNext());
    require(document.Send(SCI_GETSELECTIONEND) == 2);
    const char *clipboardReplacement = "literal\\1";
    document.Send(SCI_COPYTEXT, strlen(clipboardReplacement), reinterpret_cast<LPARAM>(clipboardReplacement));
    load("abc");
    document.search.regex = true;
    document.search.findText = L"(abc)";
    document.search.replaceText = L"^c";
    require(document.ReplaceAll() == 1);
    if (document.Text() != "literal\\1")
        throw std::runtime_error("Clipboard replacement actual=[" + document.Text() + "]");
    load("abc");
    ExecuteEditorCommand(document, CMD_ENCLOSE_TRIPLE_SQ);
    require(document.Text() == std::string(3, '\'') + "abc" + std::string(3, '\''));
    require(document.Send(SCI_GETSELECTIONSTART) == 3 && document.Send(SCI_GETSELECTIONEND) == 6);
    load("");
    ExecuteEditorCommand(document, CMD_ENCLOSE_TRIPLE_BT);
    require(document.Text() == "``````");
    require(document.Send(SCI_GETCURRENTPOS) == 3 && document.Send(SCI_GETANCHOR) == 3);
    auto clipboardText = [&] {
        require(OpenEditClipboard(document.hwnd));
        auto memory = GetClipboardData(CF_UNICODETEXT);
        std::wstring value;
        if (memory) {
            auto *text = static_cast<const wchar_t *>(GlobalLock(memory));
            if (text) {
                value = text;
                GlobalUnlock(memory);
            }
        }
        CloseClipboard();
        return files::ToUtf8(value);
    };
    load("one");
    document.Send(SCI_COPY);
    load("two");
    ExecuteEditorCommand(document, IDM_EDIT_COPYADD);
    require(clipboardText() == "one\r\n\r\ntwo");
    load("swap");
    ExecuteEditorCommand(document, IDM_EDIT_SWAP);
    require(document.Text() == "one\r\n\r\ntwo" && clipboardText() == "swap");
    load("");
    ExecuteEditorCommand(document, IDM_EDIT_SWAP);
    require(document.Text() == "swap");
    require(!IsClipboardFormatAvailable(CF_UNICODETEXT));
    load("first\n\t中😀");
    document.Send(SCI_SETTABWIDTH, 4);
    require(document.Send(SCI_GETCOLUMN, document.Send(SCI_GETLENGTH)) == 6);
    load("a\nbbb\ncc");
    document.Send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
    document.Send(SCI_SETRECTANGULARSELECTIONANCHOR, 1);
    document.Send(SCI_SETRECTANGULARSELECTIONCARET, 8);
    const auto rectMode = document.Send(SCI_SELECTIONISRECTANGLE);
    const auto selected0 = document.Send(SCI_GETLINESELENDPOSITION, 0),
               selected1 = document.Send(SCI_GETLINESELENDPOSITION, 1),
               selected2 = document.Send(SCI_GETLINESELENDPOSITION, 2);
    ExecuteEditorCommand(document, IDM_EDIT_PADWITHSPACES);
    if (document.Text() != "a \nbbb\ncc")
        throw std::runtime_error("Pad actual=[" + document.Text() + "] rect=" + std::to_string(rectMode) +
                                 " ends=" + std::to_string(selected0) + "," + std::to_string(selected1) + "," +
                                 std::to_string(selected2));
    require(document.Send(SCI_SELECTIONISRECTANGLE));
    document.Send(SCI_SETSELECTIONMODE, SC_SEL_STREAM);
    load("c\nb\nc");
    document.Send(SCI_GOTOPOS, 0);
    require(!EditorCommandState(&document, IDM_EDIT_REMOVEDUPLICATELINE).enabled);
    require(!EditorCommandState(&document, IDM_EDIT_SORTLINES).enabled);
    ExecuteEditorCommand(document, IDM_EDIT_REMOVEDUPLICATELINE);
    require(document.Text() == "c\nb\nc");
    document.Send(SCI_SETSEL, 0, 1);
    require(!EditorCommandState(&document, IDM_EDIT_SORTLINES).enabled);
    document.Send(SCI_SELECTALL);
    require(EditorCommandState(&document, IDM_EDIT_REMOVEDUPLICATELINE).enabled);
    ExecuteEditorCommand(document, IDM_EDIT_REMOVEDUPLICATELINE);
    require(document.Text() == "b");
    load("color\té");
    document.Send(SCI_STYLESETFORE, STYLE_DEFAULT, RGB(1, 2, 3));
    ExecuteEditorCommand(document, IDM_EDIT_COPYRTF);
    require(OpenEditClipboard(document.hwnd));
    auto rich = GetClipboardData(RegisterClipboardFormatW(L"Rich Text Format"));
    require(rich != nullptr);
    auto *richBytes = static_cast<const char *>(GlobalLock(rich));
    require(richBytes != nullptr);
    std::string richText = richBytes;
    GlobalUnlock(rich);
    CloseClipboard();
    require(richText.starts_with("{\\rtf1"));
    require(richText.find("\\u233?") != std::string::npos);
    // Verify CopyAll uses SCI_COPYRANGE without altering selection or clipboard equivalence.
    {
        struct CopyTrace {
            SciFnDirect original = nullptr;
            HWND window = nullptr;
            size_t getText = 0, copyText = 0, copyRange = 0;
        };
        static thread_local CopyTrace* activeCopyTrace = nullptr;
        CopyTrace trace{document.directFunction, document.hwnd};
        auto hook = [](sptr_t ptr, unsigned msg, uptr_t w, sptr_t l) -> sptr_t {
            auto& t = *activeCopyTrace;
            if (msg == SCI_GETTEXT) ++t.getText;
            if (msg == SCI_COPYTEXT) ++t.copyText;
            if (msg == SCI_COPYRANGE) ++t.copyRange;
            return t.original ? t.original(ptr, msg, w, l) : SendMessageW(t.window, msg, w, l);
        };
        load("");
        require(!EditorCommandState(&document, IDM_EDIT_COPYALL).enabled);
        const std::string payload = "alpha\r\n中文\n😀\r\nend";
        load(payload.c_str());
        document.Send(SCI_SETSEL, 2, 7);
        document.directFunction = hook;
        activeCopyTrace = &trace;
        struct RestoreCopyDirect {
            EditorDocument& doc;
            SciFnDirect orig;
            ~RestoreCopyDirect() { doc.directFunction = orig; activeCopyTrace = nullptr; }
        } restoreCopy{document, trace.original};
        require(ExecuteEditorCommand(document, IDM_EDIT_COPYALL));
        require(trace.copyRange == 1 && trace.getText == 0 && trace.copyText == 0);
        require(document.Send(SCI_GETSELECTIONSTART) == 2 && document.Send(SCI_GETSELECTIONEND) == 7);
        require(clipboardText() == payload);
    }
    RunEditScopeTests(document);
    document.Send(SCI_SETSAVEPOINT);
    document.encodingDirty = false;
}
