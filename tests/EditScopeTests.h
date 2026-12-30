#pragma once
#include "../src/win32/EditNumbers.h"
#include "../src/win32/EditorCommands.h"
#include "../src/win32/StyleManager.h"
#include "EditDialogTests.h"
#include "StyleDialogTests.h"
#include <source_location>
inline void RunEditScopeTests(EditorDocument &d) {
    auto require = [](bool condition, std::source_location source = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("Edit scope assertion at line " + std::to_string(source.line()));
    };
    auto load = [&](const char *text) {
        d.Send(SCI_SETREADONLY, FALSE);
        d.Send(SCI_SETSELECTIONMODE, SC_SEL_STREAM);
        d.Load({text});
        d.Send(SCI_SETTABWIDTH, 4);
        d.Send(SCI_SELECTALL);
    };
    load("a\tz\tx");
    d.Send(SCI_SETSEL, 0, 3);
    ExecuteEditorCommand(d, IDM_EDIT_CONVERTTABS);
    require(d.Text() == "a   z\tx");
    d.Send(SCI_UNDO);
    require(d.Text() == "a\tz\tx");
    load("\xF0\x9F\x98\x80\tz\n\xE4\xB8\xAD\tz");
    ExecuteEditorCommand(d, IDM_EDIT_CONVERTTABS);
    require(d.Text() == "\xF0\x9F\x98\x80  z\n\xE4\xB8\xAD   z");
    d.Send(SCI_UNDO);
    require(d.Text() == "\xF0\x9F\x98\x80\tz\n\xE4\xB8\xAD\tz");
    load("\xF0\x9F\x98\x80  z\n\xE4\xB8\xAD   z");
    ExecuteEditorCommand(d, IDM_EDIT_CONVERTSPACES);
    require(d.Text() == "\xF0\x9F\x98\x80\tz\n\xE4\xB8\xAD\tz");
    d.Send(SCI_UNDO);
    require(d.Text() == "\xF0\x9F\x98\x80  z\n\xE4\xB8\xAD   z");
    load("  a\t \r\n\t b  \r\tc\t");
    d.Send(SCI_SETSEL, 3, 3);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLINES);
    require(d.Text() == "  a\r\n\t b\r\tc");
    require(!d.Send(SCI_CANUNDO) || (d.Send(SCI_UNDO), d.Text() == "  a\t \r\n\t b  \r\tc\t" && !d.Send(SCI_CANUNDO)));
    d.Send(SCI_SETSEL, 3, 3);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLEAD);
    require(d.Text() == "a\t \r\nb  \rc\t");
    d.Send(SCI_UNDO);
    require(d.Text() == "  a\t \r\n\t b  \r\tc\t" && !d.Send(SCI_CANUNDO));
    const auto virtualSpace = d.Send(SCI_GETVIRTUALSPACEOPTIONS);
    d.Send(SCI_SETVIRTUALSPACEOPTIONS, SCVS_RECTANGULARSELECTION);
    for (const UINT command : {IDM_EDIT_TRIMLINES, IDM_EDIT_TRIMLEAD})
    {
        const bool trailing = command == IDM_EDIT_TRIMLINES;
        const auto input = trailing ? "ab  \ncd  " : "  ab\n  cd";
        for (const int lineCount : {1, 2})
        {
            const bool multiline = lineCount == 2;
            const auto rectangleInput = multiline ? (trailing ? "ab  \ncd" : "  ab\ncd") : input;
            load(rectangleInput);
            const int start = multiline ? 0 : 5;
            const auto end = d.Send(SCI_GETLENGTH);
            d.Send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
            d.Send(SCI_SETRECTANGULARSELECTIONANCHOR, trailing ? start : end);
            d.Send(SCI_SETRECTANGULARSELECTIONCARET, trailing ? end : start);
            d.Send(trailing ? SCI_SETRECTANGULARSELECTIONCARETVIRTUALSPACE
                            : SCI_SETRECTANGULARSELECTIONANCHORVIRTUALSPACE,
                   3);
            require(d.Send(SCI_GETSELECTIONS) == lineCount);
            ExecuteEditorCommand(d, command);
            require(d.Text() == "ab\ncd");
            require(d.Send(SCI_GETSELECTIONMODE) == SC_SEL_RECTANGLE);
            require(d.Send(SCI_GETSELECTIONS) == lineCount);
            const int trimmedStart = multiline ? 0 : 3;
            require(d.Send(SCI_GETRECTANGULARSELECTIONANCHOR) == (trailing ? trimmedStart : 5));
            require(d.Send(SCI_GETRECTANGULARSELECTIONCARET) == (trailing ? 5 : trimmedStart));
            require(d.Send(SCI_GETRECTANGULARSELECTIONANCHORVIRTUALSPACE) == (trailing ? 0 : 3));
            require(d.Send(SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE) == (trailing ? 3 : 0));
            d.Send(SCI_UNDO);
            require(d.Text() == rectangleInput);
        }
        load(input);
        d.Send(SCI_SETSEL, 4, 0);
        ExecuteEditorCommand(d, command);
        require(d.Text() == (trailing ? "ab\ncd  " : "ab\n  cd"));
        require(d.Send(SCI_GETSELECTIONMODE) == SC_SEL_STREAM);
        require(d.Send(SCI_GETANCHOR) == 2 && d.Send(SCI_GETCURRENTPOS) == 0);
    }
    load("ab  ");
    d.Send(SCI_MARKERADD, 0, 0);
    d.Send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
    d.Send(SCI_SETRECTANGULARSELECTIONANCHOR, 4);
    d.Send(SCI_SETRECTANGULARSELECTIONCARET, 4);
    d.Send(SCI_SETRECTANGULARSELECTIONANCHORVIRTUALSPACE, 3);
    d.Send(SCI_SETRECTANGULARSELECTIONCARETVIRTUALSPACE, 1);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLINES);
    require(d.Text() == "ab" && (d.Send(SCI_MARKERGET, 0) & 1) != 0);
    require(d.Send(SCI_GETSELECTIONMODE) == SC_SEL_RECTANGLE);
    require(d.Send(SCI_GETRECTANGULARSELECTIONANCHORVIRTUALSPACE) == 3);
    require(d.Send(SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE) == 1);
    d.Send(SCI_MARKERDELETEALL, 0);
    d.Send(SCI_SETVIRTUALSPACEOPTIONS, virtualSpace);
    // Multi-selection trim fallback (main selection [6, 11] only)
    load("  a  \n  b  ");
    d.Send(SCI_SETMULTIPLESELECTION, TRUE);
    d.Send(SCI_CLEARSELECTIONS);
    d.Send(SCI_SETSEL, 0, 5);
    d.Send(SCI_ADDSELECTION, 6, 11);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLINES);
    require(d.Text() == "  a  \n  b");
    d.Send(SCI_SETMULTIPLESELECTION, FALSE);
    // Multi-line Modify Lines with variables, skip-empty, mixed EOLs, and single undo
    load("alpha\r\n\nbeta\rgamma");
    d.Send(SCI_SELECTALL);
    EditDialogTest::Run(d, IDM_EDIT_MODIFYLINES, [](HWND dialog) {
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L"$(0L):$(0N):$(0I):");
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"!");
        CheckDlgButton(dialog, IDC_MODIFY_LINE_SKIP_EMPTY, BST_CHECKED);
    });
    require(d.Text() == "1:1:0:alpha!\r\n\n3:2:1:beta!\r4:3:2:gamma!");
    d.Send(SCI_UNDO);
    require(d.Text() == "alpha\r\n\nbeta\rgamma" && !d.Send(SCI_CANUNDO));
    // Invalid UTF-8 preserves error semantics
    load("\xFF\xFE\na");
    bool invalidUtf8Failed = false;
    try {
        ExecuteEditorCommand(d, IDM_EDIT_CONVERTTABS);
    } catch (const std::runtime_error&) {
        invalidUtf8Failed = true;
    }
    require(invalidUtf8Failed);
    // Number conversions and increments
    require(ConvertNumbers("0 10 0xFF 0O17 0b1111_0000 0", 16) == "0 0xa 0xFF 0xf 0xf0 0");
    require(ConvertNumbers("0 10 0xFF 0O17 0b1010", 2) == "0 0b1010 0b11111111 0b1111 0b1010");
    require(ConvertNumbers("0 255 0x100", 8) == "0 0O377 0O400");
    require(ConvertNumbers("0x100", 2) == "0b1_00000000");
    require(ConvertNumbers("0x1a 0O10 0b101", 10) == "26 8 5");
    require(ModifyNumber("0x01", false) == "00");
    require(ModifyNumber("0x00", true) == "0x1");
    require(ModifyNumber("0x0f", true) == "0x10");
    require(ModifyNumber("009", true) == "010");
    // Bookmark/line-marker preservation across batched whitespace, padding, strip, and Modify Lines edits + undo/redo
    auto testBookmarks = [&](UINT command, const char* input, LRESULT selStart, LRESULT selEnd, const char* expected) {
        load(input);
        d.Send(SCI_SETSEL, selStart, selEnd);
        d.Send(SCI_MARKERDELETEALL, static_cast<WPARAM>(-1));
        d.Send(SCI_MARKERADD, 0, 0);
        d.Send(SCI_MARKERADD, 2, 0);
        if (command == IDM_EDIT_MODIFYLINES) {
            EditDialogTest::Run(d, command, [](HWND dialog) {
                SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L">");
                SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"<");
                CheckDlgButton(dialog, IDC_MODIFY_LINE_SKIP_EMPTY, BST_UNCHECKED);
            });
        } else {
            ExecuteEditorCommand(d, command);
        }
        require(d.Text() == expected);
        require((d.Send(SCI_MARKERGET, 0) & 1) != 0 && (d.Send(SCI_MARKERGET, 1) & 1) == 0 && (d.Send(SCI_MARKERGET, 2) & 1) != 0);
        d.Send(SCI_UNDO);
        require(d.Text() == input && (d.Send(SCI_MARKERGET, 0) & 1) != 0 && (d.Send(SCI_MARKERGET, 2) & 1) != 0);
        d.Send(SCI_REDO);
        require(d.Text() == expected && (d.Send(SCI_MARKERGET, 0) & 1) != 0 && (d.Send(SCI_MARKERGET, 2) & 1) != 0);
        d.Send(SCI_MARKERDELETEALL, static_cast<WPARAM>(-1));
    };
    testBookmarks(IDM_EDIT_TRIMLINES, "a  \nb \nc  ", 0, 0, "a\nb\nc");
    testBookmarks(IDM_EDIT_TRIMLEAD, "  a\n b\n  c", 0, 0, "a\nb\nc");
    testBookmarks(IDM_EDIT_TRIMLINES, "a  \nb  \nc  ", 0, 6, "a\nb  \nc  ");
    testBookmarks(IDM_EDIT_PADWITHSPACES, "a\nbbb\nc", 1, 1, "a  \nbbb\nc  ");
    testBookmarks(IDM_EDIT_STRIP1STCHAR, "ab\ncd\nef", 0, 8, "b\nd\nf");
    testBookmarks(IDM_EDIT_STRIPLASTCHAR, "ab\ncd\nef", 0, 8, "a\nc\ne");
    testBookmarks(IDM_EDIT_MODIFYLINES, "a\nb\nc", 0, 5, ">a<\n>b<\n>c<");
    // Caret/anchor preservation for single-line and empty-selection Pad With Spaces without markers
    load("a\nbbb");
    d.Send(SCI_SETSEL, 1, 1);
    ExecuteEditorCommand(d, IDM_EDIT_PADWITHSPACES);
    require(d.Text() == "a  \nbbb" && d.Send(SCI_GETCURRENTPOS) == 1 && d.Send(SCI_GETANCHOR) == 1);
    load("a\nbbb");
    d.Send(SCI_SETSEL, 2, 4);
    ExecuteEditorCommand(d, IDM_EDIT_PADWITHSPACES);
    require(d.Text() == "a  \nbbb" && d.Send(SCI_GETSELECTIONSTART) == 4 && d.Send(SCI_GETSELECTIONEND) == 6);
    load("a   z    q");
    d.Send(SCI_SETSEL, 0, 5);
    ExecuteEditorCommand(d, IDM_EDIT_CONVERTSPACES);
    require(d.Text() == "a\tz    q");
    d.Send(SCI_UNDO);
    require(d.Text() == "a   z    q");
    load("one  two  three");
    d.Send(SCI_SETSEL, 3, 8);
    ExecuteEditorCommand(d, IDM_EDIT_COMPRESSWS);
    require(d.Text() == "one two  three");
    d.Send(SCI_UNDO);
    require(d.Text() == "one  two  three");
    load("a  \nb  ");
    d.Send(SCI_SETSEL, 0, 6);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLINES);
    require(d.Text() == "a\nb  ");
    d.Send(SCI_UNDO);
    require(d.Text() == "a  \nb  ");
    load("  abc\n  xyz");
    d.Send(SCI_SETSEL, 1, 9);
    ExecuteEditorCommand(d, IDM_EDIT_TRIMLEAD);
    require(d.Text() == "  abc\nxyz");
    d.Send(SCI_UNDO);
    require(d.Text() == "  abc\n  xyz");
    const auto undoSelectionHistory = d.Send(SCI_GETUNDOSELECTIONHISTORY);
    d.Send(SCI_SETUNDOSELECTIONHISTORY, SC_UNDO_SELECTION_HISTORY_DISABLED);
    auto requireDuplicateText = [&](const char *expected, const char *operation) {
        const auto actual = d.Text();
        if (actual != expected)
            throw std::runtime_error(std::string("Duplicate lines ") + operation + ": expected [" + expected +
                                     "], actual [" + actual + "], selection [" +
                                     std::to_string(d.Send(SCI_GETSELECTIONSTART)) + ", " +
                                     std::to_string(d.Send(SCI_GETSELECTIONEND)) + "]");
    };
    load("one\ntwo\none");
    require(EditorCommandState(&d, IDM_EDIT_MERGEDUPLICATELINE).enabled);
    ExecuteEditorCommand(d, IDM_EDIT_MERGEDUPLICATELINE);
    requireDuplicateText("one\ntwo", "merge");
    d.Send(SCI_UNDO);
    requireDuplicateText("one\ntwo\none", "undo merge");
    // Scintilla's default undo behavior restores text and collapses the selection.
    // Upstream requires more than one selected line for either duplicate command.
    require(d.Send(SCI_GETSELECTIONEMPTY));
    require(!EditorCommandState(&d, IDM_EDIT_MERGEDUPLICATELINE).enabled);
    require(!EditorCommandState(&d, IDM_EDIT_REMOVEDUPLICATELINE).enabled);
    ExecuteEditorCommand(d, IDM_EDIT_REMOVEDUPLICATELINE);
    requireDuplicateText("one\ntwo\none", "remove without selection");
    d.Send(SCI_SELECTALL);
    require(EditorCommandState(&d, IDM_EDIT_REMOVEDUPLICATELINE).enabled);
    ExecuteEditorCommand(d, IDM_EDIT_REMOVEDUPLICATELINE);
    requireDuplicateText("two", "remove");
    d.Send(SCI_UNDO);
    requireDuplicateText("one\ntwo\none", "undo remove");
    d.Send(SCI_SETUNDOSELECTIONHISTORY, undoSelectionHistory);
    load("  \n\nbody");
    d.Send(SCI_SETSEL, 1, 4);
    ExecuteEditorCommand(d, IDM_EDIT_REMOVEBLANKLINES);
    require(d.Text() == "  \nbody");
    load("first\nsecond\nthird");
    d.Send(SCI_GOTOPOS, d.Send(SCI_POSITIONFROMLINE, 1));
    EditDialogTest::Run(d, IDM_EDIT_MODIFYLINES, [](HWND dialog) {
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L">");
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"");
        CheckDlgButton(dialog, IDC_MODIFY_LINE_SKIP_EMPTY, BST_UNCHECKED);
    });
    require(d.Text() == "first\n>second\nthird");
    require(d.Send(SCI_GETCURRENTPOS) == 6 && d.Send(SCI_GETANCHOR) == 6);
    d.Send(SCI_UNDO);
    require(d.Text() == "first\nsecond\nthird");
    load("a\n");
    d.Send(SCI_GOTOPOS, d.Send(SCI_GETLENGTH));
    EditDialogTest::Run(d, IDM_EDIT_MODIFYLINES, [](HWND dialog) {
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L">");
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"");
        CheckDlgButton(dialog, IDC_MODIFY_LINE_SKIP_EMPTY, BST_UNCHECKED);
    });
    require(d.Text() == "a\n>");
    require(d.Send(SCI_GETCURRENTPOS) == 2 && d.Send(SCI_GETANCHOR) == 2);
    load("long header\n  x");
    d.Send(SCI_GOTOPOS, d.Send(SCI_POSITIONFROMLINE, 1));
    EditDialogTest::Run(d, IDM_EDIT_ALIGN, [](HWND dialog) {
        CheckRadioButton(dialog, IDC_ALIGN_LEFT, IDC_ALIGN_JUSTIFY_PAR, IDC_ALIGN_LEFT);
    });
    require(d.Text() == "long header\n  x");
    load("one two three more");
    d.Send(SCI_SETSEL, 0, 13);
    d.Send(SCI_SETEOLMODE, SC_EOL_LF);
    EditDialogTest::Run(d, IDM_EDIT_COLUMNWRAP, [](HWND dialog) { SetDlgItemInt(dialog, IDC_COLUMNWRAP, 7, FALSE); });
    require(d.Text() == "one two\nthree more");
    load("x\nx\nx\nx\nx\nx\nx\nx\nx\nx\n");
    EditDialogTest::Run(d, IDM_EDIT_MODIFYLINES, [](HWND dialog) {
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L"$(0I):");
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"");
    });
    require(d.Text().starts_with("0:x\n1:x\n"));
    auto numbered = std::string(97, '\n') + "x\nx\nx";
    load(numbered.c_str());
    d.Send(SCI_SETSEL, 97, d.Send(SCI_GETLENGTH));
    EditDialogTest::Run(d, IDM_EDIT_MODIFYLINES, [](HWND dialog) {
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_PREFIX, L"$(0L):");
        SetDlgItemTextW(dialog, IDC_MODIFY_LINE_APPEND, L"");
    });
    require(d.Text().substr(97) == "098:x\n099:x\n100:x");
    auto savedStyle = d.style;
    require(SelectDocumentScheme(d, L"asm"));
    load("mov eax, 1");
    auto owner = GetAncestor(d.hwnd, GA_ROOT);
    StyleDialogTest::Run(owner, d, IDD_EDIT_SETTINGS,
                         [](HWND dialog)
                         {
                             CheckRadioButton(dialog, IDC_ASM_LINE_COMMENT_SEMICOLON, IDC_ASM_LINE_COMMENT_AT,
                                              IDC_ASM_LINE_COMMENT_SLASH);
                             CheckDlgButton(dialog, IDC_AUTO_INSERT_SPACE_COMMENT, BST_UNCHECKED);
                         });
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "//mov eax, 1");
    d.Send(SCI_SELECTALL);
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "mov eax, 1");
    StyleDialogTest::Run(owner, d, IDD_EDIT_SETTINGS,
                         [](HWND dialog)
                         {
                             CheckDlgButton(dialog, IDC_AUTO_INSERT_SPACE_COMMENT, BST_CHECKED);
                         });
    d.Send(SCI_SELECTALL);
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "// mov eax, 1");
    load("mov eax, 1");
    StyleDialogTest::Run(owner, d, IDD_EDIT_SETTINGS,
                         [](HWND dialog)
                         {
                             CheckRadioButton(dialog, IDC_ASM_LINE_COMMENT_SEMICOLON, IDC_ASM_LINE_COMMENT_AT,
                                              IDC_ASM_LINE_COMMENT_SHARP);
                             CheckDlgButton(dialog, IDC_AUTO_INSERT_SPACE_COMMENT, BST_UNCHECKED);
                         });
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "# mov eax, 1");
    require(SelectDocumentScheme(d, L"bat"));
    load("@REM text");
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "text");
    load("@remember text");
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "@rem @remember text");
    require(SelectDocumentScheme(d, L"cpp"));
    load("plain\n//existing");
    d.style.editOptions[IDC_AUTO_INSERT_SPACE_COMMENT] = 1;
    ExecuteEditorCommand(d, IDM_EDIT_LINECOMMENT);
    require(d.Text() == "// plain\n//existing");
    require(SelectDocumentScheme(d, L"matlab"));
    load("value = 1;\n");
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "%{\nvalue = 1;\n%}\n");
    require(d.Send(SCI_GETSELECTIONSTART) == 3 && d.Send(SCI_GETSELECTIONEND) == 14);
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "value = 1;\n");
    require(d.Send(SCI_GETSELECTIONSTART) == 0 && d.Send(SCI_GETSELECTIONEND) == 11);
    d.Send(SCI_UNDO);
    require(d.Text() == "%{\nvalue = 1;\n%}\n");
    d.Send(SCI_UNDO);
    require(d.Text() == "value = 1;\n");
    require(SelectDocumentScheme(d, L"au3"));
    load("#CS\nbody\n#CE\n");
    d.Send(SCI_SETSEL, 4, 9);
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "body\n");
    require(SelectDocumentScheme(d, L"cpp"));
    load("body");
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "/*body*/" && d.Send(SCI_GETSELECTIONSTART) == 2 && d.Send(SCI_GETSELECTIONEND) == 6);
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "body");
    load("\"/*literal*/\"");
    d.Send(SCI_SETSEL, 3, 10);
    ExecuteEditorCommand(d, IDM_EDIT_STREAMCOMMENT);
    require(d.Text() == "\"/*/*literal*/*/\"");
    d.style = std::move(savedStyle);
    d.ConfigureLexer();
    d.Send(SCI_SETSAVEPOINT);
    d.encodingDirty = false;
}
