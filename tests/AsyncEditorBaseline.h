#pragma once
#include "AsyncBaselineResources.h"
#include "BufferedPipeline.h"
#include "MainFrame.h"
#include "hooks/EditorPaint.h.01.inc"
#include <chrono>
#include <fstream>
#include <source_location>

namespace baseline {
struct PaintMeasurement {
    std::chrono::steady_clock::time_point start;
    double firstPaint = -1;
};
inline thread_local PaintMeasurement* painting = nullptr;
inline void MeasurePaint(HWND window) {
    if (painting && painting->firstPaint < 0 && IsWindowVisible(window) &&
        SendMessageW(window, SCI_GETLENGTH, 0, 0) > 0)
        painting->firstPaint =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - painting->start).count();
}
inline void RunEditorBaseline(MainFrame& frame, const std::filesystem::path& output) {
    auto pumpMessages = [] {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) throw std::runtime_error("Editor baseline interrupted.");
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    };
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok)
            throw std::runtime_error("Editor baseline correctness failure at line " + std::to_string(where.line()));
    };
    wchar_t fixturePath[32768]{};
    require(GetEnvironmentVariableW(L"MULTIPAD4_BASELINE_FILES", fixturePath, 32768) != 0);
    std::ofstream report(output);
    require(report.good());
    report << "kind,run,editable_ms,first_content_paint_ms,read_decode_ms,line_scan_ms,insertion_ms,configure_ms,cpu_"
              "tree_ms,threads_tree,private_tree_bytes,working_set_tree_bytes,context_switches_observed,observer_cpu_"
              "ms,bytes,lines,sampled_private_peak,sampled_working_peak,memory_samples\n";
    wchar_t pipelineMode[8]{};
    const bool pipelineExperiment = GetEnvironmentVariableW(L"MULTIPAD4_PIPELINE_MODE", pipelineMode, 8) != 0;
    if (pipelineExperiment) files::testing::bufferedPipeline = _wtoi(pipelineMode);
    ResourceCounter counters;
    frame.ShowWindow(SW_SHOWNORMAL);
    // The first ShowWindow can inherit SW_HIDE from the measurement launcher.
    if (!IsWindowVisible(frame)) frame.ShowWindow(SW_SHOWNORMAL);
    require(IsWindowVisible(frame));
    // An occluded window can have no paintable region despite being visible.
    require(SetWindowPos(frame, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) !=
            0);
    frame.UpdateWindow();
    for (int kind = 0; kind < 4; ++kind) {
        const auto encoding = kind < 2 ? files::Encoding::Utf8 : kind == 2 ? files::Encoding::Utf16LE : files::Latin1;
        const auto path = std::filesystem::path(fixturePath) / (std::to_wstring(kind) + L".txt");
        const auto expected = files::ReadWithEncoding(path, encoding).utf8;
        for (int run = -1; run < 1; ++run) {
            pumpMessages();
            std::unique_ptr<MemorySampler> memory;
            if (pipelineExperiment) memory = std::make_unique<MemorySampler>();
            const auto before = counters.Sample();
            PaintMeasurement timing{std::chrono::steady_clock::now()};
            painting = &timing;
            onEditorPaint = MeasurePaint;
            struct RestorePaint {
                ~RestorePaint() {
                    painting = nullptr;
                    onEditorPaint = nullptr;
                }
            } restorePaint;
            if (pipelineExperiment) {
                auto* candidate = frame.NewDocument(false);
                require(candidate != nullptr);
                candidate->LoadFile(path, {}, encoding);
            } else {
                require(frame.Open(path, encoding));
            }
            auto* doc = frame.Active();
            require(doc && !doc->FastView() && !doc->Send(SCI_GETREADONLY));
            const auto editableMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - timing.start).count();
            RedrawWindow(frame, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
            if (timing.firstPaint < 0) RedrawWindow(doc->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            require(timing.firstPaint >= 0);
            painting = nullptr;
            const auto after = counters.Sample();
            if (memory) memory->Stop();
            require(doc->Send(SCI_GETLENGTH) == static_cast<LRESULT>(expected.size()) && doc->Text() == expected);
            const auto length = doc->Send(SCI_GETLENGTH), lines = doc->Send(SCI_GETLINECOUNT);
            require(lines == 1 + static_cast<LRESULT>(std::count(expected.begin(), expected.end(), '\n')));
            doc->Send(SCI_GOTOPOS, length);
            require(doc->Send(SCI_GETCURRENTPOS) == length);
            doc->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
            require(doc->Modified() && doc->Send(SCI_GETLENGTH) == length + 1);
            doc->Send(SCI_UNDO);
            require(!doc->Modified() && doc->Send(SCI_GETLENGTH) == length);
            if (pipelineExperiment && files::testing::bufferedPipeline && kind == 0 && run == 0) {
                files::testing::failPipelineAllocation = true;
                bool rejected = false;
                try {
                    doc->LoadFile(path, {}, encoding);
                } catch (const std::bad_alloc&) {
                    rejected = true;
                }
                require(rejected && doc->Text() == expected && !doc->Modified());
            }
            if (run >= 0) {
                const auto& stages = doc->loadMetrics;
                report << kind << ',' << run << ',' << editableMs << ',' << timing.firstPaint << ','
                       << stages.readDecode << ',' << stages.lineScan << ',' << stages.insertion << ','
                       << stages.configure << ',' << baseline::CpuDelta(before, after) << ',' << after.threads << ','
                       << after.privateBytes << ',' << after.workingSet << ','
                       << (after.contextSwitches < 0 ? -1 : after.contextSwitches - before.contextSwitches) << ','
                       << after.observerCpuMs << ',' << length << ',' << lines << ','
                       << (memory ? memory->privateBytes.load() : 0) << ',' << (memory ? memory->workingSet.load() : 0)
                       << ',' << (memory ? memory->samples.load() : 0) << '\n';
            }
            require(frame.Close(frame.tabs.GetActivePage(), false));
        }
    }
    require(report.good());
}
} // namespace baseline
