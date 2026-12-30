#pragma once
#include "../src/win32/MainFrame.h"
#include "../src/win32/FrameCommands.h"
#include "../src/win32/CommandLine.h"
#include <source_location>
#include <stdexcept>
#include <fstream>
#include <chrono>
#include "SettingsPerformanceBaseline.h"
inline void RunSettingsProfileTests(const std::filesystem::path& root) {
    auto require=[](bool ok,std::source_location where=std::source_location::current()){if(!ok)throw std::runtime_error("Settings assertion at line "+std::to_string(where.line()));};
    std::filesystem::create_directories(root);
    const auto directory=root/(L"profile-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    require(std::filesystem::create_directory(directory));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{directory};
    {
        AppSettings memory;
        memory.Initialize(true);
        require(memory.ReadString(L"Test", L"Absent", L"42") == L"42");
        require(!memory.HasKey(L"test", L"absent") && !memory.TryReadRawString(L"Test", L"Absent"));
        require(!memory.HasSection(L"Test") && memory.ReadInt(L"Test", L"Absent", 7) == 7);
        require(memory.ReadString(L"Test", L"Value", L"default") == L"default");
        memory.WriteString(L"Test", L"Value", L"default");
        require(memory.HasSection(L"TEST") && memory.HasKey(L"test", L"value"));
        require(memory.TryReadRawString(L"Test", L"Value") == L"default");
        memory.DeleteKey(L"TEST", L"Value");
        require(!memory.HasSection(L"Test") && !memory.HasKey(L"Test", L"Value"));
        memory.WriteString(L"Test", L"Empty", L"");
        require(memory.HasSection(L"Test") && memory.HasKey(L"Test", L"Empty"));
        require(memory.TryReadRawString(L"Test", L"Empty") == L"");
        memory.DeleteSection(L"test");
        require(!memory.HasSection(L"Test") && !memory.TryReadRawString(L"Test", L"Empty"));
    }
        // INI keeps Unicode, booleans and independent caller sections across instances.
        AppSettings settings; settings.Initialize(true); settings.path = directory / L"Unicode.ini"; settings.persistent = true;
        settings.Set(IDM_VIEW_SHOWEOLS, 1); settings.WriteString(L"Font", L"Name", L"中文字体 😀");
        const std::wstring quotedCommand = L"\"C:\\中文路径\\program.exe\" \"quoted argument\"";
        const std::wstring multiline = L"  中文😀\r\nsecond line  ";
        settings.WriteString(L"Fixture", L"Command", quotedCommand); settings.WriteString(L"Fixture", L"Multiline", multiline);
        require(settings.Save());
        AppSettings restored; restored.Initialize(true); restored.path = settings.path; restored.persistent = true;
        require(restored.Get(IDM_VIEW_SHOWEOLS) == 1 && restored.ReadString(L"Font", L"Name") == L"中文字体 😀");
        require(restored.ReadString(L"Fixture", L"Command") == quotedCommand && restored.ReadString(L"Fixture", L"Multiline") == multiline);
        AppSettings disabled; disabled.Initialize(true); disabled.path = directory / L"Disabled.ini"; disabled.persistent = true;
        disabled.Set(IDM_VIEW_SHOWEOLS, 1); disabled.Set(IDM_VIEW_SAVESETTINGS, 0);
        require(disabled.SaveOption(IDM_VIEW_SAVESETTINGS));
        AppSettings disabledReload; disabledReload.Initialize(true); disabledReload.path = disabled.path; disabledReload.persistent = true;
        require(disabledReload.Get(IDM_VIEW_SAVESETTINGS, 1) == 0 && disabledReload.Get(IDM_VIEW_SHOWEOLS, 0) == 0);
        // Read caches must not overwrite keys updated by the independent style writer.
        require(restored.ReadString(L"Fixture",L"ReadOnly",L"default")==L"default");
        require(WritePrivateProfileStringW(L"Fixture",L"ReadOnly",L"external",restored.path.c_str())!=FALSE);
        const auto optionKey=L"Command"+std::to_wstring(IDM_VIEW_SHOWEOLS);
        require(WritePrivateProfileStringW(L"Options",optionKey.c_str(),L"0",restored.path.c_str())!=FALSE);
        require(restored.Save());
        AppSettings observed;observed.Initialize(true);observed.path=restored.path;observed.persistent=true;
        require(observed.ReadString(L"Fixture",L"ReadOnly")==L"external");require(observed.Get(IDM_VIEW_SHOWEOLS)==0);
        AppSettings retry;retry.Initialize(true);retry.persistent=true;
        {std::ofstream blocker(directory/L"blocker");blocker<<"x";}
        retry.path=directory/L"blocker"/L"settings.ini";retry.Set(998877,42);require(!retry.Save());
        retry.path=directory/L"retry.ini";require(retry.Save());
        AppSettings retryRead;retryRead.path=retry.path;require(retryRead.Get(998877)==42);
        require(observed.ReadString(L"Fixture",L"Missing",L"fallback")==L"fallback");
        observed.WriteString(L"Fixture",L"Empty",L"");
        observed.WriteString(L"Fixture",L"Long",std::wstring(20000,L'x'));
        require(observed.Get(999999,37)==37);require(observed.Save());
        AppSettings checked;checked.Initialize(true);checked.path=observed.path;checked.persistent=true;
        require(checked.ReadString(L"Fixture",L"Empty",L"nonempty").empty());
        require(checked.ReadString(L"Fixture",L"Long")==std::wstring(20000,L'x'));
        require(checked.Get(999999,0)==37);
        checked.RecordRecentFile(L"C:/one.txt",4096);checked.RecordRecentFile(L"C:/two.txt",4096);checked.RecordRecentFile(L"c:/ONE.txt",4096);
        require(checked.ReadString(L"Recent Files",L"0")==L"c:/ONE.txt" && checked.ReadString(L"Recent Files",L"1")==L"C:/two.txt");
        checked.WriteString(L"Recent Files",L"0",L"");checked.RecordRecentFile(L"C:/three.txt",32);
        require(checked.ReadString(L"Recent Files",L"1")==L"C:/two.txt");require(checked.Save());
        // Case-insensitivity, quotes/whitespace, comments, unknown sections, and ReadInt rules.
        {
            const auto compatPath = directory / L"compat.ini";
            const std::wstring iniText =
                L"; preamble comment\r\n"
                L"[SectionOne]\r\n"
                L"; inside comment\r\n"
                L"Quoted = \"  spaced  \"\r\n"
                L"Single = '  single  '\r\n"
                L"Trimmed =   plain value   \r\n"
                L"HexVal=0x10\r\n"
                L"LeadingZero=08\r\n"
                L"EmptyVal=\r\n"
                L"BadInt=abc\r\n"
                L"\r\n"
                L"[UnknownSection]\r\n"
                L"Untouched = \"keep verbatim\"\r\n";
            {
                HANDLE h = CreateFileW(compatPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                require(h != INVALID_HANDLE_VALUE);
                const WORD bom = 0xFEFF;
                DWORD written = 0;
                require(WriteFile(h, &bom, sizeof(bom), &written, nullptr) &&
                        WriteFile(h, iniText.data(), static_cast<DWORD>(iniText.size() * sizeof(wchar_t)), &written,
                                  nullptr));
                CloseHandle(h);
            }
            AppSettings compat;
            compat.Initialize(true);
            compat.path = compatPath;
            compat.persistent = true;
            require(compat.ReadRawString(L"sectionone", L"quoted") == L"  spaced  ");
            require(compat.ReadRawString(L"SECTIONONE", L"SINGLE") == L"  single  ");
            require(compat.ReadRawString(L"sectionone", L"trimmed") == L"plain value");
            require(compat.ReadInt(L"SECTIONONE", L"hexval", 0) == 16);
            require(compat.ReadInt(L"SECTIONONE", L"leadingzero", 0) == 8);
            require(compat.ReadInt(L"SECTIONONE", L"emptyval", 77) == 77);
            require(compat.ReadInt(L"SECTIONONE", L"badint", 77) == 0);
            require(compat.ReadInt(L"SECTIONONE", L"missingint", 77) == 77);
            compat.WriteString(L"SECTIONONE", L"ADDED", L"value");
            require(compat.Save());
            const auto saved = files::Read(compatPath);
            require(saved.encoding == files::Encoding::Utf16LE);
            require(saved.utf8.find("; preamble comment") != std::string::npos);
            require(saved.utf8.find("; inside comment") != std::string::npos);
            require(saved.utf8.find("Untouched = \"keep verbatim\"") != std::string::npos);
            // UTF-8 BOM and UTF-8 without BOM input should also load cleanly.
            const auto utf8Path = directory / L"utf8.ini";
            files::WriteAtomic(utf8Path, {"[Test]\r\nText=中文\r\n", files::Encoding::Utf8});
            AppSettings utf8Settings;
            utf8Settings.Initialize(true);
            utf8Settings.path = utf8Path;
            utf8Settings.persistent = true;
            require(utf8Settings.ReadString(L"test", L"text") == L"中文");
        }
        // Multi-instance concurrent merge, explicit deletions vs concurrent updates, and immediate SaveOption.
        {
            const auto mergePath = directory / L"merge.ini";
            {
                AppSettings seed;
                seed.Initialize(true);
                seed.path = mergePath;
                seed.persistent = true;
                seed.WriteString(L"Shared", L"KeyA", L"1");
                seed.WriteString(L"Shared", L"KeyB", L"2");
                seed.WriteString(L"Shared", L"DeleteMe", L"3");
                seed.WriteString(L"DropSection", L"X", L"1");
                seed.WriteString(L"KeepSection", L"Y", L"2");
                seed.WriteString(L"Tabs.Scheme.3", L"Stale", L"old");
                require(seed.Save());
            }
            AppSettings instA, instB;
            instA.Initialize(true);
            instA.path = mergePath;
            instA.persistent = true;
            instB.Initialize(true);
            instB.path = mergePath;
            instB.persistent = true;

            // Both instances read initial state.
            require(instA.ReadString(L"Shared", L"KeyA") == L"1");
            require(instB.ReadString(L"Shared", L"KeyB") == L"2");
            // instA queries missing option (default fallback) while instB explicitly sets it.
            require(instA.Get(998811, 7) == 7);
            instB.Set(998811, 42);
            instB.WriteString(L"Shared", L"KeyB", L"20");
            instB.WriteString(L"Shared", L"NewFromB", L"99");
            instB.WriteRawString(L"Tabs.Scheme.5", L"Override", L"1");
            instB.WriteRawString(L"Tabs.Scheme.3", L"ConcurrentKey", L"fromB");
            require(instB.Save());

            // instA modifies KeyA, deletes DeleteMe, deletes DropSection, deletes & recreates Tabs.Scheme.3.
            instA.WriteString(L"Shared", L"KeyA", L"10");
            instA.DeleteKey(L"Shared", L"DeleteMe");
            instA.DeleteSection(L"DropSection");
            instA.DeleteSection(L"Tabs.Scheme.3");
            instA.WriteRawString(L"Tabs.Scheme.3", L"Width", L"6");
            // Immediate SaveOption must persist only that option without flushing instA's other dirty state.
            instA.Set(IDM_VIEW_SHOWEOLS, 1);
            instA.Set(IDM_VIEW_REUSEWINDOW, 1);
            require(instA.SaveOption(IDM_VIEW_REUSEWINDOW));
            {
                AppSettings mid;
                mid.Initialize(true);
                mid.path = mergePath;
                mid.persistent = true;
                require(mid.Get(IDM_VIEW_REUSEWINDOW, 0) == 1);
                require(mid.Get(IDM_VIEW_SHOWEOLS, 0) == 0);
                require(mid.ReadString(L"Shared", L"KeyB") == L"20");
                require(mid.ReadString(L"Shared", L"KeyA") == L"1");
            }
            require(instA.Save());

            AppSettings verify;
            verify.Initialize(true);
            verify.path = mergePath;
            verify.persistent = true;
            require(verify.ReadString(L"Shared", L"KeyA") == L"10");
            require(verify.ReadString(L"Shared", L"KeyB") == L"20");
            require(verify.ReadString(L"Shared", L"NewFromB") == L"99");
            require(!verify.HasKey(L"Shared", L"DeleteMe"));
            require(!verify.HasSection(L"DropSection"));
            require(verify.ReadString(L"KeepSection", L"Y") == L"2");
            require(verify.ReadRawString(L"Tabs.Scheme.5", L"Override") == L"1");
            require(verify.ReadRawString(L"Tabs.Scheme.3", L"Width") == L"6");
            require(!verify.HasKey(L"Tabs.Scheme.3", L"Stale"));
            require(!verify.HasKey(L"Tabs.Scheme.3", L"ConcurrentKey"));
            require(verify.Get(998811, 0) == 42);
            require(verify.Get(IDM_VIEW_SHOWEOLS, 0) == 1);
        }
        // Write-failure atomicity (read-only & locked destination retain original bytes and leave no .tmp files).
        {
            const auto atomicDir = directory / L"atomic";
            std::filesystem::create_directories(atomicDir);
            const auto atomicPath = atomicDir / L"protected.ini";
            {
                AppSettings seed;
                seed.Initialize(true);
                seed.path = atomicPath;
                seed.persistent = true;
                seed.WriteString(L"Safe", L"Value", L"original");
                require(seed.Save());
            }
            const auto originalBytes = files::ReadWithEncoding(atomicPath, files::Encoding::Utf16LE).utf8;
            require(SetFileAttributesW(atomicPath.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
            AppSettings failRo;
            failRo.Initialize(true);
            failRo.path = atomicPath;
            failRo.persistent = true;
            failRo.WriteString(L"Safe", L"Value", L"corrupted");
            require(!failRo.Save());
            require(SetFileAttributesW(atomicPath.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);
            require(files::ReadWithEncoding(atomicPath, files::Encoding::Utf16LE).utf8 == originalBytes);
            for (const auto& entry : std::filesystem::directory_iterator(atomicDir))
                require(entry.path().filename() == L"protected.ini");

            HANDLE lock = CreateFileW(atomicPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            require(lock != INVALID_HANDLE_VALUE);
            AppSettings failLock;
            failLock.Initialize(true);
            failLock.path = atomicPath;
            failLock.persistent = true;
            failLock.WriteString(L"Safe", L"Value", L"overwritten");
            require(!failLock.Save());
            CloseHandle(lock);
            require(files::ReadWithEncoding(atomicPath, files::Encoding::Utf16LE).utf8 == originalBytes);
            for (const auto& entry : std::filesystem::directory_iterator(atomicDir))
                require(entry.path().filename() == L"protected.ini");
        }
        // Real multi-process concurrent INI merge stress test.
        {
            constexpr int mergeIterations = 100;
            const auto multiPath = directory / L"multiprocess.ini";
            {
                const std::wstring header = L"; shared header\r\n[Unknown]\r\nKeep=yes\r\n";
                HANDLE h = CreateFileW(multiPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                require(h != INVALID_HANDLE_VALUE);
                const WORD bom = 0xFEFF;
                DWORD written = 0;
                require(WriteFile(h, &bom, sizeof(bom), &written, nullptr) &&
                        WriteFile(h, header.data(), static_cast<DWORD>(header.size() * sizeof(wchar_t)), &written,
                                  nullptr));
                CloseHandle(h);
            }
            wchar_t selfExe[32768]{};
            const DWORD exeLen = GetModuleFileNameW(nullptr, selfExe, _countof(selfExe));
            require(exeLen > 0 && exeLen < _countof(selfExe));
            struct Workers {
                std::vector<HANDLE> handles;
                void Reap() {
                    for (HANDLE process : handles) {
                        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                            TerminateProcess(process, 5);
                            WaitForSingleObject(process, 30000);
                        }
                        CloseHandle(process);
                    }
                    handles.clear();
                }
                ~Workers() { Reap(); }
            } workers;
            workers.handles.reserve(4);
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            require(input != INVALID_HANDLE_VALUE);
            UniqueHandle inputOwner(input);
            for (int w = 0; w < 4; ++w) {
                std::wstring cmd = L"\"" + std::wstring(selfExe) + L"\" --ini-merge-worker \"" + multiPath.wstring() +
                                   L"\" " + std::to_wstring(w) + L" " + std::to_wstring(mergeIterations);
                STARTUPINFOW si{sizeof(si)};
                const auto logPath = directory / (L"worker-" + std::to_wstring(w) + L".log");
                HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                require(log != INVALID_HANDLE_VALUE);
                UniqueHandle logOwner(log);
                si.dwFlags = STARTF_USESTDHANDLES;
                si.hStdInput = input;
                si.hStdOutput = si.hStdError = log;
                PROCESS_INFORMATION pi{};
                require(CreateProcessW(selfExe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                       &si, &pi) != FALSE);
                CloseHandle(pi.hThread);
                workers.handles.push_back(pi.hProcess);
            }
            bool succeeded = true;
            for (HANDLE proc : workers.handles) {
                const DWORD waited = WaitForSingleObject(proc, 30000);
                DWORD code = 1;
                const bool exited = GetExitCodeProcess(proc, &code) != FALSE;
                if (waited != WAIT_OBJECT_0 || !exited || code != 0) {
                    fprintf(stderr, "INI merge child exit %lu (queried=%d, wait=%lu)\n", code, exited, waited);
                    succeeded = false;
                }
            }
            workers.Reap();
            if (!succeeded) {
                const auto evidence =
                    std::filesystem::path(selfExe).parent_path() / L"failed-settings-profiles" / directory.filename();
                fprintf(stderr, "Preserving INI failure profile outside runtime cleanup: %ls\n", evidence.c_str());
                std::error_code copyError;
                std::filesystem::create_directories(evidence.parent_path(), copyError);
                if (!copyError)
                    std::filesystem::copy(directory, evidence, std::filesystem::copy_options::recursive, copyError);
                fprintf(stderr, "INI failure profile copy result %d: %s\n", copyError.value(),
                        copyError.message().c_str());
                for (int w = 0; w < 4; ++w) {
                    std::ifstream log(directory / (L"worker-" + std::to_wstring(w) + L".log"));
                    std::string line;
                    while (std::getline(log, line))
                        fprintf(stderr, "%s\n", line.c_str());
                }
            }
            require(succeeded);
            AppSettings finalCheck;
            finalCheck.Initialize(true);
            finalCheck.path = multiPath;
            finalCheck.persistent = true;
            require(finalCheck.ReadRawString(L"Unknown", L"Keep") == L"yes");
            for (int w = 0; w < 4; ++w) {
                require(finalCheck.ReadString(L"Workers", (L"W" + std::to_wstring(w) + L".Key").c_str()) ==
                        L"val-" + std::to_wstring(mergeIterations - 1));
                require(!finalCheck.HasKey(L"Workers", (L"W" + std::to_wstring(w) + L".Temp").c_str()));
                require(finalCheck.Get(61000u + static_cast<UINT>(w), -1) == mergeIterations - 1);
            }
            const auto multiBytes = files::Read(multiPath);
            require(multiBytes.encoding == files::Encoding::Utf16LE);
            require(multiBytes.utf8.find("; shared header") != std::string::npos);
        }
        // SaveOption after a failed full Save reconciles pending option mutation without dropping unrelated edits.
        {
            const auto saveOptPath = directory / L"save-option-reconcile.ini";
            {
                AppSettings seed;
                seed.Initialize(true);
                seed.path = saveOptPath;
                seed.persistent = true;
                seed.Set(77001, 9);
                require(seed.Save());
            }
            AppSettings pendingInst;
            pendingInst.Initialize(true);
            pendingInst.path = saveOptPath;
            pendingInst.persistent = true;
            pendingInst.Set(77001, 1);
            pendingInst.Set(77002, 2);
            pendingInst.WriteString(L"General", L"KeepMe", L"val");
            require(SetFileAttributesW(saveOptPath.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
            require(!pendingInst.Save());
            require(SetFileAttributesW(saveOptPath.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);

            pendingInst.Set(77001, 0);
            require(pendingInst.SaveOption(77001));
            require(pendingInst.Get(77001, -1) == 0);
            {
                AppSettings afterImm;
                afterImm.Initialize(true);
                afterImm.path = saveOptPath;
                afterImm.persistent = true;
                require(afterImm.Get(77001, -1) == 0);
                require(afterImm.Get(77002, -1) == -1);
            }
            require(pendingInst.Save());
            AppSettings afterFull;
            afterFull.Initialize(true);
            afterFull.path = saveOptPath;
            afterFull.persistent = true;
            require(afterFull.Get(77001, -1) == 0);
            require(afterFull.Get(77002, -1) == 2);
            require(afterFull.ReadString(L"General", L"KeepMe") == L"val");
        }
        // Hard-linked INI write failures must abort cleanly rather than breaking links via ReplaceFileW.
        {
            const auto linkDir = directory / L"hardlink";
            std::filesystem::create_directories(linkDir);
            const auto linkA = linkDir / L"linkA.ini";
            const auto linkB = linkDir / L"linkB.ini";
            {
                AppSettings seed;
                seed.Initialize(true);
                seed.path = linkA;
                seed.persistent = true;
                seed.Set(77010, 1);
                require(seed.Save());
            }
            if (CreateHardLinkW(linkB.c_str(), linkA.c_str(), nullptr) != FALSE) {
                auto fileId = [&](const std::filesystem::path& p) {
                    HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                           OPEN_EXISTING, 0, nullptr);
                    require(h != INVALID_HANDLE_VALUE);
                    BY_HANDLE_FILE_INFORMATION info{};
                    require(GetFileInformationByHandle(h, &info) != FALSE);
                    CloseHandle(h);
                    return info;
                };
                const auto initialA = fileId(linkA);
                const auto initialB = fileId(linkB);
                require(initialA.nNumberOfLinks == 2 &&
                        initialA.dwVolumeSerialNumber == initialB.dwVolumeSerialNumber &&
                        initialA.nFileIndexHigh == initialB.nFileIndexHigh &&
                        initialA.nFileIndexLow == initialB.nFileIndexLow);

                // Reader opens with FILE_SHARE_READ | FILE_SHARE_DELETE: allows ReplaceFileW, blocks writable open.
                HANDLE reader = CreateFileW(linkA.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                require(reader != INVALID_HANDLE_VALUE);
                AppSettings writer;
                writer.Initialize(true);
                writer.path = linkA;
                writer.persistent = true;
                writer.Set(77010, 2);
                require(!writer.Save());
                CloseHandle(reader);

                const auto afterFailA = fileId(linkA);
                const auto afterFailB = fileId(linkB);
                require(afterFailA.nNumberOfLinks == 2 &&
                        afterFailA.nFileIndexHigh == afterFailB.nFileIndexHigh &&
                        afterFailA.nFileIndexLow == afterFailB.nFileIndexLow);
                {
                    AppSettings checkA, checkB;
                    checkA.Initialize(true);
                    checkA.path = linkA;
                    checkA.persistent = true;
                    checkB.Initialize(true);
                    checkB.path = linkB;
                    checkB.persistent = true;
                    require(checkA.Get(77010, -1) == 1 && checkB.Get(77010, -1) == 1);
                }

                // Once reader closes, retry succeeds in place and keeps both hard links synchronized.
                require(writer.Save());
                const auto afterOkA = fileId(linkA);
                const auto afterOkB = fileId(linkB);
                require(afterOkA.nNumberOfLinks == 2 &&
                        afterOkA.nFileIndexHigh == afterOkB.nFileIndexHigh &&
                        afterOkA.nFileIndexLow == afterOkB.nFileIndexLow);
                AppSettings checkA, checkB;
                checkA.Initialize(true);
                checkA.path = linkA;
                checkA.persistent = true;
                checkB.Initialize(true);
                checkB.path = linkB;
                checkB.persistent = true;
                require(checkA.Get(77010, -1) == 2 && checkB.Get(77010, -1) == 2);

                // Concurrent multi-process mutations targeting both hard-linked aliases must serialize cleanly.
                wchar_t selfExe[32768]{};
                const DWORD exeLen = GetModuleFileNameW(nullptr, selfExe, _countof(selfExe));
                require(exeLen > 0 && exeLen < _countof(selfExe));
                std::vector<HANDLE> linkWorkers;
                for (int w = 0; w < 4; ++w) {
                    const auto& targetLink = (w % 2 == 0) ? linkA : linkB;
                    std::wstring cmd = L"\"" + std::wstring(selfExe) + L"\" --ini-merge-worker \"" +
                                       targetLink.wstring() + L"\" " + std::to_wstring(w) + L" 15";
                    STARTUPINFOW si{sizeof(si)};
                    PROCESS_INFORMATION pi{};
                    require(CreateProcessW(selfExe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                           nullptr, &si, &pi) != FALSE);
                    CloseHandle(pi.hThread);
                    linkWorkers.push_back(pi.hProcess);
                }
                for (HANDLE proc : linkWorkers) {
                    require(WaitForSingleObject(proc, 30000) == WAIT_OBJECT_0);
                    DWORD code = 1;
                    require(GetExitCodeProcess(proc, &code) && code == 0);
                    CloseHandle(proc);
                }
                const auto afterConcurrentA = fileId(linkA);
                const auto afterConcurrentB = fileId(linkB);
                require(afterConcurrentA.nNumberOfLinks == 2 &&
                        afterConcurrentA.nFileIndexHigh == afterConcurrentB.nFileIndexHigh &&
                        afterConcurrentA.nFileIndexLow == afterConcurrentB.nFileIndexLow);
                AppSettings verifyLinkA, verifyLinkB;
                verifyLinkA.Initialize(true);
                verifyLinkA.path = linkA;
                verifyLinkA.persistent = true;
                verifyLinkB.Initialize(true);
                verifyLinkB.path = linkB;
                verifyLinkB.persistent = true;
                for (int w = 0; w < 4; ++w) {
                    const auto key = L"W" + std::to_wstring(w) + L".Key";
                    const auto tempKey = L"W" + std::to_wstring(w) + L".Temp";
                    require(verifyLinkA.ReadString(L"Workers", key.c_str()) == L"val-14");
                    require(verifyLinkB.ReadString(L"Workers", key.c_str()) == L"val-14");
                    require(!verifyLinkA.HasKey(L"Workers", tempKey.c_str()));
                    require(!verifyLinkB.HasKey(L"Workers", tempKey.c_str()));
                    require(verifyLinkA.Get(61000u + static_cast<UINT>(w), -1) == 14);
                    require(verifyLinkB.Get(61000u + static_cast<UINT>(w), -1) == 14);
                }
            }
        }
        // DeleteKey deletes every case-insensitive occurrence of a duplicate key within and across sections.
        {
            const auto dupPath = directory / L"duplicate-keys.ini";
            {
                const std::wstring content =
                    L"[S]\r\nK=first\r\nOther=stay\r\nk=second\r\nK=third\r\n[S]\r\nk=fourth\r\n";
                HANDLE h = CreateFileW(dupPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                require(h != INVALID_HANDLE_VALUE);
                const WORD bom = 0xFEFF;
                DWORD written = 0;
                require(WriteFile(h, &bom, sizeof(bom), &written, nullptr) &&
                        WriteFile(h, content.data(), static_cast<DWORD>(content.size() * sizeof(wchar_t)), &written,
                                  nullptr));
                CloseHandle(h);
            }
            AppSettings dupInst;
            dupInst.Initialize(true);
            dupInst.path = dupPath;
            dupInst.persistent = true;
            require(dupInst.ReadRawString(L"S", L"K") == L"first");
            dupInst.DeleteKey(L"S", L"k");
            require(!dupInst.HasKey(L"S", L"K"));
            require(dupInst.Save());

            AppSettings reload;
            reload.Initialize(true);
            reload.path = dupPath;
            reload.persistent = true;
            require(!reload.HasKey(L"S", L"K"));
            require(reload.ReadRawString(L"S", L"Other") == L"stay");
            const auto rawDup = files::Read(dupPath);
            require(rawDup.utf8.find("first") == std::string::npos);
            require(rawDup.utf8.find("second") == std::string::npos);
            require(rawDup.utf8.find("third") == std::string::npos);
            require(rawDup.utf8.find("fourth") == std::string::npos);
            require(rawDup.utf8.find("Other=stay") != std::string::npos);
        }
        if(GetEnvironmentVariableW(L"MULTIPAD4_SETTINGS_BENCHMARK",nullptr,0)){
        std::ofstream perf(directory/L"settings-pairs.csv");perf<<"case,mode,sample,milliseconds\n";
        for(int sample=0;sample<5;++sample){
            auto measure=[&](const char* name,const char* mode,auto action){auto begin=std::chrono::steady_clock::now();action();perf<<name<<','<<mode<<','<<sample<<','<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()<<'\n';};
            measure("nonpersistent-misses","before",[&]{settingsBaseline::AppSettings p;p.persistent=false;for(int i=0;i<512;++i)require(p.ReadString(L"x",std::to_wstring(i).c_str())==L"");});
            measure("nonpersistent-misses","after",[&]{AppSettings p;p.persistent=false;for(int i=0;i<512;++i)require(p.ReadString(L"x",std::to_wstring(i).c_str())==L"");});
            for(bool before:{true,false})measure("bulk-open-exit-4096",before?"before":"after",[&]{
                auto path=directory/(std::wstring(before?L"before":L"after")+std::to_wstring(sample)+L".ini");std::filesystem::remove(path);
                if(before){settingsBaseline::AppSettings p;p.path=path;for(int opened=0;opened<16;++opened){std::wstring name=L"C:/"+std::to_wstring(opened)+L".txt";std::vector<std::wstring> paths{name};for(int i=0;i<4096;++i){auto old=p.ReadString(L"Recent Files",std::to_wstring(i).c_str());if(!old.empty()&&old!=name)paths.push_back(old);}for(int i=0;i<4096;++i)p.WriteString(L"Recent Files",std::to_wstring(i).c_str(),i<static_cast<int>(paths.size())?paths[i]:L"");}require(p.Save());}
                else {AppSettings p;p.path=path;for(int opened=0;opened<16;++opened)p.RecordRecentFile(L"C:/"+std::to_wstring(opened)+L".txt",4096);require(p.Save());}
            });
        }
        perf.close();require(bool(perf));std::filesystem::copy_file(directory/L"settings-pairs.csv",std::filesystem::current_path()/L"settings-pairs.csv",std::filesystem::copy_options::overwrite_existing);
        }
}
inline void RunRuntimeFeatureTests(MainFrame& frame) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Runtime feature assertion at line " + std::to_string(where.line()));
    };
    auto directory = std::filesystem::temp_directory_path() / (L"MultiPad4-runtime-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    AppSettings original = frame.settings;
    frame.settings.path = directory / L"Settings.ini"; frame.settings.persistent = false;
    frame.KillTimer(1);
    struct RestoreTimer { MainFrame& frame; ~RestoreTimer() { frame.SetTimer(1, 1000); } } restoreTimer{frame};
    auto waitFor = [&](const auto& done) {
        const auto deadline = GetTickCount64() + 3000;
        while (!done()) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message); DispatchMessageW(&message);
            }
            if (done()) break;
            const auto now = GetTickCount64();
            require(now < deadline);
            MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(deadline - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    };
    try {
        RunSettingsProfileTests(directory);
        frame.settings.Set(IDM_VIEW_CHANGENOTIFY, 0);
        frame.settings.Set(60110, 4); // Old profiles could disable watching on every open.
        frame.NewDocument(); auto* first = frame.Active();
        first->Load({"first"}); require(frame.SaveTo(*first, directory / L"first.txt"));
        frame.NewDocument(); auto* second = frame.Active();
        second->Load({"second"}); require(frame.SaveTo(*second, directory / L"second.txt"));
        first->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        second->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("?"));
        frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 1);
        BackupDocuments(frame, true);
        require(!first->runtime.recoveryPath.empty() && !second->runtime.recoveryPath.empty());
        require(first->runtime.recoveryPath != second->runtime.recoveryPath);
        require(files::Read(first->runtime.recoveryPath).utf8 == "first!");
        require(files::Read(second->runtime.recoveryPath).utf8 == "second?");
        require(first->Modified() && second->Modified());
        require(files::Read(first->path).utf8 == "first" && files::Read(second->path).utf8 == "second");
        auto recovery = first->runtime.recoveryPath;
        require(frame.SaveTo(*first, first->path)); require(!std::filesystem::exists(recovery));
        require(!first->Modified() && second->Modified());
        // A background document watches its own path even when another is active.
        require(first->runtime.directoryWatch && second->runtime.directoryWatch);
        files::WriteAtomic(first->path, {"disk replacement"});
        waitFor([&] { return first->Text() == "disk replacement"; });
        require(first->Text() == "disk replacement" && !first->Modified() && second->Text() == "second?");
        // Old shortcuts can name a file before another process creates it.
        const auto futurePath = directory / L"future.txt";
        ApplyCommandLine(frame, ParseCommandLine(L"multipad4.exe /q /l0 \"" + futurePath.wstring() + L"\""));
        auto* future = frame.Active();
        require(future->path == futurePath && future->runtime.directoryWatch);
        files::WriteAtomic(futurePath, {"created externally"});
        waitFor([&] { return future->Text() == "created externally"; });
        require(frame.Close(frame.tabs.GetActivePage()));
        // Opening an existing file also enables automatic reload without configuration.
        const auto openedPath = directory / L"opened.txt";
        files::WriteAtomic(openedPath, {"before"});
        require(frame.Open(openedPath)); auto* opened = frame.Active();
        require(opened->runtime.directoryWatch != nullptr);
        // A replacement may preserve both the original byte count and timestamp.
        const auto replacement = directory / L"replacement.tmp";
        files::WriteAtomic(replacement, {"BEFORE"});
        files::SetTimes(replacement, files::GetTimes(openedPath));
        require(MoveFileExW(replacement.c_str(), openedPath.c_str(), MOVEFILE_REPLACE_EXISTING));
        waitFor([&] { return opened->Text() == "BEFORE"; });
        opened->Send(SCI_GOTOPOS, 3);
        files::WriteAtomic(openedPath, {"after external edit"});
        waitFor([&] { return opened->Text() == "after external edit"; });
        require(opened->Text() == "after external edit" && !opened->Modified());
        require(opened->Send(SCI_GETCURRENTPOS) == 3 && first->Text() == "disk replacement");
        // Changes received during modal operations wait until the operation ends.
        {
            FrameOperation operation(frame.runtime, frame);
            files::WriteAtomic(openedPath, {"deferred replacement"});
            waitFor([&] { return opened->runtime.externalCheckPending; });
            require(opened->Text() == "after external edit");
        }
        waitFor([&] { return opened->Text() == "deferred replacement"; });
        // A stale subscription token cannot target a reopened/reconfigured document.
        const auto staleToken = opened->runtime.directoryWatch->token;
        opened->runtime.directoryWatch.reset(); SnapshotDocument(*opened);
        require(opened->runtime.directoryWatch->token != staleToken);
        opened->runtime.externalCheckPending = false;
        frame.SendMessage(WM_FILE_CHANGE, opened->searchIdentity, staleToken);
        require(!opened->runtime.externalCheckPending);
        // Deleting then recreating a watched path keeps the directory subscription alive.
        std::filesystem::remove(openedPath);
        files::WriteAtomic(openedPath, {"recreated replacement"});
        waitFor([&] { return opened->Text() == "recreated replacement"; });
        // Retry a failed automatic reload on activation without another filesystem event.
        {
            FrameOperation operation(frame.runtime, frame);
            files::WriteAtomic(openedPath, {"retry after sharing denial"});
            waitFor([&] { return opened->runtime.externalCheckPending; });
        }
        HANDLE denied = CreateFileW(openedPath.c_str(), GENERIC_READ, FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(denied != INVALID_HANDLE_VALUE);
        static unsigned failureDialogs = 0; failureDialogs = 0;
        auto dismissFailure = SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
                wchar_t type[32]{}; GetClassNameW(window, type, _countof(type));
                if (!wcscmp(type, L"#32770")) {
                    if (!GetPropW(window, L"MultiPad4.CountedReloadFailure")) { SetPropW(window, L"MultiPad4.CountedReloadFailure", reinterpret_cast<HANDLE>(1)); ++failureDialogs; }
                    PostMessageW(window, WM_COMMAND, IDOK, 0);
                }
                return TRUE;
            }, 0);
        });
        CheckExternalChanges(frame);
        require(failureDialogs == 1);
        // Pump everything queued by the error dialog while the denial remains active.
        for (int turn = 0; turn < 3; ++turn) {
            MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
            frame.SendMessage(WM_ENABLE, TRUE);
            frame.SendMessage(WM_FILE_CHANGE, first->searchIdentity, first->runtime.directoryWatch->token);
        }
        require(failureDialogs == 1);
        KillTimer(nullptr, dismissFailure); CloseHandle(denied);
        require(opened->Text() == "recreated replacement" && opened->runtime.externalChangePending);
        require(frame.runtime.pendingExternalChecks.contains(opened->searchIdentity));
        require(!opened->runtime.externalCheckPending);
        CheckExternalChanges(frame);
        require(opened->Text() == "retry after sharing denial" && !opened->runtime.externalChangePending);
        // An outstanding read can be cancelled when its tab closes.
        files::WriteAtomic(openedPath, {"closing replacement"});
        require(frame.Close(frame.tabs.GetActivePage()));
        // A dirty document is never overwritten by automatic reload.
        first->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        files::WriteAtomic(first->path, {"next disk version"});
        // Render-mode tests have a visible owner, so explicitly decline the
        // real notification instead of relying on a hidden test window.
        auto timer = SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
                wchar_t title[128]{}; GetWindowTextW(window, title, _countof(title));
                if (wcscmp(title, L"File Change Notification") == 0) PostMessageW(window, WM_COMMAND, IDNO, 0);
                return TRUE;
            }, 0);
        });
        waitFor([&] { return first->runtime.observedSize == std::string("next disk version").size(); });
        KillTimer(nullptr, timer);
        require(first->Text() == "disk replacement!");
        // WM_QUERYENDSESSION may be followed by a cancelled shutdown. Declining
        // save during the query must never destroy the editor or clear dirty state.
        auto shutdownTimer = SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
                wchar_t type[32]{}, title[128]{}; GetClassNameW(window, type, _countof(type)); GetWindowTextW(window, title, _countof(title));
                if (!wcscmp(type, L"#32770") && !wcscmp(title, L"MultiPad4")) PostMessageW(window, WM_COMMAND, IDNO, 0);
                return TRUE;
            }, 0);
        });
        auto count = frame.documents.size();
        require(frame.SendMessage(WM_QUERYENDSESSION) == TRUE); KillTimer(nullptr, shutdownTimer);
        frame.SendMessage(WM_ENDSESSION, FALSE);
        require(frame.documents.size() == count && first->Modified() && second->Modified());
        // Full command options survive routing to a previously opened document.
        std::wstring query = second->path.wstring();
        COPYDATASTRUCT queryData{0x4D503451, static_cast<DWORD>((query.size() + 1) * sizeof(wchar_t)), query.data()};
        require(frame.SendMessage(WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&queryData)) == TRUE);
        auto payload = directory.wstring() + L"\n" + second->path.wstring() + L"\nmultipad4.exe /g 1,3 /ro ignored.txt";
        COPYDATASTRUCT routed{0x4D503452, static_cast<DWORD>((payload.size() + 1) * sizeof(wchar_t)), payload.data()};
        {
            FrameOperation operation(frame.runtime, frame);
            require(frame.SendMessage(WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&routed)) == TRUE);
            require(!frame.runtime.pendingCommands.empty());
        }
        frame.SendMessage(WM_APP + 0x104);
        require(frame.Active() == second && second->Send(SCI_GETCURRENTPOS) == 2 && second->Send(SCI_GETREADONLY));
        require(frame.documents.size() == count && frame.runtime.pendingCommands.empty());
        second->Send(SCI_SETREADONLY, FALSE);
        frame.SendMessage(WM_COMMAND, BME_EDIT_BOOKMARKTOGGLE);
        require(second->Send(SCI_MARKERGET, 0) & 1);
        frame.SendMessage(WM_COMMAND, BME_EDIT_BOOKMARKCLEAR);
        require(!(second->Send(SCI_MARKERGET, 0) & 1));
        for (auto* d : {second, first}) { d->Send(SCI_SETSAVEPOINT); d->encodingDirty = false; }
        require(frame.Close(frame.tabs.GetActivePage()));
        // first was inserted immediately before second and is now active.
        require(frame.Active() == first); require(frame.Close(frame.tabs.GetActivePage()));
        frame.settings = original;
        std::filesystem::remove_all(directory);
    } catch (...) {
        frame.settings = original;
        std::error_code error; std::filesystem::remove_all(directory, error); throw;
    }
}
