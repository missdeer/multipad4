#include "Transport.h"
#include "IoContinuation.h"
#include <vector>
#include <sddl.h>

namespace lsp
{
namespace
{
constexpr size_t MaxOutgoingMessages = 4096;
constexpr size_t MaxIncomingMessages = 1024;
constexpr size_t ReadBufferSize = 65536;
} // namespace

// Prepare ownership and pin the containing module before exposing a native transport.
struct Transport::Retirement
{
    HMODULE module = nullptr;
    PTP_WORK work = nullptr;
    std::mutex notificationGate;
    bool notifications = true;
    static void CALLBACK Cleanup(PTP_CALLBACK_INSTANCE instance, void* context, PTP_WORK) noexcept
    {
        auto* transport = static_cast<Transport*>(context);
        auto& self = *transport->retirement;
        FreeLibraryWhenCallbackReturns(instance, std::exchange(self.module, nullptr));
        delete transport;
    }
    explicit Retirement(Transport& transport)
    {
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Cleanup), &module))
        {
            throw std::runtime_error("Cannot retain LSP transport module");
        }
        work = CreateThreadpoolWork(Cleanup, &transport, nullptr);
        if (!work)
        {
            FreeLibrary(module);
            throw std::runtime_error("Cannot create LSP retirement worker");
        }
    }
    ~Retirement()
    {
        if (work)
        {
            CloseThreadpoolWork(work);
        }
        if (module)
        {
            FreeLibrary(module);
        }
    }
};

void Transport::Notify()
{
    if (retirement)
    {
        std::lock_guard lock(retirement->notificationGate);
        if (retirement->notifications && onWake)
        {
            onWake();
        }
    }
    else if (onWake)
    {
        onWake();
    }
}

void Transport::Retire(std::unique_ptr<Transport> transport) noexcept
{
    if (!transport || !transport->retirement)
    {
        return;
    }
    auto& retirement = *transport->retirement;
    {
        // Only waits for the bounded wake callback, never native I/O or JSON work.
        std::lock_guard lock(retirement.notificationGate);
        retirement.notifications = false;
        transport->stopped = true;
    }
    auto* retired = transport.release();
    SubmitThreadpoolWork(retired->retirement->work);
}

// Experimental backend: selected per process so the DLL and probe use identical policy.
struct Transport::Async
{
    Transport& owner;
    struct Direction
    {
        std::mutex gate;
        OVERLAPPED overlap{};
        PTP_IO io = nullptr;
        PTP_WORK work = nullptr;
        DWORD error = ERROR_SUCCESS;
        size_t count = 0;
        bool pending = false;
        IoContinuation continuation;
    } read, write;
    Decoder decoder;
    std::vector<char> bytes{std::vector<char>(ReadBufferSize)};
    std::string message;
    Json sending;
    size_t written = 0;

