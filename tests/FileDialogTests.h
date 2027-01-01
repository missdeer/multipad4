#pragma once
#include "../src/win32/FileDialogs.h"
#include "../src/win32/Printing.h"
#include "../src/win32/FileCommands.h"
#include "../src/win32/MainFrame.h"
#include <functional>
#include <cstdio>
#include <source_location>
#include <dlgs.h>
#include "QAArtifacts.h"
#include "../src/win32/UiText.h"
#include "../plugins/Matepath/MenuStrings.h"
#include "../plugins/OpenDocuments/MenuStrings.h"
namespace filedialogtest {
inline thread_local std::function<void(HWND)> action;
inline thread_local std::exception_ptr failure;
inline thread_local HWND owner=nullptr;
inline thread_local HWND active=nullptr;
inline thread_local unsigned ticks=0;
inline void CALLBACK Timer(HWND,UINT,UINT_PTR id,DWORD){
    ++ticks;HWND dialog=GetLastActivePopup(owner);wchar_t type[32]{};GetClassNameW(dialog,type,32);
    // Shell calls in WM_INITDIALOG may dispatch timers before setup finishes.
    if(action && dialog && dialog!=owner && wcscmp(type,L"#32770")==0 && IsWindowVisible(dialog)){
        wchar_t title[256]{};GetWindowTextW(dialog,title,256);fprintf(stderr,"FileDialog activate: %ls\n",title);fflush(stderr);
        active=dialog;auto callback=std::move(action);action={};
        try{callback(dialog);CaptureQAWindow(dialog,title);}catch(...){failure=std::current_exception();PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);}
    }
    if(ticks>200){
        KillTimer(nullptr,id);failure=std::make_exception_ptr(std::runtime_error("File dialog failed to close after action."));
        if(dialog && dialog!=owner && wcscmp(type,L"#32770")==0){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);PostMessageW(dialog,WM_CLOSE,0,0);}
        if(active && IsWindow(active))PostMessageW(active,WM_COMMAND,IDCANCEL,0);
    }
}
inline void Run(const std::function<void(HWND)>& callback,const std::function<void()>& show) {
    failure=nullptr;action=callback;active=nullptr;ticks=0;
    auto timer=SetTimer(nullptr,0,10,Timer);if(!timer)throw std::runtime_error("Cannot install file dialog regression timer.");
    try{show();}catch(...){KillTimer(nullptr,timer);action={};throw;}
    KillTimer(nullptr,timer);action={};if(failure)std::rethrow_exception(failure);
}
inline INT_PTR CALLBACK PrintTemplate(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    PrintSetupHook(dialog,message,w,l);
    if(message==WM_INITDIALOG)return TRUE;
    if(message==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(dialog,LOWORD(w));return TRUE;}
    return FALSE;
}
}
inline void RunFileDialogTests(MainFrame& frame) {
    filedialogtest::owner=frame.m_hWnd;
    fprintf(stderr,"FileDialog tests begin\n");fflush(stderr);
    auto require=[](bool ok,std::source_location where=std::source_location::current()){if(!ok)throw std::runtime_error("File dialog regression failed at line "+std::to_string(where.line()));};
    {
        struct RestoreLanguage { LANGID language = GetThreadUILanguage(); ~RestoreLanguage() { SetThreadUILanguage(language); } } restore;
        const struct { LANGID language; const wchar_t* title; const wchar_t* filter; } locales[] = {
            {MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), L"Untitled ", L"All Files (*.*)"},
            {MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED), L"未命名 ", L"所有文件(*.*)"},
            {MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL), L"未命名 ", L"所有檔案 (*.*)"}
        };
        for (const auto& locale : locales) {
            SetThreadUILanguage(locale.language);
            const struct { HMODULE module; UINT first, last; } resources[] = {
                {GetModuleHandleW(nullptr), IDS_UI_MULTIPAD4_UPDATE, IDS_UI_MENU_DOCUMENT_TAB_SETTINGS},
                {GetModuleHandleW(nullptr), IDS_UI_OPEN_FILTER_NORMAL, IDS_UI_OPEN_FILTER_YAML},
                {GetModuleHandleW(L"Matepath.dll"), IDS_UI_MATEPATH_FILE_BROWSER, IDS_UI_HIDE},
                {GetModuleHandleW(L"OpenDocuments.dll"), IDS_UI_DOCK_LEFT, IDS_UI_OPEN_DOCUMENTS}
            };
            for (const auto& [module, first, last] : resources) {
                if (!module) continue;
                for (UINT id = first; id <= last; ++id) {
                    const wchar_t* text = nullptr;
                    const int length = LoadStringW(module, id, reinterpret_cast<LPWSTR>(&text), 0);
                    require(length > 0 && text[0]);
                    if (PRIMARYLANGID(locale.language) == LANG_ENGLISH)
                        for (int i = 0; i < length; ++i) require(text[i] < 0x3400 || text[i] > 0x9fff);
                }
            }
            const wchar_t* pluginText = nullptr;
            require(LoadStringW(GetModuleHandleW(nullptr), IDS_UI_MATEPATH_FILE_BROWSER, reinterpret_cast<LPWSTR>(&pluginText), 0) == 0);
            require(LoadStringW(GetModuleHandleW(nullptr), IDS_UI_OPEN_DOCUMENTS, reinterpret_cast<LPWSTR>(&pluginText), 0) == 0);
            require(std::wstring_view(UiText(IDS_UI_CANNOT_CREATE_THE_SCINTILLA_EDITOR)) ==
                (PRIMARYLANGID(locale.language) == LANG_ENGLISH ? L"Cannot create the Scintilla editor." : L"无法创建 Scintilla 编辑器。"));
            const auto openFilter = OpenFileFilter();
            std::vector<std::pair<std::wstring, std::wstring>> types;
            size_t position = 0;
            while (position + 1 < openFilter.size()) {
                auto end = openFilter.find(L'\0', position);
                require(end != std::wstring::npos && end > position);
                auto label = openFilter.substr(position, end - position);
                position = end + 1;
                end = openFilter.find(L'\0', position);
                require(end != std::wstring::npos && end > position);
                types.emplace_back(label, openFilter.substr(position, end - position));
                position = end + 1;
            }
            require(position + 1 == openFilter.size() && openFilter[position] == L'\0');
            require(types.size() == 95 && types[0].first == locale.filter && types[0].second == L"*.*");
            require(types[1].first == std::wstring(UiText(IDS_UI_OPEN_FILTER_NORMAL)) + L" (*.txt)");
            require(types[19].second == L"*.cpp;*.cxx;*.cc;*.h;*.hh;*.hpp;*.hxx;*.ino");
            require(types[93].second.ends_with(L";*.wixproj;*.ilproj"));
            require(types.back().second == L"*.yml;*.yaml");
            const auto previousArtifacts = qaArtifactDirectory;
            qaArtifactDirectory = std::filesystem::current_path() / L"tmp/open-file-filter-artifacts";
            filedialogtest::Run([&](HWND dialog) {
                HWND filter = nullptr;
                EnumChildWindows(dialog, [](HWND child, LPARAM parameter) -> BOOL {
                    wchar_t type[32]{}; GetClassNameW(child, type, _countof(type));
                    if (wcscmp(type, L"ComboBox") == 0 && SendMessageW(child, CB_GETCOUNT, 0, 0) == 95) {
                        *reinterpret_cast<HWND*>(parameter) = child; return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&filter));
                require(filter != nullptr && SendMessageW(filter, CB_GETCURSEL, 0, 0) == 0);
                wchar_t label[512]{};
                SendMessageW(filter, CB_GETLBTEXT, 1, reinterpret_cast<LPARAM>(label));
                require(types[1].first == label);
                SendMessageW(filter, CB_SETCURSEL, 19, 0);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(filter), CBN_SELCHANGE), reinterpret_cast<LPARAM>(filter));
                CaptureQAWindow(dialog, (L"open-filter-" + std::to_wstring(locale.language)).c_str());
                SendMessageW(filter, CB_SHOWDROPDOWN, TRUE, 0);
                COMBOBOXINFO info{sizeof(info)};
                require(GetComboBoxInfo(filter, &info));
                CaptureQAWindow(info.hwndList, (L"filter-list-" + std::to_wstring(locale.language)).c_str());
                SendMessageW(filter, CB_SHOWDROPDOWN, FALSE, 0);
                PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
            }, [&] { SendMessageW(frame.m_hWnd, WM_COMMAND, ID_OPEN, 0); });
            auto* document = frame.NewDocument(); require(document != nullptr);
            require(document->untitled == std::wstring(locale.title) + std::to_wstring(frame.untitledCount));
            CaptureQAWindow(frame, locale.title);
            for (auto mode : {SaveMode::Normal, SaveMode::As, SaveMode::Copy}) {
                filedialogtest::Run([&](HWND dialog) {
                    HWND filter = nullptr;
                    std::pair<const wchar_t*, HWND*> match{locale.filter, &filter};
                    EnumChildWindows(dialog, [](HWND child, LPARAM parameter) -> BOOL {
                        auto& match = *reinterpret_cast<std::pair<const wchar_t*, HWND*>*>(parameter);
                        wchar_t text[256]{}, type[32]{};
                        GetWindowTextW(child, text, _countof(text)); GetClassNameW(child, type, _countof(type));
                        if (wcscmp(type, L"ComboBox") == 0 && wcscmp(text, match.first) == 0) { *match.second = child; return FALSE; }
                        return TRUE;
                    }, reinterpret_cast<LPARAM>(&match));
                    require(filter != nullptr);
                    require(SendMessageW(filter, CB_GETCOUNT, 0, 0) == 95);
                    wchar_t label[512]{};
                    SendMessageW(filter, CB_GETLBTEXT, 19, reinterpret_cast<LPARAM>(label));
                    require(types[19].first == label);
                    SendMessageW(filter, CB_GETLBTEXT, 94, reinterpret_cast<LPARAM>(label));
                    require(types.back().first == label);
                    if (mode == SaveMode::Normal) {
                        SendMessageW(filter, CB_SHOWDROPDOWN, TRUE, 0);
                        COMBOBOXINFO info{sizeof(info)};
                        require(GetComboBoxInfo(filter, &info));
                        CaptureQAWindow(info.hwndList, (L"save-filter-list-" + std::to_wstring(locale.language)).c_str());
                        SendMessageW(filter, CB_SHOWDROPDOWN, FALSE, 0);
                    }
                    PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                }, [&] { require(!frame.Save(*document, mode)); });
                require(document->path.empty() && !document->Modified());
            }
            require(frame.Close(frame.tabs.GetActivePage()));
            qaArtifactDirectory = previousArtifacts;
        }
    }
    filedialogtest::Run([](HWND dialog){
        CheckDlgButton(dialog,IDC_NOUNICODEDETECTION,BST_CHECKED);
        CheckDlgButton(dialog,IDC_ENCODINGFROMFILEVARS,BST_CHECKED);
        PostMessageW(dialog,WM_COMMAND,IDOK,0);
    },[&]{ConfigureDefaultEncoding(frame);});
    require(frame.settings.ReadString(L"File Settings",L"SkipUnicodeDetection")==L"1");
    require(frame.settings.ReadString(L"File Settings",L"IgnoreEncodingTags")==L"1");
    filedialogtest::Run([](HWND dialog){
        CheckDlgButton(dialog,IDC_NOUNICODEDETECTION,BST_UNCHECKED);
        PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);
    },[&]{ConfigureDefaultEncoding(frame);});
    require(frame.settings.ReadString(L"File Settings",L"SkipUnicodeDetection")==L"1");
    frame.settings.WriteString(L"File Settings",L"SkipUnicodeDetection",L"0");
    frame.settings.WriteString(L"File Settings",L"IgnoreEncodingTags",L"0");
    auto previousEol=frame.settings.Get(IDM_LINEENDINGS_SETDEFAULT,SC_EOL_CRLF);
    filedialogtest::Run([](HWND dialog){
        SendDlgItemMessageW(dialog,IDC_EOLMODELIST,CB_SETCURSEL,SC_EOL_LF,0);
        CheckDlgButton(dialog,IDC_AUTOSTRIPBLANKS,BST_CHECKED);
        PostMessageW(dialog,WM_COMMAND,IDOK,0);
    },[&]{ConfigureDefaultLineEndings(frame);});
    require(frame.settings.Get(IDM_LINEENDINGS_SETDEFAULT)==SC_EOL_LF);
    require(frame.settings.ReadString(L"File Settings",L"StripTrailingBlanks")==L"1");
    filedialogtest::Run([](HWND dialog){SendDlgItemMessageW(dialog,IDC_EOLMODELIST,CB_SETCURSEL,SC_EOL_CR,0);PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{ConfigureDefaultLineEndings(frame);});
    require(frame.settings.Get(IDM_LINEENDINGS_SETDEFAULT)==SC_EOL_LF);
    frame.settings.Set(IDM_LINEENDINGS_SETDEFAULT,previousEol);
    frame.settings.WriteString(L"File Settings",L"StripTrailingBlanks",L"0");
    files::Encoding selected=files::Encoding::Ansi;
    filedialogtest::Run([](HWND dialog){
        HWND tree=GetDlgItem(dialog,IDC_ENCODINGLIST);
        std::function<HTREEITEM(HTREEITEM)> find=[&](HTREEITEM node)->HTREEITEM{for(;node;node=TreeView_GetNextSibling(tree,node)){TVITEMW item{};item.hItem=node;item.mask=TVIF_PARAM;TreeView_GetItem(tree,&item);if(item.lParam==static_cast<LPARAM>(files::Encoding::Utf16BE))return node;if(auto child=find(TreeView_GetChild(tree,node)))return child;}return nullptr;};
        auto selected=find(TreeView_GetRoot(tree));if(!selected)throw std::runtime_error("UTF16BE encoding leaf is missing.");TreeView_SelectItem(tree,selected);
        PostMessageW(dialog,WM_COMMAND,IDOK,0);
    },[&]{require(SelectFileEncoding(frame.m_hWnd,selected));});
    require(selected==files::Encoding::Utf16BE);
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!SelectFileEncoding(frame.m_hWnd,selected));});
    require(selected==files::Encoding::Utf16BE);
    auto oldCommand=frame.settings.ReadString(L"Run",L"Command");
    filedialogtest::Run([&](HWND dialog){
        BUTTON_IMAGELIST image{};
        require(SendDlgItemMessageW(dialog,IDC_SEARCHEXE,BCM_GETIMAGELIST,0,reinterpret_cast<LPARAM>(&image)) && image.himl && ImageList_GetImageCount(image.himl)==1);
        SetDlgItemTextW(dialog,IDC_COMMANDLINE,L"should-not-execute.exe");PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);
    },[&]{require(!RunFileDialog(frame));});
    require(frame.settings.ReadString(L"Run",L"Command")==oldCommand);
    filedialogtest::Run([&](HWND dialog){
        require(SendDlgItemMessageW(dialog,IDC_PAGESETUP_HEADER_LIST,CB_GETCOUNT,0,0)==4);
        require(SendDlgItemMessageW(dialog,IDC_PAGESETUP_FOOTER_LIST,CB_GETCOUNT,0,0)==2);
        SetDlgItemInt(dialog,IDC_PAGESETUP_ZOOMLEVEL,175,FALSE);
        SendDlgItemMessageW(dialog,IDC_PAGESETUP_HEADER_LIST,CB_SETCURSEL,3,0);
        PostMessageW(dialog,WM_COMMAND,IDOK,0);
    },[&]{require(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_PAGESETUP),frame.m_hWnd,filedialogtest::PrintTemplate,0)==IDOK);});
    require(CurrentPrintPreferences().zoom==175 && CurrentPrintPreferences().header==3);
    filedialogtest::Run([](HWND dialog){SetDlgItemInt(dialog,IDC_PAGESETUP_ZOOMLEVEL,999,FALSE);PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_PAGESETUP),frame.m_hWnd,filedialogtest::PrintTemplate,0)==IDCANCEL);});
    require(CurrentPrintPreferences().zoom==175);
    auto* conversion=frame.NewDocument();require(conversion!=nullptr);conversion->Load({"中文 😀 café"});
    auto conversionText=conversion->Text();
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDNO,0);},[&]{require(!SelectDocumentEncoding(frame,*conversion,files::Encoding::Ansi));});
    require(conversion->Text()==conversionText && conversion->encoding==files::Encoding::Utf8);
    auto ansiText=files::Decode(files::EncodeLossy({conversionText,files::Encoding::Ansi}),files::Encoding::Ansi).utf8;
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDYES,0);},[&]{require(SelectDocumentEncoding(frame,*conversion,files::Encoding::Ansi));});
    require(conversion->Text()==ansiText && conversion->encoding==files::Encoding::Ansi);
    if(ansiText!=conversionText){conversion->Send(SCI_UNDO);require(conversion->Text()==conversionText);}
    conversion->Load({conversionText});conversion->SetEncoding(files::FromCodePage(1252));std::string convertedOutput;
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!PrepareEncodingSave(frame,*conversion,convertedOutput));});
    require(conversion->Text()==conversionText);
    conversion->Send(SCI_SETREADONLY,TRUE);
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(!PrepareEncodingSave(frame,*conversion,convertedOutput));});
    require(conversion->Text()==conversionText&&conversion->Send(SCI_GETREADONLY));
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(PrepareEncodingSave(frame,*conversion,convertedOutput,true));});
    require(conversion->Text()==conversionText && files::Decode(convertedOutput,conversion->encoding).utf8!=conversionText&&conversion->Send(SCI_GETREADONLY));conversion->Send(SCI_SETREADONLY,FALSE);
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(PrepareEncodingSave(frame,*conversion,convertedOutput));});
    require(conversion->Text()==files::Decode(convertedOutput,conversion->encoding).utf8);conversion->Send(SCI_UNDO);require(conversion->Text()==conversionText);
    bool staleRejected = false;
    filedialogtest::Run([&](HWND dialog) {
        conversion->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        PostMessageW(dialog, WM_COMMAND, IDOK, 0);
    }, [&] {
        try { PrepareEncodingSave(frame, *conversion, convertedOutput); }
        catch (const std::runtime_error&) { staleRejected = true; }
    });
    require(staleRejected && conversion->Text() == conversionText + "!");
    conversion->Load({"text"});conversion->Send(SCI_CLEARALL);
    filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDNO,0);},[&]{require(!SelectDocumentEncoding(frame,*conversion,files::Encoding::Ansi));});
    require(conversion->encoding==files::Encoding::Utf8 && conversion->Text().empty());
    conversion->encodingDirty=false;conversion->Send(SCI_SETSAVEPOINT);require(frame.Close(frame.tabs.GetActivePage()));
    auto directory=std::filesystem::temp_directory_path()/(L"MultiPad4-filedialogs-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    auto oldFavorites=frame.settings.ReadString(L"Files",L"FavoritesDirectory");auto oldOpenWith=frame.settings.ReadString(L"Files",L"OpenWithDirectory");
    try {
        frame.settings.WriteString(L"Files",L"FavoritesDirectory",(directory/L"Favorites").wstring());
        frame.settings.WriteString(L"Files",L"OpenWithDirectory",(directory/L"OpenWith").wstring());
        frame.NewDocument();auto* document=frame.Active();document->path=directory/L"target.txt";document->Load({"target"});require(frame.Save(*document));
        for (const auto& [name, expected] : {std::pair{L"source", L"source.cpp"},
                                            std::pair{L"header.hpp", L"header.hpp"}}) {
            std::function<void(HWND)> saveAction = [&](HWND dialog) {
                HWND filter = nullptr;
                EnumChildWindows(dialog, [](HWND child, LPARAM parameter) -> BOOL {
                    wchar_t type[32]{}; GetClassNameW(child, type, _countof(type));
                    if (wcscmp(type, L"ComboBox") == 0 && SendMessageW(child, CB_GETCOUNT, 0, 0) == 95) {
                        *reinterpret_cast<HWND*>(parameter) = child; return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&filter));
                if (!filter) {
                    filedialogtest::action = saveAction;
                    return;
                }
                SendMessageW(filter, CB_SETCURSEL, 19, 0);
                SendMessageW(GetParent(filter), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(filter), CBN_SELCHANGE), reinterpret_cast<LPARAM>(filter));
                SendMessageW(GetParent(filter), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(filter), CBN_SELENDOK), reinterpret_cast<LPARAM>(filter));
                SendMessageW(dialog, CDM_SETCONTROLTEXT, edt1, reinterpret_cast<LPARAM>((directory / name).c_str()));
                PostMessageW(GetDlgItem(dialog, IDOK), BM_CLICK, 0, 0);
            };
            filedialogtest::Run(saveAction, [&] {
                const bool saved = frame.Save(*document, SaveMode::Copy);
                if (filedialogtest::failure) std::rethrow_exception(filedialogtest::failure);
                require(saved);
            });
            require(files::Read(directory / expected).utf8 == "target");
            require(document->path == directory / L"target.txt" && !document->Modified());
        }
        document->Load({"a\r\nb\nc\r"});
        require(document->loadMetrics.endings.linesCount[0] == 1 && document->loadMetrics.endings.linesCount[1] == 1 && document->loadMetrics.endings.linesCount[2] == 1);
        document->LoadStream(8, 0, [&](const files::ChunkConsumer& consume) {
            consume("a\r"); consume("\nb\nc\r"); return files::Encoding::Utf8;
        });
        require(document->loadMetrics.endings.linesCount[0] == 1 && document->loadMetrics.endings.linesCount[1] == 1 && document->loadMetrics.endings.linesCount[2] == 1);
        frame.settings.WriteString(L"File Settings",L"WarnInconsistentEOL",L"1");
        filedialogtest::Run([](HWND dialog){SendDlgItemMessageW(dialog,IDC_EOLMODELIST,CB_SETCURSEL,SC_EOL_LF,0);PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{InitializeFileDocument(frame,*document);});
        require(document->Text()=="a\nb\nc\n" && document->Send(SCI_GETEOLMODE)==SC_EOL_LF);
        document->Load({"a\r\nb\nc\r"});
        filedialogtest::Run([](HWND dialog){CheckDlgButton(dialog,IDC_WARNINCONSISTENTEOLS,BST_UNCHECKED);PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{InitializeFileDocument(frame,*document);});
        require(document->Text()=="a\r\nb\nc\r" && frame.settings.ReadString(L"File Settings",L"WarnInconsistentEOL")==L"0");
        document->Load({"single\n"}); document->Send(SCI_APPENDTEXT, 2, reinterpret_cast<LPARAM>("x\r"));
        frame.settings.WriteString(L"File Settings",L"WarnInconsistentEOL",L"1");
        filedialogtest::Run([&](HWND dialog) {
            wchar_t count[32]{}; GetDlgItemTextW(dialog, IDC_EOL_SUM_CR, count, 32); require(std::wstring(count) == L"1 line(s).");
            PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        }, [&] { InitializeFileDocument(frame, *document); });
        document->Load({"a\r\nb\nc\r"});
        document->Send(SCI_SETREADONLY,TRUE);frame.settings.WriteString(L"File Settings",L"WarnInconsistentEOL",L"1");
        filedialogtest::Run([&](HWND dialog){require(!IsWindowEnabled(GetDlgItem(dialog,IDOK)));SendDlgItemMessageW(dialog,IDC_EOLMODELIST,CB_SETCURSEL,SC_EOL_LF,0);PostMessageW(dialog,WM_COMMAND,IDOK,0);PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{InitializeFileDocument(frame,*document);});
        require(document->Text()=="a\r\nb\nc\r"&&document->Send(SCI_GETREADONLY));document->Send(SCI_SETREADONLY,FALSE);frame.settings.WriteString(L"File Settings",L"WarnInconsistentEOL",L"0");
        document->Load({"target"});require(frame.Save(*document));
        auto previousRecentCount=frame.settings.Get(IDM_FILE_RECENT,32);
        RecordOpenedFile(frame,document->path);
        filedialogtest::Run([&](HWND dialog){NMHDR notification{GetDlgItem(dialog,IDC_EMPTY_MRU),IDC_EMPTY_MRU,NM_CLICK};SendMessageW(dialog,WM_NOTIFY,IDC_EMPTY_MRU,reinterpret_cast<LPARAM>(&notification));require(ListView_GetItemCount(GetDlgItem(dialog,IDC_FILEMRU))==1);PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!SelectHistoryFile(frame,false));});
        require(frame.settings.ReadString(L"Recent Files",L"0")==document->path.wstring()&&frame.settings.ReadString(L"Recent Files",L"1").empty());
        filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!SelectHistoryFile(frame,false));});
        filedialogtest::Run([](HWND dialog){HWND list=GetDlgItem(dialog,IDC_FILEMRU);ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);SetDlgItemInt(dialog,IDC_MRU_COUNT_VALUE,100,FALSE);PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(SelectHistoryFile(frame,false));});
        fprintf(stderr,"Recent regression: active=%d maximum=%d remember=%d\n",frame.Active()==document,frame.settings.Get(IDM_FILE_RECENT),frame.settings.Get(IDM_VIEW_NOSAVERECENT));fflush(stderr);
        require(frame.Active()==document && frame.settings.Get(IDM_FILE_RECENT)==100);
        {
            const auto missing = directory / L"missing.txt";
            const auto locked = directory / L"locked.txt";
            const auto handle = CreateFileW(locked.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            require(handle != INVALID_HANDLE_VALUE);
            UniqueHandle lock(handle);
            const int pages = frame.tabs.GetPageCount();
            frame.settings.RecordRecentFile(missing, 100);
            frame.settings.RecordRecentFile(locked, 100);
            auto dismiss = [](HWND dialog) { PostMessageW(dialog, WM_COMMAND, IDOK, 0); };
            filedialogtest::Run(dismiss, [&] { require(!frame.Open(missing)); });
            require(frame.settings.ReadString(L"Recent Files", L"1") == missing.native());
            filedialogtest::Run(dismiss, [&] { require(ExecuteFileCommand(frame, IDM_RECENT_HISTORY_START)); });
            require(frame.settings.ReadString(L"Recent Files", L"0") == locked.native());
            filedialogtest::Run(dismiss, [&] { require(ExecuteFileCommand(frame, IDM_RECENT_HISTORY_START + 1)); });
            require(frame.settings.ReadString(L"Recent Files", L"0") == locked.native());
            require(frame.settings.ReadString(L"Recent Files", L"1") == document->path.native());
            require(frame.settings.ReadString(L"Recent Files", L"2").empty());
            lock.reset();
            require(std::filesystem::remove(locked));
            filedialogtest::Run([&](HWND dialog) {
                HWND list = GetDlgItem(dialog, IDC_FILEMRU);
                ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                filedialogtest::action = dismiss;
                PostMessageW(dialog, WM_COMMAND, IDOK, 0);
            }, [&] { require(!SelectHistoryFile(frame, false)); });
            require(frame.settings.ReadString(L"Recent Files", L"0") == document->path.native());
            require(frame.settings.ReadString(L"Recent Files", L"1").empty());
            require(frame.Active() == document && frame.tabs.GetPageCount() == pages);
        }
        frame.settings.Set(IDM_FILE_RECENT,previousRecentCount);
        filedialogtest::Run([](HWND dialog){SetDlgItemTextW(dialog,IDC_FAVORITESFILE,L"should-not-save");PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!AddFavoriteFile(frame));});
        require(!std::filesystem::exists(directory/L"Favorites"/L"should-not-save.lnk"));
        filedialogtest::Run([](HWND dialog){SetDlgItemTextW(dialog,IDC_FAVORITESFILE,L"Regression Favorite");PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(AddFavoriteFile(frame));});
        require(std::filesystem::exists(directory/L"Favorites"/L"Regression Favorite.lnk"));
        filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!SelectHistoryFile(frame,true));});
        filedialogtest::Run([](HWND dialog){PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);},[&]{require(!OpenWithFileDialog(frame));});
        auto count=frame.tabs.GetPageCount();
        filedialogtest::Run([](HWND dialog){HWND list=GetDlgItem(dialog,IDC_FAVORITESDIR);ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);PostMessageW(dialog,WM_COMMAND,IDOK,0);},[&]{require(SelectHistoryFile(frame,true));});
        require(frame.Active()==document && frame.tabs.GetPageCount()==count);
        require(frame.Close(frame.tabs.GetActivePage()));
        frame.settings.WriteString(L"Files",L"FavoritesDirectory",oldFavorites);frame.settings.WriteString(L"Files",L"OpenWithDirectory",oldOpenWith);
        std::filesystem::remove_all(directory);
    }catch(...){frame.settings.WriteString(L"Files",L"FavoritesDirectory",oldFavorites);frame.settings.WriteString(L"Files",L"OpenWithDirectory",oldOpenWith);std::error_code error;std::filesystem::remove_all(directory,error);throw;}
}
