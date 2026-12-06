#include "SearchWork.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <functional>
#include <memory>
#include <mutex>
#include <source_location>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <psapi.h>

namespace {
using Clock = std::chrono::steady_clock;
void Check(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("Request cancellation check line " + std::to_string(where.line()));
}
template <class F> void Until(F predicate) {
    const auto deadline = GetTickCount64() + 10000;
    while (!predicate()) {
        Check(GetTickCount64() < deadline);
        Sleep(1);
    }
}
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle) : value(handle) {
        if (!value || value == INVALID_HANDLE_VALUE)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Create request handle");
    }
    ~Handle() {
        if (value) CloseHandle(value);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    static HANDLE Duplicate(HANDLE source) {
        HANDLE result = nullptr;
        Check(DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &result, 0, FALSE,
                              DUPLICATE_SAME_ACCESS) != FALSE);
        return result;
    }
};
struct Milestones {
    std::atomic<long long> completed{0}, released{0};
    std::atomic<DWORD> outcome{ERROR_IO_PENDING};
};
long long Now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

// Test-only candidate: the SearchTask worker stays reserved through final completion.
struct Request {
    Handle file;
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    OVERLAPPED overlapped{};
    std::array<char, 256 * 1024> buffer{};
    std::mutex mutex;
    bool pending = false, stopped = false;
    std::atomic_flag cancelQueued;
    std::atomic<unsigned> cancelCallbacks{0};
    DWORD transferred = 0;
    std::shared_ptr<Milestones> milestones;
    explicit Request(HANDLE handle, std::shared_ptr<Milestones> times)
        : file(Handle::Duplicate(handle)), milestones(std::move(times)) {
        overlapped.hEvent = event.value;
    }
    ~Request() {
        CloseHandle(event.value);
        event.value = nullptr;
        CloseHandle(file.value);
        file.value = nullptr;
        milestones->released = Now();
    }
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;
    void Cancel() {
        std::lock_guard guard(mutex);
        stopped = true;
        if (pending) {
            const bool cancelled = CancelIoEx(file.value, &overlapped) != FALSE;
            Check(cancelled || GetLastError() == ERROR_NOT_FOUND);
        }
    }
    DWORD Read(const std::atomic<bool>& token, unsigned long long offset = 0) {
        DWORD count = 0, error = ERROR_SUCCESS;
        {
            // This lock closes the token-check/submission race against Cancel.
            std::lock_guard guard(mutex);
            if (stopped || token.load()) return ERROR_OPERATION_ABORTED;
            overlapped.Offset = static_cast<DWORD>(offset);
            overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32);
            Check(ResetEvent(event.value) != FALSE);
            if (!ReadFile(file.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, &overlapped)) {
                error = GetLastError();
                pending = error == ERROR_IO_PENDING;
            }
        }
        if (error == ERROR_IO_PENDING) {
            const bool complete = GetOverlappedResult(file.value, &overlapped, &count, TRUE) != FALSE;
            error = complete ? ERROR_SUCCESS : GetLastError();
        }
        {
            std::lock_guard guard(mutex);
            pending = false;
            transferred = count;
        }
        return error;
    }
    static void QueueCancel(const std::shared_ptr<Request>& request) {
        if (request->cancelQueued.test_and_set()) return;
        auto owner = std::make_unique<std::shared_ptr<Request>>(request);
        Check(TrySubmitThreadpoolCallback(
                  [](PTP_CALLBACK_INSTANCE, void* context) noexcept {
                      std::unique_ptr<std::shared_ptr<Request>> value(static_cast<std::shared_ptr<Request>*>(context));
                      ++(*value)->cancelCallbacks;
                      try {
                          (*value)->Cancel();
                      } catch (...) {
                          std::terminate();
                      }
                  },
                  owner.get(), nullptr) != FALSE);
        // NOLINTNEXTLINE(bugprone-unused-return-value): successful submission transfers ownership to the callback.
        owner.release();
    }
};
struct Reader {
    std::shared_ptr<Request> request;
    DWORD result = ERROR_IO_PENDING;
    std::jthread worker;
    Reader(std::shared_ptr<Request> operation, const std::atomic<bool>& token)
        : request(std::move(operation)), worker([this, &token] { result = request->Read(token); }) {}
    ~Reader() {
        request->Cancel();
        if (worker.joinable()) worker.join();
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
};
struct Pipe {
    std::wstring name =
        L"\\\\.\\pipe\\multipad4-request-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(Now());
    Handle reader;
    Handle writer;
    explicit Pipe(bool overlapped)
        : reader(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | (overlapped ? FILE_FLAG_OVERLAPPED : 0),
                                  PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr)),
          writer(CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr)) {}
    void Write() {
        DWORD count = 0;
        Check(WriteFile(writer.value, "x", 1, &count, nullptr) && count == 1);
    }
};
bool Drained() {
    const auto registry = work::searchDetail::RegistryOwner();
    std::lock_guard guard(registry->mutex);
    return registry->groups == 0;
}
void Contracts() {
    std::atomic<bool> token{true};
    Pipe pipe(true);
    auto request = std::make_shared<Request>(pipe.reader.value, std::make_shared<Milestones>());
    Check(request->Read(token) == ERROR_OPERATION_ABORTED);
    token = false;
    request->Cancel();
    Check(request->Read(token) == ERROR_OPERATION_ABORTED);
    // Independent OVERLAPPED storage makes cancellation specific to one request on a shared handle.
    auto first = std::make_shared<Request>(pipe.reader.value, std::make_shared<Milestones>());
    auto second = std::make_shared<Request>(pipe.reader.value, std::make_shared<Milestones>());
    Reader a(first, token), b(second, token);
    Until([&] {
        std::scoped_lock guard(first->mutex, second->mutex);
        return first->pending && second->pending;
    });
    first->Cancel();
    a.worker.join();
    Check(a.result == ERROR_OPERATION_ABORTED);
    pipe.Write();
    b.worker.join();
    Check(b.result == ERROR_SUCCESS && second->transferred == 1 && second->buffer[0] == 'x');
    second->Cancel(); // Completed request: no buffer/handle reclamation race.
    Check(!CancelIoEx(pipe.reader.value, &second->overlapped) && GetLastError() == ERROR_NOT_FOUND);
    for (int i = 0; i < 100; ++i) {
        Pipe race(true);
        auto operation = std::make_shared<Request>(race.reader.value, std::make_shared<Milestones>());
        Reader reader(operation, token);
        if (i % 2) race.Write();
        operation->Cancel();
        reader.worker.join();
        Check(reader.result == ERROR_OPERATION_ABORTED || reader.result == ERROR_SUCCESS);
    }
    std::vector<std::shared_ptr<Request>> requests;
    std::vector<work::SearchTask<void>> tasks;
    const auto aborted = std::make_shared<std::atomic<int>>(0);
    for (int i = 0; i < 8; ++i) {
        auto operation = std::make_shared<Request>(pipe.reader.value, std::make_shared<Milestones>());
        tasks.emplace_back(
            work::TrySearchPermit(),
            [operation, aborted](const auto& stop) {
                if (operation->Read(stop) == ERROR_OPERATION_ABORTED) ++*aborted;
            },
            [operation] { Request::QueueCancel(operation); });
        Check(tasks.back().Valid());
        requests.push_back(std::move(operation));
    }
    Until([&] {
        return std::ranges::all_of(requests, [](const auto& operation) {
            std::lock_guard guard(operation->mutex);
            return operation->pending;
        });
    });
    Check(!work::TrySearchPermit());
    for (const auto& task : tasks)
        for (int repeat = 0; repeat < 100; ++repeat)
            task.Cancel();
    for (auto& task : tasks)
        task.Reset();
    Until(Drained);
    Check(*aborted == 8);
    Until([&] {
        return std::ranges::all_of(requests, [](const auto& operation) { return operation->cancelCallbacks == 1; });
    });
}
void Blocked(std::ostream& out, bool asynchronous, int run) {
    Until(Drained);
    Pipe pipe(asynchronous);
    auto times = std::make_shared<Milestones>();
    auto request = std::make_shared<Request>(pipe.reader.value, times);
    const auto weak = std::weak_ptr<Request>(request);
    const auto entered = std::make_shared<std::atomic<bool>>(false);
    work::SearchTask<void> task(
        work::TrySearchPermit(),
        [request, times, asynchronous, entered](const auto& token) {
            *entered = true;
            DWORD result;
            if (asynchronous)
                result = request->Read(token);
            else {
                DWORD count = 0;
                result = ReadFile(request->file.value, request->buffer.data(),
                                  static_cast<DWORD>(request->buffer.size()), &count, nullptr)
                             ? ERROR_SUCCESS
                             : GetLastError();
            }
            times->completed = Now();
            times->outcome = result;
        },
        asynchronous ? std::function<void()>([request] { Request::QueueCancel(request); }) : std::function<void()>{});
    Check(task.Valid());
    Until([&] { return entered->load(); });
    if (asynchronous)
        Until([&] {
            std::lock_guard guard(request->mutex);
            return request->pending;
        });
    else
        Sleep(2); // Synchronous ReadFile has no submission acknowledgement; preserve the retry race.
    request.reset();
    DWORD handles = 0;
    Check(GetProcessHandleCount(GetCurrentProcess(), &handles) != FALSE);
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    Check(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                               sizeof(memory)) != FALSE);
    const auto begin = Now();
    task.Reset();
    const auto returned = Now();
    Until([&] { return weak.expired() && times->released.load() != 0; });
    Until(Drained);
    Check(times->outcome == ERROR_OPERATION_ABORTED);
    out << (asynchronous ? "request" : "synchronous") << ',' << run << ',' << (returned - begin) / 1e6 << ','
        << (times->completed.load() - begin) / 1e6 << ',' << (times->released.load() - begin) / 1e6 << ','
        << (Now() - begin) / 1e6 << ',' << handles << ',' << memory.PrivateUsage << '\n';
}
void Files(std::ostream& out, const std::filesystem::path& path, bool asynchronous, int run) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN | (asynchronous ? FILE_FLAG_OVERLAPPED : 0), nullptr));
    auto times = std::make_shared<Milestones>();
    Request request(file.value, times);
    std::atomic<bool> token{false};
    const auto begin = Now();
    for (unsigned long long offset = 0; offset < 64ULL * 1024 * 1024; offset += request.buffer.size()) {
        if (asynchronous)
            Check(request.Read(token, offset) == ERROR_SUCCESS && request.transferred == request.buffer.size());
        else {
            DWORD count = 0;
            Check(ReadFile(file.value, request.buffer.data(), static_cast<DWORD>(request.buffer.size()), &count,
                           nullptr) &&
                  count == request.buffer.size());
        }
        Check(request.buffer.front() == 'x' && request.buffer.back() == 'x');
    }
    out << (asynchronous ? "request" : "synchronous") << ',' << run << ',' << (Now() - begin) / 1e6 << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        Check(argc == 2);
        const std::filesystem::path root(argv[1]);
        std::filesystem::create_directories(root);
        Contracts();
        std::ofstream file(root / "warm.bin", std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        const std::string block(1024 * 1024, 'x');
        for (int i = 0; i < 64; ++i)
            file.write(block.data(), static_cast<std::streamsize>(block.size()));
        file.close();
        std::ofstream cancel(root / "cancel.csv"), reads(root / "reads.csv");
        cancel.exceptions(std::ios::badbit | std::ios::failbit);
        reads.exceptions(std::ios::badbit | std::ios::failbit);
        cancel << "variant,run,ui_return_ms,final_completion_ms,request_release_ms,group_release_observed_ms,handles_"
                  "blocked,private_bytes_"
                  "blocked\n";
        reads << "variant,run,read_ms\n";
        for (int run = 0; run < 21; ++run) {
            for (bool asynchronous : {run % 2 != 0, run % 2 == 0}) {
                Blocked(cancel, asynchronous, run);
                Files(reads, root / "warm.bin", asynchronous, run);
            }
        }
        cancel.close();
        reads.close();
        std::filesystem::remove(root / "warm.bin");
        std::cout << "Request cancellation contracts and 21 paired samples passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
