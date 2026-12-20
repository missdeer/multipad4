#pragma once
#include "MainFrame.h"
#include "AppSettings.h"
#include "StyleManager.h"
#include "AutoSave.h"
#include "QAArtifacts.h"
#include "FileReadBenchmark.h"
#include "MappedSearchTests.h"
#include "ParallelSearchBenchmark.h"
#include <fstream>
#include <memory>
#include <utility>
#include <cstdio>
#include <source_location>
#include <psapi.h>
#include <chrono>
inline void RunEndToEndReadBenchmark(MainFrame& frame, const std::filesystem::path& path) {
    struct Result { double totalMs; EditorDocument::LoadMetrics stages; LRESULT length, lines; };
    auto require = [](bool value) { if (!value) throw std::runtime_error("End-to-end read benchmark verification failed."); };
    const auto size = std::filesystem::file_size(path);
    require(size >= 128 && size <= static_cast<unsigned long long>(PTRDIFF_MAX));
    LRESULT expectedLines = -1;
    auto execute = [&](bool optimized) {
        // Each trial owns a fresh real MDI document. The previous multi-gigabyte
        // document has been closed before this timer starts.
        const auto start = std::chrono::steady_clock::now();
        auto* document = frame.NewDocument(); require(document != nullptr);
        document->path = path;
        if (optimized) document->LoadFile(path, {}, files::Encoding::Utf8);
        else document->LoadStream(static_cast<size_t>(size), SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE,
            [&](const files::ChunkConsumer& consume) {
                document->loadMetrics.fileRead = ReferenceCopiedRead(path, consume);
                return files::Encoding::Utf8;
            });
        document->Send(SCI_SETREADONLY, FALSE);
        frame.Refresh();
        RedrawWindow(frame, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        Result result{std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
            document->loadMetrics, document->Send(SCI_GETLENGTH), document->Send(SCI_GETLINECOUNT)};
        // Correctness checks and destruction are deliberately outside the timer.
        require(!document->FastView() && !document->Send(SCI_GETREADONLY) && !document->Modified());
        require(result.length == static_cast<LRESULT>(size));
        require(result.stages.fileRead.deliveredBytes == size && result.stages.fileRead.validationBytes == size);
        if (expectedLines < 0) expectedLines = result.lines;
        require(result.lines == expectedLines);
        require(document->Send(SCI_GETLINEENDPOSITION, result.lines - 1) == result.length);
        {
            files::MappedFile source(path);
            for (auto offset : {0ULL, size / 2, size - 128}) require(document->Range(static_cast<size_t>(offset), 128) == source.Read(offset, 128));
        }
        document->Send(SCI_GOTOPOS, result.length);
        require(document->Send(SCI_GETCURRENTPOS) == result.length);
        document->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        require(document->Modified() && document->Send(SCI_GETLENGTH) == result.length + 1);
        document->Send(SCI_UNDO); require(!document->Modified() && document->Send(SCI_GETLENGTH) == result.length);
        require(frame.Close(frame.tabs.GetActivePage()));
        return result;
    };
    frame.ShowWindow(SW_SHOWNORMAL); frame.UpdateWindow();
    std::vector<Result> runs[2];
    for (int run = -1; run < 5; ++run) for (int item = 0; item < 2; ++item) {
        const int variant = run >= 0 && run % 2 ? 1 - item : item;
        const auto result = execute(variant != 0);
        if (run >= 0) {
            runs[variant].push_back(result);
            const auto& timing = result.stages; const auto& file = timing.fileRead;
            printf("e2e,%s,%d,total=%.3f,read=%.3f,eol=%.3f,insert=%.3f,allocate=%.3f,configure=%.3f,sourceRead=%.3f,validate=%.3f,delivered=%llu,validated=%llu,length=%lld,lines=%lld\n",
                variant ? "optimized" : "reference", run, result.totalMs, timing.readDecode, timing.lineScan, timing.insertion,
                timing.allocation, timing.configure, file.copyOrReadMs, file.validationMs, file.deliveredBytes, file.validationBytes,
                static_cast<long long>(result.length), static_cast<long long>(result.lines));
            fflush(stdout);
        }
    }
    for (int variant = 0; variant < 2; ++variant) {
        auto values = runs[variant]; std::sort(values.begin(), values.end(), [](const auto& a, const auto& b) { return a.totalMs < b.totalMs; });
        const auto& median = values[2];
        printf("e2e summary,%s,median=%.3f,min=%.3f,max=%.3f,read=%.3f,eol=%.3f,insert=%.3f,length=%lld,lines=%lld\n",
            variant ? "optimized" : "reference", median.totalMs, values.front().totalMs, values.back().totalMs,
            median.stages.readDecode, median.stages.lineScan, median.stages.insertion,
            static_cast<long long>(median.length), static_cast<long long>(median.lines));
    }
}
inline void RunMappedEditingChecks(MainFrame& frame, EditorDocument& document, const std::filesystem::path& source, const std::filesystem::path& saved) {
    auto check = [](bool value, std::source_location where = std::source_location::current()) { if (!value) throw std::runtime_error("Mapped editor check failed at line " + std::to_string(where.line())); };
    check(document.FastView() && !document.Send(SCI_GETREADONLY));
    auto& view = *document.fastView;
    document.Send(SCI_SETREADONLY, TRUE);
    document.Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("blocked")); check(!document.Modified());
    document.Send(SCI_SETREADONLY, FALSE); check(!document.Send(SCI_GETREADONLY));
    const auto originalSize = view.Size();
    const auto initialRead = view.BytesRead();
    for (auto offset : {large::Position(0), originalSize / 2, originalSize}) {
        const auto before = view.Model().Statistics();
        const auto start = std::chrono::steady_clock::now();
        view.ShowSelection(offset, 0);
        document.Send(SCI_REPLACESEL, 3, reinterpret_cast<LPARAM>("XYZ"));
        check(document.Modified() && view.Size() == originalSize + 3);
        check(view.Model().Read(offset, 3) == "XYZ");
        check(view.Model().Statistics().addedBytes == before.addedBytes + 3);
        document.Send(SCI_UNDO); check(!document.Modified() && view.Size() == originalSize);
        document.Send(SCI_REDO); check(document.Modified() && view.Model().Read(offset, 3) == "XYZ");
        document.Send(SCI_UNDO); check(!document.Modified());
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        printf("mapped edit offset=%llu,seek+edit+undo+redo+undo=%.3f ms,readDelta=%llu,addedDelta=%llu\n", offset, elapsed, view.BytesRead() - before.sourceBytesRead, view.Model().Statistics().addedBytes - before.addedBytes);
    }
    check(view.BytesRead() - initialRead < 8 * 1024 * 1024);
    view.ShowSelection(0, 0); document.Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("changed\r\n"));
    check(document.Modified());
    view.Seek(originalSize / 2); view.Seek(0);
    check(document.Range(0, 9) == "changed\r\n");
    check(frame.SaveTo(document, saved, true)); check(document.Modified());
    {
        files::MappedFile bytes(saved); check(bytes.Size() == originalSize + 9);
        check(bytes.Read(0, 9) == "changed\r\n");
        for (auto offset : {large::Position(9), originalSize / 2, originalSize - 128})
            check(bytes.Read(offset, 128) == view.Model().Read(offset, 128));
    }
    auto pump = [&] {
        const auto deadline = GetTickCount64() + 10000;
        while (view.Busy() && GetTickCount64() < deadline) {
            MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
            if (view.Busy()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        }
        check(!view.Busy());
    };
    view.ShowSelection(0, 0); view.StartFind(L"last", false, true, false, false); pump();
    check(document.Range(static_cast<size_t>(document.Send(SCI_GETSELECTIONSTART)), 4) == "last");
    view.StartGoToLine(0); pump(); check(view.Caret() == 0);
    view.StartFind(L"LAST", false, false, true, true); pump();
    check(document.Range(static_cast<size_t>(document.Send(SCI_GETSELECTIONSTART)), 4) == "last");
    view.StartFind(L"needle-that-does-not-exist", false, true, false, false);
    document.Send(WM_KEYDOWN, VK_ESCAPE); check(!view.Busy());
    // Save over the original after creating a separate fixture: backing mapping
    // continues referencing the old version, including across undo after save.
    check(frame.SaveTo(document, source)); check(!document.Modified());
    document.Send(SCI_UNDO); check(document.Modified() && view.Size() == originalSize);
    document.Send(SCI_REDO); check(!document.Modified());
}
inline void RunMappedPerformance(MainFrame& frame, const std::filesystem::path& source) {
    auto check = [](bool value, std::source_location where = std::source_location::current()) { if (!value) throw std::runtime_error("Mapped performance check failed at line " + std::to_string(where.line())); };
    frame.ShowWindow(SW_SHOWNORMAL); frame.UpdateWindow();
    auto elapsed = [](auto start) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    for (int run = -1; run < 5; ++run) {
        auto start = std::chrono::steady_clock::now(); check(frame.Open(source));
        frame.MDIMaximize(frame.tabs.GetPageHWND(frame.tabs.GetActivePage())); frame.UpdateLayout();
        RedrawWindow(frame, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        auto opening = elapsed(start); auto* document = frame.Active(); check(document && document->FastView());
        auto& view = *document->fastView; const auto size = view.Size();
        auto opened = view.Model().Statistics(); check(opened.sourceBytesRead < 512 * 1024 && opened.indexedBlocks == 0);
        PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory); GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        if (run >= 0) printf("mapped-open,%d,bytes=%llu,openPaint=%.3f,read=%llu,indexBlocks=%llu,privateKiB=%zu,workingKiB=%zu\n", run, size, opening, opened.sourceBytesRead, opened.indexedBlocks, memory.PrivateUsage / 1024, memory.WorkingSetSize / 1024);
        for (auto position : {large::Position(0), size / 2, size}) {
            auto before = view.Model().Statistics(); start = std::chrono::steady_clock::now(); view.ShowSelection(position, 0); auto seek = elapsed(start);
            start = std::chrono::steady_clock::now(); document->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("X")); auto edit = elapsed(start);
            check(document->Modified() && view.Size() == size + 1 && view.Model().Read(position, 1) == "X");
            start = std::chrono::steady_clock::now(); document->Send(SCI_UNDO); auto undo = elapsed(start);
            check(!document->Modified() && view.Size() == size);
            start = std::chrono::steady_clock::now(); document->Send(SCI_REDO); auto redo = elapsed(start);
            check(document->Modified()); document->Send(SCI_UNDO); check(!document->Modified());
            auto after = view.Model().Statistics(); check(after.addedBytes == before.addedBytes + 1 && after.sourceBytesRead - before.sourceBytesRead < 2 * 1024 * 1024 && after.indexedBlocks == before.indexedBlocks);
            if (run >= 0) printf("mapped-edit,%d,offset=%llu,seek=%.3f,edit=%.3f,undo=%.3f,redo=%.3f,sourceRead=%llu,added=%llu,nodes=%llu\n", run, position, seek, edit, undo, redo, after.sourceBytesRead - before.sourceBytesRead, after.addedBytes - before.addedBytes, after.allocatedNodes - before.allocatedNodes);
        }
        if (run == 0) {
            start = std::chrono::steady_clock::now(); auto lines = large::Document::LineCount(view.Model().Capture()); auto indexTime = elapsed(start); auto before = view.Model().Statistics();
            view.ShowSelection(0, 0); document->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("a"));
            start = std::chrono::steady_clock::now(); auto editedLines = large::Document::LineCount(view.Model().Capture()); auto update = elapsed(start);
            check(editedLines == lines); const auto after = view.Model().Statistics();
            check(after.indexedBlocks - before.indexedBlocks <= 2);
            printf("mapped-index,lines=%llu,explicitFullIndex=%.3f,afterEditQuery=%.3f,newBlocks=%llu,sourceReadAfterEdit=%llu\n", lines, indexTime, update, after.indexedBlocks - before.indexedBlocks, after.sourceBytesRead - before.sourceBytesRead);
            document->Send(SCI_UNDO); check(!document->Modified());
        }
        if (run == 0) {
            wchar_t destination[32768]{};
            if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_SAVE_TO", destination, 32768)) {
                view.ShowSelection(0, 0); document->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("!"));
                start = std::chrono::steady_clock::now(); check(frame.SaveTo(*document, destination, true)); auto save = elapsed(start);
                check(document->Modified());
                files::MappedFile output(destination);
                check(output.Size() == size + 1);
                for (large::Position offset = 0; offset < output.Size();) {
                    auto bytes = output.Read(offset, static_cast<size_t>((std::min)(output.Size() - offset, 16ULL * 1024 * 1024)));
                    check(view.Model().Read(offset, bytes.size()) == bytes); offset += bytes.size();
                }
                printf("mapped-save,bytes=%llu,saveCopy=%.3f,fullByteComparison=passed\n", output.Size(), save);
                document->Send(SCI_UNDO); check(!document->Modified());
            }
        }
        if (run == 1) {
            wchar_t capture[32768]{};
            if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_QA", capture, 32768)) { qaArtifactDirectory = capture; view.Seek(0); frame.Refresh(); CaptureQAWindow(frame, L"mapped-editor"); }
        }
        check(frame.Close(frame.tabs.GetActivePage())); fflush(stdout);
    }
}
inline void RunLargeFileTests(MainFrame& frame) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) { if (!ok) throw std::runtime_error("Large file integration check failed at line " + std::to_string(where.line())); };
    wchar_t benchmarkPath[32768]{};
    if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_SOURCE", benchmarkPath, 32768)) {
        wchar_t parallelSearch[8]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_PARALLEL_SEARCH", parallelSearch, 8)) { RunParallelSearchBenchmark(frame, benchmarkPath); return; }
        wchar_t searchBenchmark[8]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_SEARCH", searchBenchmark, 8)) { RunMappedSearchPerformance(frame, benchmarkPath); return; }
        wchar_t mapped[8]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_MAPPED", mapped, 8)) { RunMappedPerformance(frame, benchmarkPath); return; }
        wchar_t paired[8]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_E2E", paired, 8)) { RunEndToEndReadBenchmark(frame, benchmarkPath); return; }
        frame.ShowWindow(SW_SHOWNORMAL); frame.UpdateWindow();
        auto start = std::chrono::steady_clock::now(); require(frame.Open(benchmarkPath));
        RedrawWindow(frame, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        auto* document = frame.Active();
        require(document && document->FastView());
        auto& view = *document->fastView;
        const auto readAtOpen = view.BytesRead();
        require(readAtOpen < 512 * 1024 && document->Send(SCI_GETLENGTH) <= 512 * 1024);
        require(view.Size() == std::filesystem::file_size(benchmarkPath));
        PROCESS_MEMORY_COUNTERS memory{sizeof(memory)}; GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
        fprintf(stdout, "%llu bytes: Open plus first paint %.3f ms; source bytes requested %llu; peak working set %zu MiB.\n", view.Size(), elapsed, readAtOpen, memory.PeakWorkingSetSize / (1024 * 1024));
        for (auto offset : {view.Size() / 4, view.Size() / 2, view.Size() - 1, view.Size()}) {
            view.Seek(offset, offset == view.Size());
            require(view.Begin() <= offset && view.End() <= view.Size() && view.End() > view.Begin());
            require(document->Send(SCI_GETLENGTH) <= 512 * 1024);
        }
        require(view.End() == view.Size());
        require(document->Send(SCI_GETCURRENTPOS) == document->Send(SCI_GETLENGTH));
        require(view.BytesRead() < 2 * 1024 * 1024);
        fprintf(stdout, "Quarter/middle/end navigation passed; total bytes read %llu.\n", view.BytesRead());
        wchar_t captureDirectory[32768]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_QA", captureDirectory, 32768)) {
            qaArtifactDirectory = captureDirectory;
            frame.ShowWindow(SW_SHOWNORMAL); frame.UpdateWindow(); frame.Refresh();
            CaptureQAWindow(frame, L"large-file");
        }
        wchar_t profile[8]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_PROFILE", profile, 8)) {
            view.LoadForEditing();
            const auto& timing = document->loadMetrics;
            const auto& detail = timing.fileRead;
            fprintf(stdout, "File detail: total %.3f ms, mapping %.3f ms, read/copy %.3f ms, validation %.3f ms, decode %.3f ms, callbacks %.3f ms, page faults %lu, source %llu, validated %llu, decoded %llu.\n", detail.totalMs, detail.mappingMs, detail.copyOrReadMs, detail.validationMs, detail.decodeMs, detail.callbackMs, detail.pageFaults, detail.sourceBytes, detail.validationBytes, detail.decodedBytes);
            fprintf(stdout, "Full load: allocation %.3f ms, read/validate/decode %.3f ms, EOL/line reserve %.3f ms, Scintilla insertion %.3f ms, configure %.3f ms.\n", timing.allocation, timing.readDecode, timing.lineScan, timing.insertion, timing.configure);
        }
        require(frame.Close(frame.tabs.GetActivePage())); return;
    }
    auto directory = std::filesystem::temp_directory_path() / (L"MultiPad4-large-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    try {
        RunMappedSearchTests(frame, directory);
        auto source = directory / L"large.cpp", copy = directory / L"copy.txt";
        size_t mib = 320;
        wchar_t configured[32]{};
        if (GetEnvironmentVariableW(L"MULTIPAD4_LARGE_TEST_MIB", configured, 32)) mib = (std::max)(mib, static_cast<size_t>(_wtoi64(configured)));
        const std::string line = std::string(4092, 'a') + "\r\n";
        const size_t repeats = (mib * 1024 * 1024) / line.size();
        { std::ofstream out(source, std::ios::binary); for (size_t i = 0; i < repeats; ++i) out.write(line.data(), line.size()); out << "last"; require(bool(out)); }
        const auto start = GetTickCount64();
        require(frame.Open(source));
        auto* document = frame.Active();
        const auto elapsed = GetTickCount64() - start;
        require(document && document->FastView());
        require(document->fastView->Size() == repeats * line.size() + 4);
        require(document->fastView->BytesRead() < 512 * 1024);
        require(!document->Send(SCI_GETREADONLY) && !document->Modified());
        require(document->Send(SCI_STYLEGETFORE, 0) == document->Send(SCI_STYLEGETFORE, STYLE_DEFAULT));
        require(frame.State(ID_SAVE).enabled && frame.State(ID_FIND).enabled && frame.State(ID_LOAD_FOR_EDITING).enabled);
        document->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!")); require(document->Modified());
        document->Send(SCI_UNDO); require(!document->Modified());
        RunMappedEditingChecks(frame, *document, source, directory / L"edited-copy.txt");
        document->Send(SCI_UNDO); // Restore original content after the save-point test.
        require(document->Modified());
        document->fastView->Save(source, false); require(!document->Modified());
        require(frame.SaveTo(*document, copy, true));
        require(std::filesystem::file_size(copy) == std::filesystem::file_size(source));
        {
            files::MappedFile original(source); unsigned long long position = 0;
            files::ReadChunks(copy, [&](std::string_view bytes) { require(original.Read(position, bytes.size()) == bytes); position += bytes.size(); });
            require(position == original.Size());
        }
        auto firstPageEnd = document->fastView->End();
        document->Send(SCI_SETFIRSTVISIBLELINE, document->Send(SCI_GETLINECOUNT) - document->Send(SCI_LINESONSCREEN));
        SendMessageW(document->hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
        require(document->fastView->Begin() == firstPageEnd);
        SendMessageW(document->ViewWindow(), WM_VSCROLL, SB_TOP, 0); require(document->fastView->Begin() == 0);
        for (int page = 0; page < 3; ++page) {
            auto previousEnd = document->fastView->End(); document->fastView->Seek(previousEnd);
            require(document->fastView->Begin() == previousEnd && document->fastView->End() > previousEnd);
        }
        SendMessageW(document->ViewWindow(), WM_VSCROLL, SB_BOTTOM, 0);
        require(document->Range(static_cast<size_t>(document->Send(SCI_GETLENGTH)) - 4, 4) == "last");
        require(frame.Reload(*document) && document->FastView());
        {
            auto broken = directory / L"bad-preview.txt";
            { std::ofstream out(broken, std::ios::binary); out << "\xEF\xBB\xBF\xFF"; }
            RECT before{}, after{}; GetClientRect(document->hwnd, &before);
            auto viewWindow = document->ViewWindow(); auto text = document->Range(0, 64); bool rejected = false;
            try { document->OpenFastFile(broken, {}, files::Encoding::Utf8Bom); } catch (const files::InvalidByteSequence&) { rejected = true; }
            GetClientRect(document->hwnd, &after);
            require(rejected && document->ViewWindow() == viewWindow && document->Range(0, 64) == text);
            require(EqualRect(&before, &after));
            // A lead byte at the actual end of a GB18030 file must still fail strict decoding.
            files::WriteAtomicChunks(broken,
                                     [](const auto& write)
                                     {
                                         write("text\x81");
                                     });
            rejected = false;
            try
            {
                document->OpenFastFile(broken, {}, files::FromCodePage(files::CodePageGb18030));
            }
            catch (const files::InvalidByteSequence&)
            {
                rejected = true;
            }
            require(rejected && document->ViewWindow() == viewWindow && document->Range(0, 64) == text);
        }
        document->fastView->LoadForEditing();
        require(!document->FastView() && !document->Send(SCI_GETREADONLY));
        require((document->Send(SCI_GETDOCUMENTOPTIONS) & (SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE)) == (SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE));
        require(document->Send(SCI_GETLENGTH) == static_cast<LRESULT>(repeats * line.size() + 4));
        require(document->Send(SCI_GETLINECOUNT) == static_cast<LRESULT>(repeats + 1));
        require(document->Send(SCI_GETEOLMODE) == SC_EOL_CRLF && document->Send(SCI_GETWRAPMODE) == SC_WRAP_NONE);
        auto last = document->Send(SCI_POSITIONFROMLINE, repeats);
        require(last == static_cast<LRESULT>(repeats * line.size()));
        document->Send(SCI_GOTOPOS, last); require(document->Range(last, 4) == "last");
        require(document->Send(SCI_GETLINEENDPOSITION, repeats) == document->Send(SCI_GETLENGTH));
        require(frame.SaveTo(*document, copy, true));
        size_t offset = 0;
        files::ReadChunks(copy, [&](std::string_view bytes) {
            require(document->Range(offset, bytes.size()) == bytes); offset += bytes.size();
        });
        require(offset == repeats * line.size() + 4);
        document->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        require(document->Modified() && !SaveDocumentRecovery(frame, *document, true));
        auto previousLength = document->Send(SCI_GETLENGTH);
        { std::ofstream out(directory / L"bad.txt", std::ios::binary); out << "\xEF\xBB\xBF\xFF"; }
        bool failed = false;
        try { document->LoadFile(directory / L"bad.txt"); } catch (const std::exception&) { failed = true; }
        require(failed && document->Send(SCI_GETLENGTH) == previousLength);
        auto* other = frame.NewDocument(); require(other && !other->LargeFile());
        other->Load({"small\nfile"}); require(!other->LargeFile() && other->Text() == "small\nfile");
        for (auto encoding : {files::Encoding::Utf8Bom, files::Encoding::Utf16LE, files::Encoding::Utf16BE}) {
            const auto expected = std::string(16 * 1024 * 1024 - 1, 'x') + "\xF0\x9F\x98\x80\xEF\xBB\xBF\nend";
            other->Load({expected, encoding}); other->SaveStreaming(directory / L"unicode.txt");
            auto saved = files::Read(directory / L"unicode.txt");
            require(saved.encoding == encoding && saved.utf8 == expected);
            EditorDocument preview; preview.path = directory / L"unicode.txt"; require(preview.Create(frame.tabs));
            preview.OpenFastFile(preview.path, {}, encoding);
            require(preview.FastView() && preview.fastView->BytesRead() < 512 * 1024);
            preview.fastView->ShowSelection(0, 0);
            preview.Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("\xE4\xB8\xAD"));
            require(preview.Modified());
            preview.fastView->Save(directory / L"unicode-edited.txt", true);
            require(files::Read(directory / L"unicode-edited.txt").utf8 == "\xE4\xB8\xAD" + expected);
            preview.Send(SCI_UNDO); require(!preview.Modified());
            preview.fastView->Seek(preview.fastView->Size(), true);
            require(preview.Range(static_cast<size_t>(preview.Send(SCI_GETLENGTH)) - 3, 3) == "end");
            preview.fastView->LoadForEditing(); require(!preview.FastView() && preview.Text() == expected);
        }
        {
            const auto binary = directory / L"binary.bin";
            const auto bytes = "\xEF\xBB\xBF" + std::string(8192, 'x') + std::string("\x00\xFF", 2);
            files::WriteAtomicChunks(binary, [&](const auto& write) { write(bytes); });
            EditorDocument preview; preview.path = binary; require(preview.Create(frame.tabs));
            preview.OpenFastFile(binary, {});
            require(preview.FastView() && preview.encoding == files::Latin1);
            preview.fastView->LoadForEditing();
            require(files::Encode({preview.Text(), preview.encoding}) == bytes);
        }
        if (IsValidCodePage(932)) {
            const auto path = directory / L"shift-jis.txt";
            const auto encoding = files::FromCodePage(932);
            const files::ReadOptions options{false, false, encoding};
            for (size_t prefix : {4091, 4095}) {
                const auto expected = std::string(prefix, 'x') + "も\n";
                files::WriteAtomic(path, {expected, encoding});
                std::filesystem::resize_file(path, 8192);
                EditorDocument preview; preview.path = path; require(preview.Create(frame.tabs));
                preview.OpenFastFile(path, options);
                require(preview.encoding == encoding && preview.Range(0, expected.size()) == expected);
            }
        }
        // A late invalid sequence must not replace the fast viewport on upgrade.
        {
            auto broken = directory / L"late-invalid.txt";
            { std::ofstream out(broken, std::ios::binary); out << std::string(1024 * 1024, 'x') << "\xFF"; }
            EditorDocument preview; preview.path = broken; require(preview.Create(frame.tabs));
            preview.OpenFastFile(broken, {}, files::Encoding::Utf8);
            auto before = preview.Range(0, 64); bool rejected = false;
            try { preview.fastView->LoadForEditing(); } catch (const std::exception&) { rejected = true; }
            require(rejected && preview.FastView() && !preview.Send(SCI_GETREADONLY) && preview.Range(0, 64) == before);
        }
        // Transactional ILoader load/rollback & FastFileView Seek reuse/failure-injection checks.
        {
            struct HookCleanup {
                FastFileView::SeekStrategy savedStrategy = FastFileView::SeekTestHooks::strategy;
                ~HookCleanup() {
                    EditorDocument::LoadTestHooks::ResetFaults();
                    FastFileView::SeekTestHooks::ResetFaults();
                    FastFileView::SeekTestHooks::strategy = savedStrategy;
                }
            } hookCleanup;

            auto* doc = frame.NewDocument(); require(doc != nullptr);
            doc->path = directory / L"transactional.cpp";
            doc->Load({"alpha\n"});
            doc->Send(SCI_SETSEL, 6, 6);
            doc->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("beta\n"));
            doc->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("gamma\n"));
            doc->Send(SCI_SETSEL, 2, 5);
            doc->Send(SCI_SETTABWIDTH, 2);
            doc->Send(SCI_SETINDENT, 2);
            doc->Send(SCI_SETUSETABS, TRUE);
            const auto oldDoc = doc->Send(SCI_GETDOCPOINTER);
            const auto oldRevision = doc->style.revision;
            const auto oldLanguage = doc->language;
            const auto oldScheme = doc->style.resolvedScheme;
            const auto oldMetrics = doc->loadMetrics;
            require(doc->Modified() && doc->Send(SCI_CANUNDO) != 0);

            auto assertOldPreserved = [&] {
                require(doc->Send(SCI_GETDOCPOINTER) == oldDoc);
                require(doc->Text() == "alpha\nbeta\ngamma\n");
                require(doc->Modified() && doc->Send(SCI_CANUNDO) != 0);
                require(doc->Send(SCI_GETANCHOR) == 2 && doc->Send(SCI_GETCURRENTPOS) == 5);
                require(doc->style.revision == oldRevision);
                require(doc->language == oldLanguage && doc->style.resolvedScheme == oldScheme);
                require(doc->loadMetrics.document == oldMetrics.document && doc->loadMetrics.revision == oldMetrics.revision);
            };

            EditorDocument::LoadTestHooks::ResetCounters();
            for (int status : {SC_STATUS_BADALLOC, SC_STATUS_FAILURE}) {
                EditorDocument::LoadTestHooks::failAddDataOnChunk = 2;
                EditorDocument::LoadTestHooks::failAddDataStatus = status;
                bool threw = false;
                try {
                    doc->LoadStream(128, 0, [&](const files::ChunkConsumer& consume) {
                        consume("chunk1\n");
                        consume("chunk2\n");
                        consume("chunk3\n");
                        return files::Encoding::Utf8;
                    });
                } catch (const std::exception&) { threw = true; }
                require(threw);
                assertOldPreserved();
            }

            {
                EditorDocument::LoadTestHooks::failConvertToDocument = true;
                bool threw = false;
                try { doc->Load({"new content"}); } catch (const std::exception&) { threw = true; }
                require(threw);
                assertOldPreserved();
            }

            {
                EditorDocument::LoadTestHooks::corruptLoadedLength = true;
                bool threw = false;
                try { doc->Load({"new content"}); } catch (const std::exception&) { threw = true; }
                require(threw);
                assertOldPreserved();
            }

            {
                EditorDocument::LoadTestHooks::failConfigureLexer = true;
                bool threw = false;
                try { doc->Load({"int x = 1;\n"}, SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE); }
                catch (const std::exception&) { threw = true; }
                require(threw);
                assertOldPreserved();
                require(!doc->LargeFile());
            }

            // Verify undo/redo history on the retained old document remained completely intact.
            doc->Send(SCI_UNDO);
            require(doc->Text() == "alpha\nbeta\n");
            doc->Send(SCI_REDO);
            require(doc->Text() == "alpha\nbeta\ngamma\n");
            require(EditorDocument::LoadTestHooks::stagingWindowCreations == 0);

            // Verify successful transactional LoadFile preserves options, encoding, EOL stats, read-only, lexer, and metrics.
            const auto lfFile = directory / L"loaded-lf.cpp";
            files::WriteAtomic(lfFile, {"line1\nline2\nline3\n", files::Encoding::Utf8Bom});
            doc->Send(SCI_SETREADONLY, TRUE);
            EditorDocument::LoadTestHooks::ResetCounters();
            doc->path = lfFile;
            doc->LoadFile(lfFile, {}, files::Encoding::Utf8Bom);
            require(EditorDocument::LoadTestHooks::stagingWindowCreations == 0);
            require(EditorDocument::LoadTestHooks::loaderCreations == 1);
            require(doc->LargeFile() && doc->Send(SCI_GETREADONLY) == 1);
            require(doc->encoding == files::Encoding::Utf8Bom && doc->Send(SCI_GETEOLMODE) == SC_EOL_LF);
            require(doc->Send(SCI_GETTABWIDTH) == 2 && doc->Send(SCI_GETINDENT) == 2 && doc->Send(SCI_GETUSETABS) == 1);
            require(doc->loadMetrics.endings.linesCount[SC_EOL_LF] == 3);
            require(doc->loadMetrics.revision == doc->style.revision && doc->loadMetrics.document == doc->Send(SCI_GETDOCPOINTER));
            require(doc->Text() == "line1\nline2\nline3\n");
            doc->Send(SCI_SETREADONLY, FALSE);
            doc->Send(SCI_SETSAVEPOINT);
            doc->encodingDirty = false;

            // P1-05 transactional single-pass LoadFile regressions:
            // 1. Single-pass auto UTF-8 and auto UTF-8 BOM (>16 MiB) on both Buffered and Mapped backends.
            for (bool withBom : {false, true}) {
                const auto singlePassFile = directory / (withBom ? L"single-pass-bom.txt" : L"single-pass-utf8.txt");
                const std::string body = std::string(17 * 1024 * 1024 + 123, 'a') + "\n中文😀\n";
                files::WriteAtomic(singlePassFile, {body, withBom ? files::Encoding::Utf8Bom : files::Encoding::Utf8});
                const auto fileBytes = std::filesystem::file_size(singlePassFile);
                for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                    files::ReadOptions opts;
                    opts.backend = backend;
                    EditorDocument::LoadTestHooks::ResetCounters();
                    doc->LoadFile(singlePassFile, opts);
                    require(EditorDocument::LoadTestHooks::loaderCreations == 1);
                    require(doc->encoding == (withBom ? files::Encoding::Utf8Bom : files::Encoding::Utf8));
                    require(doc->loadMetrics.fileRead.sourceBytes <= fileBytes + 1024);
                    require(doc->loadMetrics.fileRead.validationBytes == body.size());
                    require(doc->loadMetrics.fileRead.decodedBytes == 0);
                    require(static_cast<size_t>(doc->Send(SCI_GETLENGTH)) == body.size());
                    require(doc->Range(body.size() - 10, 10) == body.substr(body.size() - 10));
                }
            }
            // Prepare known dirty/undo baseline on doc before testing transactional rollback/fallback.
            doc->Load({"alpha\n"});
            doc->Send(SCI_SETSEL, 6, 6);
            doc->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("beta\n"));
            doc->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("gamma\n"));
            doc->Send(SCI_SETSEL, 2, 5);
            doc->Send(SCI_SETTABWIDTH, 2);
            doc->Send(SCI_SETINDENT, 2);
            doc->Send(SCI_SETUSETABS, TRUE);
            const auto spOldDoc = doc->Send(SCI_GETDOCPOINTER);
            const auto spOldRev = doc->style.revision;
            const auto spOldLang = doc->language;
            const auto spOldScheme = doc->style.resolvedScheme;
            const auto spOldMetrics = doc->loadMetrics;
            auto assertSinglePassPreserved = [&] {
                require(doc->Send(SCI_GETDOCPOINTER) == spOldDoc);
                require(doc->Text() == "alpha\nbeta\ngamma\n");
                require(doc->Modified() && doc->Send(SCI_CANUNDO) != 0);
                require(doc->Send(SCI_GETANCHOR) == 2 && doc->Send(SCI_GETCURRENTPOS) == 5);
                require(doc->style.revision == spOldRev);
                require(doc->language == spOldLang && doc->style.resolvedScheme == spOldScheme);
                require(doc->loadMetrics.document == spOldMetrics.document &&
                        doc->loadMetrics.revision == spOldMetrics.revision);
            };
            // 2. Trailing corrupt auto UTF-8 BOM (>16 MiB) must discard candidate ILoader and keep old doc intact.
            {
                const auto badBom = directory / L"trailing-bad-bom.txt";
                std::string data = "\xEF\xBB\xBF" + std::string(17 * 1024 * 1024, 'x');
                data.back() = '\xFF';
                { std::ofstream out(badBom, std::ios::binary); out.write(data.data(), data.size()); }
                for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                    files::ReadOptions opts;
                    opts.backend = backend;
                    opts.fallback = files::FromCodePage(1252);
                    bool threw = false;
                    try { doc->LoadFile(badBom, opts); } catch (const std::exception&) { threw = true; }
                    require(threw);
                    assertSinglePassPreserved();
                }
            }
            // 3. Modeline encoding: utf-8 with trailing invalid byte must reject (no fallback) and keep old doc intact.
            {
                const auto badModeline = directory / L"trailing-bad-modeline.txt";
                std::string data = "# encoding: utf-8\n" + std::string(17 * 1024 * 1024, 'x');
                data.back() = '\xE9';
                { std::ofstream out(badModeline, std::ios::binary); out.write(data.data(), data.size()); }
                files::ReadOptions opts;
                opts.fallback = files::FromCodePage(1252);
                bool threw = false;
                try { doc->LoadFile(badModeline, opts); } catch (const std::exception&) { threw = true; }
                require(threw);
                assertSinglePassPreserved();
            }
            // 4. Strict UTF-8 and forced Shift-JIS must reject invalid bytes and preserve the old document.
            {
                const auto badFallback = directory / L"trailing-bad-utf8-fallback.txt";
                std::string data = std::string(17 * 1024 * 1024, 'x');
                data.back() = '\xFF';
                { std::ofstream out(badFallback, std::ios::binary); out.write(data.data(), data.size()); }
                files::ReadOptions opts;
                opts.fallback = files::Encoding::Utf8;
                bool threw = false;
                try { doc->LoadFile(badFallback, opts); } catch (const std::exception&) { threw = true; }
                require(threw);
                assertSinglePassPreserved();
                if (IsValidCodePage(932)) {
                    const auto badDbcs = directory / L"trailing-bad-cp932.txt";
                    std::string sjis = std::string(17 * 1024 * 1024, 'a') + std::string("x\x00\x82", 3);
                    { std::ofstream out(badDbcs, std::ios::binary); out.write(sjis.data(), sjis.size()); }
                    files::ReadOptions sjisOpts;
                    sjisOpts.fallback = files::FromCodePage(932);
                    bool sjisThrew = false;
                    try
                    {
                        doc->LoadFile(badDbcs, sjisOpts, sjisOpts.fallback);
                    }
                    catch (const files::InvalidByteSequence&)
                    {
                        sjisThrew = true;
                    }
                    require(sjisThrew);
                    assertSinglePassPreserved();

                    // Automatic detection discards both partial candidates before mounting Latin-1.
                    EditorDocument::LoadTestHooks::ResetCounters();
                    doc->LoadFile(badDbcs, sjisOpts);
                    require(EditorDocument::LoadTestHooks::loaderCreations == 3);
                    require(doc->encoding == files::Latin1);
                    require(static_cast<size_t>(doc->Send(SCI_GETLENGTH)) == sjis.size() + 1);
                    require(doc->Range(sjis.size() - 3, 4) == std::string("x\x00\xC2\x82", 4));
                }
            }
            // 5. Trailing invalid auto-UTF-8 with valid cp1252 fallback discards candidate #1 and mounts candidate #2.
            {
                const auto fallbackFile = directory / L"trailing-cp1252-fallback.txt";
                std::string data = std::string(17 * 1024 * 1024, 'a') + "caf\xE9\n";
                { std::ofstream out(fallbackFile, std::ios::binary); out.write(data.data(), data.size()); }
                for (auto backend : {files::ReadBackend::Buffered, files::ReadBackend::Mapped}) {
                    doc->Load({"alpha\n"});
                    files::ReadOptions opts;
                    opts.backend = backend;
                    opts.fallback = files::FromCodePage(1252);
                    EditorDocument::LoadTestHooks::ResetCounters();
                    doc->LoadFile(fallbackFile, opts);
                    require(EditorDocument::LoadTestHooks::loaderCreations == 2);
                    require(doc->encoding == files::FromCodePage(1252));
                    require(doc->Send(SCI_CANUNDO) == 0 && !doc->Modified());
                    const auto len = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
                    require(len == 17 * 1024 * 1024 + 6);
                    require(doc->Range(len - 6, 6) == "café\n");
                }
            }
            // 6. Tail modeline (>16 MiB) and stateful UTF-7 (<=16 MiB success, >16 MiB reject preserving old doc).
            {
                const auto tailModeline = directory / L"tail-modeline-1252.txt";
                std::string data = std::string(17 * 1024 * 1024, 'm') + "\n# Local Variables:\n# coding: windows-1252\n# End:\ncaf\xE9";
                { std::ofstream out(tailModeline, std::ios::binary); out.write(data.data(), data.size()); }
                doc->LoadFile(tailModeline);
                require(doc->encoding == files::FromCodePage(1252));
                require(doc->loadMetrics.fileRead.sourceBytes <= data.size() + 2048);
                const auto len = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
                require(doc->Range(len - 5, 5) == "café");
                if (IsValidCodePage(CP_UTF7)) {
                    const auto utf7 = files::FromCodePage(CP_UTF7);
                    const auto okUtf7 = directory / L"ok-utf7.txt";
                    const std::string body = "# encoding: utf-7\n" + std::string(2 * 1024 * 1024, 'z') + "αβγ";
                    files::WriteAtomic(okUtf7, {body, utf7});
                    doc->LoadFile(okUtf7);
                    require(doc->encoding == utf7 && doc->Text() == body);
                    doc->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
                    const auto prevLen = doc->Send(SCI_GETLENGTH);
                    const auto bigUtf7 = directory / L"big-utf7.txt";
                    files::WriteAtomic(bigUtf7, {"# encoding: utf-7\n" + std::string(17 * 1024 * 1024, 'z'), utf7});
                    bool threw = false;
                    try { doc->LoadFile(bigUtf7); } catch (const std::exception&) { threw = true; }
                    require(threw && doc->Send(SCI_GETLENGTH) == prevLen && doc->encoding == utf7);
                }
            }
            doc->Send(SCI_SETSAVEPOINT);
            doc->encodingDirty = false;
            require(frame.Close(frame.tabs.GetActivePage(), false));

            // FastFileView Seek reuse, zero temp HWND, zero redundant ConfigureLexer(), and failure injection.
            const auto seekFile = directory / L"seek-utf16.txt";
            {
                std::string unitText;
                for (int i = 0; i < 4096; ++i)
                {
                    unitText += "中😀 \tline " + std::to_string(i) + " mark\n";
                }
                std::string big;
                while (big.size() < 512 * 1024) big += unitText;
                files::WriteAtomic(seekFile, {big, files::Encoding::Utf16LE});
            }
            AppSettings tabPreferences;
            tabPreferences.Initialize(true);
            tabPreferences.WriteString(L"Tabs", L"Width", L"7");
            tabPreferences.WriteString(L"Tabs", L"Indent", L"3");
            tabPreferences.WriteString(L"Tabs", L"Spaces", L"0");
            LoadStylePreferences(tabPreferences);
            for (auto strategy : {FastFileView::SeekStrategy::DualDocument, FastFileView::SeekStrategy::ILoader})
            {
                FastFileView::SeekTestHooks::strategy = strategy;
                auto fresh = std::make_unique<EditorDocument>();
                fresh->path = seekFile;
                require(fresh->Create(frame.tabs, false));
                EditorDocument::LoadTestHooks::ResetCounters();
                fresh->OpenFastFile(seekFile, {}, files::Encoding::Utf16LE);
                auto* fvDoc = frame.AddDocument(std::move(fresh));
                require(fvDoc->Send(SCI_GETTABWIDTH) == 7);
                require(fvDoc->Send(SCI_GETINDENT) == 3);
                require(fvDoc->Send(SCI_GETUSETABS) == 1);
                require(EditorDocument::LoadTestHooks::stagingWindowCreations == 0);
                require(EditorDocument::LoadTestHooks::configureLexerCalls == 1);
                require(fvDoc->Send(SCI_GETEOLMODE) == SC_EOL_LF);

                auto& view = *fvDoc->fastView;
                auto snap = view.Model().Capture();
                const auto markPos = files::Encode({"中😀 ", files::Encoding::Utf16LEPlain}).size();
                view.SetMarks(snap, std::vector<large::SearchHit>{{0, markPos, {}}}, true);
                const auto extendedLen = view.End() + markPos;
                view.ShowSelection(0, extendedLen);
                require(fvDoc->Send(SCI_INDICATORVALUEAT, 12, 0) != 0);
                require((fvDoc->Send(SCI_MARKERGET, 0) & 1) != 0);

                fvDoc->Send(SCI_SETTABWIDTH, 6);
                fvDoc->Send(SCI_SETINDENT, 2);
                fvDoc->Send(SCI_SETUSETABS, FALSE);
                auto checkCustomTabs = [&]
                {
                    require(fvDoc->Send(SCI_GETTABWIDTH) == 6);
                    require(fvDoc->Send(SCI_GETINDENT) == 2);
                    require(!fvDoc->Send(SCI_GETUSETABS));
                };
                const auto prevDoc = fvDoc->Send(SCI_GETDOCPOINTER);
                const auto prevBegin = view.Begin();
                const auto prevEnd = view.End();
                const auto prevText = fvDoc->Range(0, static_cast<size_t>(fvDoc->Send(SCI_GETLENGTH)));
                const auto prevSel = view.GlobalSelection();
                const auto prevStyleRev = fvDoc->style.revision;
                const auto prevExcerptRev = fvDoc->excerptRevision;

                auto assertSeekRolledBack = [&]
                {
                    checkCustomTabs();
                    require(fvDoc->Send(SCI_GETDOCPOINTER) == prevDoc);
                    require(view.Begin() == prevBegin && view.End() == prevEnd);
                    require(fvDoc->Range(0, static_cast<size_t>(fvDoc->Send(SCI_GETLENGTH))) == prevText);
                    require(view.GlobalSelection().anchor == prevSel.anchor && view.GlobalSelection().caret == prevSel.caret);
                    require(fvDoc->style.revision == prevStyleRev);
                    require(fvDoc->excerptRevision == prevExcerptRev);
                    require(fvDoc->Send(SCI_INDICATORVALUEAT, 12, 0) != 0);
                    require((fvDoc->Send(SCI_MARKERGET, 0) & 1) != 0);
                };

                FastFileView::SeekTestHooks::failSeekDecode = true;
                bool decodeFailed = false;
                try { view.Seek(view.Size() / 2); } catch (const std::exception&) { decodeFailed = true; }
                require(decodeFailed);
                assertSeekRolledBack();

                FastFileView::SeekTestHooks::failSeekLoad = true;
                bool loadFailed = false;
                try { view.Seek(view.Size() / 2); } catch (const std::exception&) { loadFailed = true; }
                require(loadFailed);
                assertSeekRolledBack();

                // Inject ConfigureLexer failure on a replacement OpenFastFile; existing FastView must stay intact.
                EditorDocument::LoadTestHooks::failConfigureLexer = true;
                bool cfgFailed = false;
                try { fvDoc->OpenFastFile(seekFile, {}, files::Encoding::Utf16LE); }
                catch (const std::exception&) { cfgFailed = true; }
                require(cfgFailed);
                assertSeekRolledBack();

                // High-frequency Seeks: zero temp HWNDs, zero redundant ConfigureLexer() calls.
                EditorDocument::LoadTestHooks::ResetCounters();
                const auto revBeforeSeeks = fvDoc->style.revision;
                const auto excerptBeforeSeeks = fvDoc->excerptRevision;
                for (int i = 0; i < 100; ++i) {
                    const auto target = (view.Size() / 100) * static_cast<large::Position>((i * 37) % 100);
                    view.Seek(target, i == 99);
                    checkCustomTabs();
                    require(view.Begin() <= view.End() && view.End() <= view.Size());
                }
                require(EditorDocument::LoadTestHooks::stagingWindowCreations == 0);
                require(EditorDocument::LoadTestHooks::configureLexerCalls == 0);
                require(fvDoc->style.revision == revBeforeSeeks + 100);
                require(fvDoc->excerptRevision == excerptBeforeSeeks + 100);
                if (strategy == FastFileView::SeekStrategy::DualDocument) {
                    require(EditorDocument::LoadTestHooks::documentAllocations <= 1);
                    require(EditorDocument::LoadTestHooks::loaderCreations == 0);
                }
                // Regression: non-bottom Seek from a scrolled-down excerpt must reset viewport/caret to 0.
                require(fvDoc->Send(SCI_GETEOLMODE) == SC_EOL_LF);
                fvDoc->Send(SCI_SETEOLMODE, SC_EOL_CR);
                require(fvDoc->Send(SCI_GETFIRSTVISIBLELINE) > 0);
                require(fvDoc->Send(SCI_GETCURRENTPOS) > 0);
                view.Seek(0, false);
                require(fvDoc->Send(SCI_GETFIRSTVISIBLELINE) == 0);
                require(fvDoc->Send(SCI_GETCURRENTPOS) == 0);
                require(fvDoc->Send(SCI_GETEOLMODE) == SC_EOL_CR);
                fvDoc->Send(SCI_SETEOLMODE, SC_EOL_LF);

                // Regression: ClearPreservingCapacity must preserve SplitVector's 4-byte character sentinel.
                if (strategy == FastFileView::SeekStrategy::DualDocument) {
                    auto savedDoc = fvDoc->Send(SCI_GETDOCPOINTER);
                    fvDoc->Send(SCI_ADDREFDOCUMENT, 0, savedDoc);
                    auto smallDoc = fvDoc->Send(SCI_CREATEDOCUMENT, 16,
                                                SC_DOCUMENTOPTION_TEXT_LARGE | SC_DOCUMENTOPTION_STYLES_NONE);
                    require(smallDoc != 0);
                    auto* docPtr = reinterpret_cast<Scintilla::IDocumentEditable*>(smallDoc);
                    require(large::ResetHeadlessDocument(docPtr, std::string(16, 'a'), true));
                    require(large::ResetHeadlessDocument(docPtr, {}, true));
                    require(large::ResetHeadlessDocument(docPtr, std::string(20, 'x'), true));
                    fvDoc->Send(SCI_SETDOCPOINTER, 0, smallDoc);
                    const auto* rawPtr = reinterpret_cast<const char*>(fvDoc->Send(SCI_GETCHARACTERPOINTER));
                    require(rawPtr != nullptr && std::string_view(rawPtr, 20) == std::string(20, 'x'));
                    require(fvDoc->Send(SCI_GETLENGTH) == 20);
                    fvDoc->Send(SCI_SETDOCPOINTER, 0, savedDoc);
                    fvDoc->Send(SCI_RELEASEDOCUMENT, 0, smallDoc);
                    fvDoc->Send(SCI_RELEASEDOCUMENT, 0, savedDoc);
                }

                view.ShowSelection(0, markPos);
                require(fvDoc->Range(0, static_cast<size_t>(fvDoc->Send(SCI_GETSELECTIONEND))) == "中😀 ");
                require(fvDoc->Send(SCI_INDICATORVALUEAT, 12, 0) != 0);
                require((fvDoc->Send(SCI_MARKERGET, 0) & 1) != 0);

                fvDoc->Send(SCI_SETSAVEPOINT);
                fvDoc->encodingDirty = false;
                require(frame.Close(frame.tabs.GetActivePage(), false));
            }
            LoadStylePreferences(frame.settings);
        }
        // P2-03: segmented buffer access across SCI_GETGAPPOSITION (no gap move, seam CRLF/UTF-8/indent/save).
        {
            auto* segDoc = frame.NewDocument(); require(segDoc != nullptr);
            // 1. Seam CRLF split in InitializeFileDocument / AnalyzeLineEndings without moving the gap.
            segDoc->Load({"alpha\r\nbeta\rX\ngamma\r\n"});
            segDoc->Send(SCI_DELETERANGE, 12, 1); // gap == 12, right between '\r' and '\n'.
            require(segDoc->Send(SCI_GETGAPPOSITION) == 12);
            const auto crlfSegs = segDoc->Segments(0, static_cast<size_t>(segDoc->Send(SCI_GETLENGTH)));
            require(crlfSegs.first.size() == 12 && crlfSegs.first.back() == '\r' && crlfSegs.second.front() == '\n');
            require(segDoc->Send(SCI_GETGAPPOSITION) == 12);
            const auto oldRevision = ++segDoc->style.revision; // Force InitializeFileDocument re-scan.
            (void)oldRevision;
            segDoc->style.detectIndentation = false;
            frame.settings.WriteString(L"File Settings", L"IgnoreFileVariables", L"1");
            frame.settings.WriteString(L"File Settings", L"WarnInconsistentEOL", L"1");
            InitializeFileDocument(frame, *segDoc); // Consistent CRLF across seam must NOT pop dialog.
            frame.settings.WriteString(L"File Settings", L"IgnoreFileVariables", L"0");
            frame.settings.WriteString(L"File Settings", L"WarnInconsistentEOL", L"0");
            require(segDoc->Send(SCI_GETGAPPOSITION) == 12);
            const auto endings = simd::AnalyzeLineEndings(crlfSegs.first, crlfSegs.second);
            require(endings.linesCount[SC_EOL_CRLF] == 3 && endings.linesCount[SC_EOL_CR] == 0 &&
                    endings.linesCount[SC_EOL_LF] == 0);

            // 2. Seam 4-byte UTF-8 split in SaveStreaming and non-LargeFile MainFrame::SaveTo.
            const auto seamPath = directory / L"seam-save.txt";
            for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf8Bom, files::Encoding::Utf16LE,
                                  files::Encoding::Utf16BE}) {
                segDoc->Load({"pre\xF0\x9F" "X" "\x98\x80post\r\nline2", encoding});
                segDoc->Send(SCI_DELETERANGE, 5, 1); // gap == 5, inside "😀".
                require(segDoc->Send(SCI_GETGAPPOSITION) == 5);
                segDoc->SaveStreaming(seamPath);
                require(segDoc->Send(SCI_GETGAPPOSITION) == 5);
                const auto readBack = files::Read(seamPath);
                require(readBack.encoding == encoding && readBack.utf8 == "pre😀post\r\nline2");
            }
            // Non-LargeFile (<300 MiB) SaveTo also streams via SaveStreaming without moving gap.
            const auto seamCopyPath = directory / L"seam-save-copy.txt";
            const std::string oneMiB = std::string(512 * 1024, 'a') + "X" + std::string(512 * 1024, 'b');
            segDoc->Load({oneMiB, files::Encoding::Utf16LE});
            segDoc->Send(SCI_DELETERANGE, 512 * 1024, 1);
            require(segDoc->Send(SCI_GETGAPPOSITION) == 512 * 1024 && !segDoc->LargeFile());
            require(frame.SaveTo(*segDoc, seamCopyPath, true));
            require(segDoc->Send(SCI_GETGAPPOSITION) == 512 * 1024);
            require(files::Read(seamCopyPath).utf8 == std::string(512 * 1024, 'a') + std::string(512 * 1024, 'b'));

            // 3. Failed SaveStreaming with invalid UTF-8 post-gap preserves existing destination file.
            files::WriteAtomic(seamPath, {"keep existing destination"});
            segDoc->Load({"valid_prefix_X\xFF"});
            segDoc->Send(SCI_DELETERANGE, 13, 1); // gap == 13, invalid byte in post-gap segment.
            require(segDoc->Send(SCI_GETGAPPOSITION) == 13);
            bool saveRejected = false;
            try { segDoc->SaveStreaming(seamPath); } catch (const std::exception&) { saveRejected = true; }
            require(saveRejected && files::Read(seamPath).utf8 == "keep existing destination");
            require(segDoc->Send(SCI_GETGAPPOSITION) == 13);

            // 4. DetectDocumentIndentation across gap seam inside leading spaces.
            segDoc->Load({"a\n   X code\n      more\n"});
            segDoc->Send(SCI_DELETERANGE, 5, 1); // gap == 5 inside 4-space indent.
            require(segDoc->Send(SCI_GETGAPPOSITION) == 5);
            segDoc->style.detectIndentation = true;
            segDoc->Send(SCI_SETTABWIDTH, 8);
            DetectDocumentIndentation(*segDoc);
            require(segDoc->Send(SCI_GETGAPPOSITION) == 5 && segDoc->style.tabWidth == 2 && segDoc->style.tabsAsSpaces);

            // 5. Segments rejects cross-thread calls.
            bool crossThreadRejected = false;
            std::thread([&] {
                try { (void)segDoc->Segments(0, 1); } catch (const std::exception&) { crossThreadRejected = true; }
            }).join();
            require(crossThreadRejected);

            segDoc->Send(SCI_SETSAVEPOINT);
            segDoc->encodingDirty = false;
            require(frame.Close(frame.tabs.GetActivePage(), false));
        }
        document->encodingDirty = false; document->Send(SCI_SETSAVEPOINT);
        while (frame.tabs.GetPageCount()) require(frame.Close(frame.tabs.GetPageCount() - 1));
        PROCESS_MEMORY_COUNTERS memory{sizeof(memory)}; GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
        fprintf(stdout, "Peak working set: %zu MiB.\n", memory.PeakWorkingSetSize / (1024 * 1024));
        fprintf(stdout, "%zu MiB opened in %llu ms; length, lines, 64-bit end position, streaming copy and failure retention passed.\n", mib, elapsed);
        std::filesystem::remove_all(directory);
    } catch (...) { std::error_code error; std::filesystem::remove_all(directory, error); throw; }
}
inline void RunP203SegmentedBenchmark(MainFrame& frame, const wchar_t* csvPath) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("P2-03 benchmark failed at line " + std::to_string(where.line()));
    };
    const auto directory =
        std::filesystem::temp_directory_path() / (L"MultiPad4-p203-bench-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    try {
        std::ofstream out{std::filesystem::path(csvPath)};
        out << "scenario,variant,bytes,median_ms,p95_ms,max_ms,median_cpu_ms,peak_private_bytes,gap_moved\n";
        auto* doc = frame.NewDocument();
        require(doc != nullptr);
        std::string corpus;
        corpus.reserve(32 * 1024 * 1024 + 4096);
        while (corpus.size() < 32 * 1024 * 1024) corpus += "    café segmented buffer benchmark line\r\n";
        const size_t gapTarget = corpus.size() / 2;
        doc->Load({corpus, files::Encoding::Utf16LE});

        auto resetGap = [&](files::Encoding enc, bool forceReload) {
            if (forceReload || static_cast<size_t>(doc->Send(SCI_GETGAPPOSITION)) != gapTarget) {
                doc->Load({corpus, enc});
                doc->Send(SCI_INSERTTEXT, gapTarget, reinterpret_cast<LPARAM>("X"));
                doc->Send(SCI_DELETERANGE, gapTarget, 1);
            } else {
                doc->encoding = enc;
            }
            require(static_cast<size_t>(doc->Send(SCI_GETGAPPOSITION)) == gapTarget);
        };
        auto cpuMs = [] {
            FILETIME create{}, exit{}, kernel{}, user{};
            GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user);
            auto ticks = [](FILETIME t) {
                return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
            };
            return static_cast<double>(ticks(kernel) + ticks(user)) / 10000.0;
        };
        auto record = [&](const char* scenario, const char* variant, files::Encoding enc, size_t bytes, auto&& fn,
                          bool expectGapFixed) {
            std::vector<double> wall, cpu;
            size_t gapMoves = 0;
            SIZE_T peakPrivate = 0;
            resetGap(enc, true);
            for (int iter = -1; iter < 7; ++iter) {
                resetGap(enc, !expectGapFixed);
                const auto c0 = cpuMs();
                const auto t0 = std::chrono::steady_clock::now();
                fn();
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                const double cms = cpuMs() - c0;
                const bool moved = static_cast<size_t>(doc->Send(SCI_GETGAPPOSITION)) != gapTarget;
                if (expectGapFixed) require(!moved);
                if (iter >= 0) {
                    wall.push_back(ms);
                    cpu.push_back(cms);
                    if (moved) ++gapMoves;
                }
                PROCESS_MEMORY_COUNTERS_EX mem{};
                mem.cb = sizeof(mem);
                GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
                peakPrivate = (std::max)(peakPrivate, mem.PeakPagefileUsage);
            }
            std::sort(wall.begin(), wall.end());
            std::sort(cpu.begin(), cpu.end());
            out << scenario << ',' << variant << ',' << bytes << ',' << wall[3] << ',' << wall[6] << ','
                << wall.back() << ',' << cpu[3] << ',' << peakPrivate << ',' << gapMoves << '\n';
            out.flush();
        };

        // 1. EOL detection across mid-document gap.
        record("eol_scan_32m", "before_char_ptr", files::Encoding::Utf16LE, corpus.size(), [&] {
            const auto length = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
            const auto* data = reinterpret_cast<const char*>(doc->Send(SCI_GETCHARACTERPOINTER));
            const auto eol = simd::AnalyzeLineEndings(std::string_view(data, length));
            require(eol.linesCount[SC_EOL_CRLF] > 0);
        }, false);
        record("eol_scan_32m", "after_segments", files::Encoding::Utf16LE, corpus.size(), [&] {
            const auto length = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
            const auto segs = doc->Segments(0, length);
            const auto eol = simd::AnalyzeLineEndings(segs.first, segs.second);
            require(eol.linesCount[SC_EOL_CRLF] > 0);
        }, true);

        // 2. Indentation detection on 1 MiB sample with gap in middle.
        record("detect_indent_1m", "before_range_copy", files::Encoding::Utf16LE, 1024 * 1024, [&] {
            const auto length = (std::min)(static_cast<size_t>(doc->Send(SCI_GETLENGTH)), size_t(1024 * 1024));
            const auto sample = doc->Range(0, length);
            require(simd::DetectIndentation(sample) == 4);
        }, true);
        record("detect_indent_1m", "after_segments", files::Encoding::Utf16LE, 1024 * 1024, [&] {
            const auto length = (std::min)(static_cast<size_t>(doc->Send(SCI_GETLENGTH)), size_t(1024 * 1024));
            const auto segs = doc->Segments(0, length);
            require(simd::DetectIndentation(segs.first, segs.second) == 4);
        }, true);

        // 3. SaveStreaming UTF-16LE (old Range(16MiB) vs new Segments + chunked UTF-16LE).
        const auto saveFile = directory / L"save-bench.txt";
        record("save_streaming_utf16le_32m", "before_range16m", files::Encoding::Utf16LE, corpus.size(), [&] {
            files::WriteAtomicChunks(saveFile, [&](const files::ChunkConsumer& consume) {
                consume(files::Encode({{}, files::Encoding::Utf16LE}));
                const auto length = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
                for (size_t offset = 0; offset < length;) {
                    auto chunk = doc->Range(offset, 16 * 1024 * 1024 + 4);
                    size_t count = chunk.size();
                    if (offset + count < length) {
                        count -= 4;
                        while (count && (static_cast<unsigned char>(chunk[count]) & 0xC0) == 0x80) --count;
                        chunk.resize(count);
                    }
                    files::EncodeChunks({std::move(chunk), files::Encoding::Utf16LEPlain}, consume);
                    offset += count;
                }
            });
        }, true);
        record("save_streaming_utf16le_32m", "after_segments", files::Encoding::Utf16LE, corpus.size(), [&] {
            doc->SaveStreaming(saveFile);
        }, true);
        require(files::ReadWithEncoding(saveFile, files::Encoding::Utf16LE).utf8 == corpus);

        // 4. SaveStreaming UTF-8 (old Range(16MiB) vs new zero-copy Segments).
        record("save_streaming_utf8_32m", "before_range16m", files::Encoding::Utf8, corpus.size(), [&] {
            files::WriteAtomicChunks(saveFile, [&](const files::ChunkConsumer& consume) {
                const auto length = static_cast<size_t>(doc->Send(SCI_GETLENGTH));
                for (size_t offset = 0; offset < length;) {
                    auto chunk = doc->Range(offset, 16 * 1024 * 1024 + 4);
                    size_t count = chunk.size();
                    if (offset + count < length) {
                        count -= 4;
                        while (count && (static_cast<unsigned char>(chunk[count]) & 0xC0) == 0x80) --count;
                        chunk.resize(count);
                    }
                    files::EncodeChunks({std::move(chunk), files::Encoding::Utf8}, consume);
                    offset += count;
                }
            });
        }, true);
        record("save_streaming_utf8_32m", "after_segments", files::Encoding::Utf8, corpus.size(), [&] {
            doc->SaveStreaming(saveFile);
        }, true);
        require(files::ReadWithEncoding(saveFile, files::Encoding::Utf8).utf8 == corpus);

        doc->Send(SCI_SETSAVEPOINT);
        doc->encodingDirty = false;
        require(frame.Close(frame.tabs.GetActivePage(), false));
        std::filesystem::remove_all(directory);
    } catch (...) {
        std::error_code ec;
        std::filesystem::remove_all(directory, ec);
        throw;
    }
}
