#pragma once
#include "../src/win32/SearchDialog.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>

struct FileWakeupCleanup
{
    std::filesystem::path root;
    ~FileWakeupCleanup()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

class FileWakeupProbe
{
    using Clock = std::chrono::steady_clock;
    SearchDialog& dialog;
    std::ofstream metrics;

    void Record(const char* workload, Clock::time_point start, int targetMs)
    {
        if (metrics.is_open())
        {
            const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            metrics << workload << ',' << ms << ',' << targetMs << ',' << (ms < targetMs) << '\n';
            metrics.flush();
        }
    }

  public:
    FileWakeupProbe(SearchDialog& dialog, const wchar_t* output) : dialog(dialog)
    {
        if (output)
        {
            metrics.exceptions(std::ios::failbit | std::ios::badbit);
            metrics.open(std::filesystem::path(output));
            metrics.precision(std::numeric_limits<double>::max_digits10);
            metrics << "workload,elapsed_ms,target_ms,below_target\n";
        }
    }

    void RunDiskBatch(const char* name, int targetMs, auto launch)
    {
        const auto start = Clock::now();
        launch();
        const auto generation = dialog.fileGeneration;
        const auto deadline = Clock::now() + std::chrono::seconds(20);
        bool notified = false;
        while (dialog.fileRunning)
        {
            if (Clock::now() >= deadline)
            {
                throw std::runtime_error(std::string(name) + ": timed out waiting for file wakeup");
            }
            MSG message{};
            if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                continue;
            }
            if (message.hwnd == dialog.hwnd)
            {
                if (message.message == SearchDialog::FileSearchNotifyMessage &&
                    message.wParam == static_cast<WPARAM>(generation))
                {
                    notified = true;
                }
                // Disk batches may yield to input/paint or wait for a worker permit, but must not need polling.
                if (message.message == WM_TIMER && message.wParam == SearchDialog::FilePollTimer &&
                    !dialog.fileYielding && (!dialog.fileTask || dialog.fileTask->WorkerPermit()))
                {
                    continue;
                }
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!notified || dialog.fileGeneration != generation || dialog.fileWakeup || dialog.fileTask ||
            dialog.openSearch || dialog.replaceWalker || dialog.HasPendingReplacement())
        {
            throw std::runtime_error(std::string(name) + ": file batch did not complete and retire via its wakeup");
        }
        Record(name, start, targetMs);
    }

    void DestroyActiveWindow()
    {
        if (!dialog.fileRunning || !dialog.fileWakeup)
        {
            throw std::runtime_error("Expected an active file operation before window destruction");
        }
        const auto start = Clock::now();
        if (!DestroyWindow(dialog.hwnd))
        {
            throw std::runtime_error("Failed to destroy search dialog");
        }
        Record("destroy_active", start, 100);
    }
};