    bool coroutine = false;
    explicit Async(Transport& transport, bool useCoroutine) : owner(transport), coroutine(useCoroutine)
    {
    }
    struct IoCycle
    {
        Async& self;
        bool reading;
        bool await_ready() const noexcept
        {
            return false;
        }
        void await_suspend(std::coroutine_handle<>) const noexcept
        {
            self.Process(reading);
        }
        void await_resume() const noexcept
        {
        }
    };
    IoContinuation Loop(bool reading)
    {
        while (true)
        {
            co_await IoCycle{*this, reading};
        }
    }
    static void CALLBACK Completed(PTP_CALLBACK_INSTANCE, void* context, void* overlap, ULONG result,
                                   ULONG_PTR transferred, PTP_IO) noexcept
    {
        auto& self = *static_cast<Async*>(context);
        auto& direction = overlap == &self.read.overlap ? self.read : self.write;
        std::lock_guard lock(direction.gate);
        direction.pending = false;
        direction.error = result == ERROR_SUCCESS && transferred == 0 ? ERROR_BROKEN_PIPE : result;
        direction.count = transferred;
        if (!self.owner.stopped)
        {
            SubmitThreadpoolWork(direction.work);
        }
    }
    static void CALLBACK Work(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK work) noexcept
    {
        auto& self = *static_cast<Async*>(context);
        const bool reading = work == self.read.work;
        auto& direction = reading ? self.read : self.write;
        std::lock_guard lock(direction.gate);
        if (self.owner.stopped)
        {
            return;
        }
        if (self.coroutine)
        {
            direction.continuation.Resume();
        }
        else
        {
            self.Process(reading);
        }
    }
    void Process(bool reading) noexcept
    {
        auto& self = *this;
        auto& direction = reading ? read : write;
        try
        {
            if (direction.pending)
            {
                return;
            }
            if (direction.error != ERROR_SUCCESS)
            {
                throw std::runtime_error(reading ? "Language server disconnected" : "Cannot write to language server");
            }
            if (reading)
            {
                if (direction.count)
                {
                    self.owner.Receive(self.decoder, self.bytes.data(), static_cast<DWORD>(direction.count));
                }
            }
            else
            {
                self.written += std::exchange(direction.count, 0);
                if (self.written == self.message.size())
                {
                    std::string{}.swap(self.message);
                    self.written = 0;
                    self.sending = Json{};
                    {
                        std::lock_guard queueLock(self.owner.mutex);
                        if (self.owner.outgoing.empty())
                        {
                            return;
                        }
                        self.sending = std::move(self.owner.outgoing.front().value);
                        self.owner.queued -= self.owner.outgoing.front().estimatedBytes;
                        self.owner.outgoing.pop_front();
                    }
                    self.message = Frame(self.sending);
                    self.written = 0;
                }
            }
            direction.overlap = {};
            direction.count = 0;
            direction.pending = true;
            StartThreadpoolIo(direction.io);
            const BOOL ok = reading ? ReadFile(self.owner.output, self.bytes.data(),
                                               static_cast<DWORD>(self.bytes.size()), nullptr, &direction.overlap)
                                    : WriteFile(self.owner.input, self.message.data() + self.written,
                                                static_cast<DWORD>(self.message.size() - self.written), nullptr,
                                                &direction.overlap);
            if (!ok && GetLastError() != ERROR_IO_PENDING)
            {
                CancelThreadpoolIo(direction.io);
                direction.pending = false;
                throw std::runtime_error(reading ? "Language server disconnected" : "Cannot write to language server");
            }
            // Synchronous success also generates a completion; never complete it here.
        }
        catch (const std::exception& e)
        {
            self.owner.Fail(e.what());
        }
        catch (...)
        {
            self.owner.Fail("LSP asynchronous worker failed");
        }
    }
    void Start()
    {
        if (coroutine)
        {
            read.continuation = Loop(true);
            write.continuation = Loop(false);
        }
        read.work = CreateThreadpoolWork(Work, this, nullptr);
        write.work = CreateThreadpoolWork(Work, this, nullptr);
        read.io = CreateThreadpoolIo(owner.output, Completed, this, nullptr);
        write.io = CreateThreadpoolIo(owner.input, Completed, this, nullptr);
        if (!read.work || !write.work || !read.io || !write.io)
        {
            throw std::runtime_error("Cannot create LSP pool I/O");
        }
        SubmitThreadpoolWork(read.work);
    }
    ~Async()
    {
        {
            std::scoped_lock lock(read.gate, write.gate);
            if (owner.input)
            {
                CancelIoEx(owner.input, nullptr);
            }
            if (owner.output)
            {
                CancelIoEx(owner.output, nullptr);
            }
        }
        for (auto* direction : {&read, &write})
        {
            if (direction->io)
            {
                WaitForThreadpoolIoCallbacks(direction->io, FALSE);
            }
        }
        for (auto* direction : {&read, &write})
        {
            if (direction->work)
            {
                WaitForThreadpoolWorkCallbacks(direction->work, TRUE);
                CloseThreadpoolWork(direction->work);
            }
            if (direction->io)
            {
                CloseThreadpoolIo(direction->io);
            }
        }
    }
};

namespace
{
void NamedPipe(HANDLE& parent, HANDLE& child, bool inbound)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        throw std::runtime_error("Cannot query LSP pipe user");
    }
    DWORD length = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &length);
    std::vector<unsigned char> storage;
    try
    {
        storage.resize(length);
    }
    catch (...)
    {
        CloseHandle(token);
        throw;
    }
    const BOOL queried = GetTokenInformation(token, TokenUser, storage.data(), length, &length);
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!queried || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(storage.data())->User.Sid, &sid))
    {
        throw std::runtime_error("Cannot identify LSP pipe user");
    }
    std::wstring acl;
    try
    {
        acl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + std::wstring(sid) + L")";
    }
    catch (...)
    {
        LocalFree(sid);
        throw;
    }
    LocalFree(sid);
    static std::atomic<unsigned long long> serial{0};
    const auto name = LR"(\\.\pipe\MultiPad4-LSP-)" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                      std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(serial++);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    {
        throw std::runtime_error("Cannot secure LSP pipe");
    }
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    parent = CreateNamedPipeW(
        name.c_str(),
        (inbound ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, &security);
    LocalFree(descriptor);
    if (parent == INVALID_HANDLE_VALUE)
    {
        parent = nullptr;
        throw std::runtime_error("Cannot create LSP named pipe");
    }
    SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
    child = CreateFileW(name.c_str(), inbound ? GENERIC_WRITE : GENERIC_READ, 0, &inherited, OPEN_EXISTING, 0, nullptr);
    if (child == INVALID_HANDLE_VALUE)
    {
        child = nullptr;
        throw std::runtime_error("Cannot connect LSP named pipe");
    }
    // A preconnected client needs no pending ConnectNamedPipe operation.
    OVERLAPPED connect{};
    if (ConnectNamedPipe(parent, &connect) || GetLastError() != ERROR_PIPE_CONNECTED)
    {
        CancelIoEx(parent, &connect);
        DWORD ignored = 0;
        GetOverlappedResult(parent, &connect, &ignored, TRUE);
        throw std::runtime_error("Unexpected LSP pipe connection");
    }
    ULONG client = 0;
    if (!GetNamedPipeClientProcessId(parent, &client) || client != GetCurrentProcessId())
    {
        throw std::runtime_error("LSP pipe client identity mismatch");
    }
}
} // namespace

