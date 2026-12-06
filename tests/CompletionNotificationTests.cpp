#include "CompletionWakeup.h"
#include "SearchWork.h"
#include <chrono>
#include <iostream>
#include <source_location>
#include <thread>

namespace {
constexpr UINT Completed = WM_APP + 0x270;
using Clock = std::chrono::steady_clock;
void Require(bool value, std::source_location at = std::source_location::current()) {
    if (!value) throw std::runtime_error("Completion regression at " + std::to_string(at.line()));
}
double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void Pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
template <class F> void Until(F predicate) {
    const auto start = Clock::now();
    while (!predicate()) {
        Require(Ms(start) < 5000);
        Pump();
        Sleep(1);
    }
}
struct Window {
    HWND hwnd = nullptr;
    std::shared_ptr<CompletionWakeup> wakeup;
    work::SearchTask<int> task;
    Clock::time_point ready, input;
    double delay = -1, paint = -1;
    unsigned timers = 0, notifications = 0, stale = 0;
    bool applied = false;
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        if (message == Completed || message == WM_TIMER) {
            if (message == WM_TIMER)
                ++self->timers;
            else {
                ++self->notifications;
                if (!self->wakeup || w != self->wakeup->identity) {
                    ++self->stale;
                    return 0;
                }
            }
            if (self->task.Ready()) {
                Require(self->task.Get() == 42);
                self->delay = Ms(self->ready);
                self->applied = true;
            }
            return 0;
        }
        if (message == WM_CHAR) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (message == WM_PAINT) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            if (self->input != Clock::time_point{}) self->paint = Ms(self->input);
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
    Window() {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"MultiPad4CompletionTest";
        RegisterClassW(&cls);
        hwnd = CreateWindowW(cls.lpszClassName, L"Completion experiment", WS_OVERLAPPEDWINDOW, 0, 0, 300, 160, nullptr,
                             nullptr, cls.hInstance, this);
        Require(hwnd != nullptr);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
    }
    ~Window() {
        if (wakeup) wakeup->Invalidate();
        task.Reset();
        DestroyWindow(hwnd);
    }
};
void Races() {
    Window window;
    window.wakeup = std::make_shared<CompletionWakeup>(window.hwnd, Completed);
    auto old = window.wakeup;
    Require(old->Notify());
    old->Invalidate();
    window.wakeup = std::make_shared<CompletionWakeup>(window.hwnd, Completed);
    Require(window.wakeup->identity != old->identity && !old->Notify());
    Pump();
    Require(window.stale == 1);
    auto failed = std::make_shared<CompletionWakeup>(nullptr, Completed);
    Require(!failed->Notify());
    // A ready SearchTask can be consumed while onDone is deliberately blocked.
    std::atomic<bool> entered{false}, release{false}, exited{false};
    struct ReleaseGate {
        std::atomic<bool>& release;
        std::atomic<bool>& exited;
        ~ReleaseGate() {
            release = true;
            while (!exited.load())
                Sleep(1);
        }
    };
    {
        window.task = work::SearchTask<int>(
            work::TrySearchPermit(),
            [&](const auto&) {
                window.ready = Clock::now();
                return 42;
            },
            {},
            [&] {
                window.wakeup->Notify();
                entered = true;
                while (!release.load())
                    Sleep(1);
                exited = true;
            });
        Require(window.task.Valid());
        ReleaseGate searchGate{release, exited};
        Until([&] { return entered.load(); });
        Until([&] { return window.applied; });
        Require(!exited.load());
        release = true;
        Until([&] { return exited.load(); });
    }
    // work::Task publishes Ready before onDone exits; Get must stay off the UI.
    entered = release = exited = false;
    auto joining = work::Submit([] { return 42; }, work::Queue::Background,
                                [&] {
                                    entered = true;
                                    while (!release.load())
                                        Sleep(1);
                                });
    struct ReleaseOnFailure {
        std::atomic<bool>& release;
        ~ReleaseOnFailure() { release = true; }
    } submissionGuard{release};
    std::jthread consumer([&] {
        Require(joining.Get() == 42);
        exited = true;
    });
    ReleaseGate joiningGate{release, exited};
    Until([&] { return entered.load(); });
    const auto start = Clock::now();
    while (Ms(start) < 50) {
        Pump();
        Sleep(1);
    }
    Require(!exited.load());
    release = true;
    consumer.join();
    Require(exited.load());
    // An unchanged timer remains a valid fallback when posting fails.
    window.applied = false;
    window.wakeup = failed;
    Require(SetTimer(window.hwnd, 41, 10, nullptr) != 0);
    window.task = work::SearchTask<int>(
        work::TrySearchPermit(),
        [&](const auto&) {
            window.ready = Clock::now();
            return 42;
        },
        {}, [failed] { Require(!failed->Notify()); });
    Until([&] { return window.applied; });
    KillTimer(window.hwnd, 41);
}
} // namespace
int main() {
    try {
        Races();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