void Transport::Receive(Decoder& decoder, const char* bytes, DWORD count)
{
    bool notify = false;
    decoder.Feed({bytes, count},
                 [this, &notify](Json value, size_t size)
                 {
                     std::lock_guard lock(mutex);
                     if (incoming.size() >= MaxIncomingMessages || size > MaxMessage - received)
                     {
                         throw std::runtime_error("LSP receive queue overflow");
                     }
                     received += size;
                     const bool wasEmpty = incoming.empty();
                     incoming.push_back(std::move(value));
                     if (wasEmpty)
                     {
                         SetEvent(wakeEvent);
                         notify = true;
                     }
                 });
    if (notify)
    {
        Notify();
    }
}

void Transport::Fail(const char* message)
{
    bool notify = false;
    {
        std::lock_guard lock(mutex);
        if (failure.empty())
        {
            failure = message;
            notify = true;
        }
        stopped = true;
        if (wakeEvent)
        {
            SetEvent(wakeEvent);
        }
    }
    wake.notify_all();
    if (notify)
    {
        Notify();
    }
}

Transport::Transport(const std::wstring& command, const std::filesystem::path& root,
                     const std::filesystem::path& stderrFile, std::function<void()> wakeCallback)
    : onWake(std::move(wakeCallback))
{
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE childIn = nullptr, childOut = nullptr, nullError = INVALID_HANDLE_VALUE;
    PROCESS_INFORMATION pi{};
    try
    {
        wakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!wakeEvent)
        {
            throw std::runtime_error("Cannot create LSP wake event");
        }
        wchar_t backend[16]{};
        const DWORD backendLength = GetEnvironmentVariableW(L"MULTIPAD4_LSP_IO", backend, 16);
        const bool coroutine = backendLength == 9 && std::wstring_view(backend) == L"coroutine";
        if (coroutine || (backendLength == 8 && std::wstring_view(backend) == L"callback"))
        {
            retirement = std::make_unique<Retirement>(*this);
            async = std::make_unique<Async>(*this, coroutine);
            NamedPipe(input, childIn, false);
            NamedPipe(output, childOut, true);
        }
        else if (!CreatePipe(&childIn, &input, &security, 0) || !CreatePipe(&output, &childOut, &security, 0) ||
                 !SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0) ||
                 !SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0))
        {
            throw std::runtime_error("Cannot create LSP pipes");
        }
        nullError = CreateFileW(stderrFile.empty() ? L"NUL" : stderrFile.c_str(), GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &security,
                                stderrFile.empty() ? OPEN_EXISTING : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nullError == INVALID_HANDLE_VALUE)
        {
            throw std::runtime_error("Cannot open LSP stderr");
        }
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        {
            throw std::runtime_error("Cannot create LSP process job");
        }
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes))
        {
            throw std::runtime_error("Cannot initialize LSP process attributes");
        }
        HANDLE handles[]{childIn, childOut, nullError};
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = childIn;
        startup.StartupInfo.hStdOutput = childOut;
        startup.StartupInfo.hStdError = nullError;
        startup.lpAttributeList = attributes;
        auto line = command;
        const bool attributesOk = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                                            sizeof(handles), nullptr, nullptr) != FALSE;
        const bool created =
            attributesOk && CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                           CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                           root.c_str(), &startup.StartupInfo, &pi);
        DeleteProcThreadAttributeList(attributes);
        if (!created)
        {
            throw std::runtime_error("Cannot start language server. Check LSPClient.json and PATH.");
        }
        process = pi.hProcess;
        if (!AssignProcessToJobObject(job, process))
        {
            throw std::runtime_error("Cannot assign LSP process job");
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        pi.hThread = nullptr;
        CloseHandle(childIn);
        childIn = nullptr;
        CloseHandle(childOut);
        childOut = nullptr;
        CloseHandle(nullError);
        nullError = INVALID_HANDLE_VALUE;
        if (async)
        {
            async->Start();
            return;
        }
        reader = std::thread(
            [this]
            {
                try
                {
                    Decoder decoder;
                    std::vector<char> bytes(ReadBufferSize);
                    DWORD count;
                    while (!stopped &&
                           ReadFile(output, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count)
                    {
                        Receive(decoder, bytes.data(), count);
                    }
                    if (!stopped)
                    {
                        Fail("Language server disconnected");
                    }
                }
                catch (const std::exception& e)
                {
                    Fail(e.what());
                }
            });
        writer = std::thread(
            [this]
            {
                for (;;)
                {
                    Json value;
                    {
                        std::unique_lock lock(mutex);
                        wake.wait(lock,
                                  [this]
                                  {
                                      return stopped || !outgoing.empty();
                                  });
                        if (stopped)
                        {
                            return;
                        }
                        value = std::move(outgoing.front().value);
                        queued -= outgoing.front().estimatedBytes;
                        outgoing.pop_front();
                    }
                    std::string message;
                    try
                    {
                        message = Frame(value);
                    }
                    catch (const std::exception& e)
                    {
                        Fail(e.what());
                        return;
                    }
                    size_t done = 0;
                    while (done < message.size() && !stopped)
                    {
                        DWORD count = 0;
                        if (!WriteFile(input, message.data() + done, static_cast<DWORD>(message.size() - done), &count,
                                       nullptr) ||
                            !count)
                        {
                            Fail("Cannot write to language server");
                            return;
                        }
                        done += count;
                    }
                }
            });
    }
    catch (...)
    {
        {
            std::lock_guard lock(mutex);
            stopped = true;
            if (wakeEvent)
            {
                SetEvent(wakeEvent);
            }
        }
        wake.notify_all();
        if (job)
        {
            TerminateJobObject(job, 1);
        }
        if (process)
        {
            TerminateProcess(process, 1);
        }
        if (pi.hThread)
        {
            CloseHandle(pi.hThread);
        }
        async.reset();
        if (reader.joinable())
        {
            reader.join();
        }
        if (writer.joinable())
        {
            writer.join();
        }
        for (HANDLE h : {childIn, childOut, nullError, input, output, process, job, wakeEvent})
        {
            if (h && h != INVALID_HANDLE_VALUE)
            {
                CloseHandle(h);
            }
        }
        throw;
    }
}

Transport::~Transport()
{
    {
        std::lock_guard lock(mutex);
        stopped = true;
        if (wakeEvent)
        {
            SetEvent(wakeEvent);
        }
    }
    wake.notify_all();
    // Closing all server pipe ends releases blocked I/O on every thread backend.
    if (job)
    {
        TerminateJobObject(job, 0);
    }
    async.reset();
    if (reader.joinable())
    {
        reader.join();
    }
    if (writer.joinable())
    {
        writer.join();
    }
    for (HANDLE h : {input, output, process, job, wakeEvent})
    {
        if (h)
        {
            CloseHandle(h);
        }
    }
}

void Transport::Send(Json value)
{
    const size_t estimatedBytes = EstimateJsonBytes(value);
    bool notify = false;
    {
        std::lock_guard lock(mutex);
        if (stopped)
        {
            throw std::runtime_error(failure.empty() ? "LSP transport stopped" : failure);
        }
        if (outgoing.size() >= MaxOutgoingMessages || estimatedBytes > MaxMessage - queued)
        {
            throw std::runtime_error("LSP send queue overflow");
        }
        notify = outgoing.empty();
        queued += estimatedBytes;
        outgoing.push_back({std::move(value), estimatedBytes});
    }
    if (async)
    {
        if (notify)
        {
            SubmitThreadpoolWork(async->write.work);
        }
    }
    else
    {
        wake.notify_one();
    }
}

std::deque<Json> Transport::Poll()
{
    std::lock_guard lock(mutex);
    received = 0;
    if (failure.empty() && wakeEvent)
    {
        ResetEvent(wakeEvent);
    }
    return std::exchange(incoming, {});
}

std::string Transport::Error()
{
    std::lock_guard lock(mutex);
    if (failure.empty())
    {
        return {};
    }
    DWORD code = STILL_ACTIVE;
    if (GetExitCodeProcess(process, &code) && code != STILL_ACTIVE)
    {
        char suffix[64];
        snprintf(suffix, sizeof(suffix), " (server exit code 0x%08lX)", code);
        return failure + suffix;
    }
    return failure;
}
} // namespace lsp
