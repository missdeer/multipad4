#include "Blame.h"
#include "FileIO.h"
#include <algorithm>
#include <charconv>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace blame
{
namespace
{
struct Handle
{
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) noexcept : value(h)
    {
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr))
    {
    }
    Handle& operator=(Handle&& other) noexcept
    {
        if (this != &other)
        {
            Close();
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    ~Handle()
    {
        Close();
    }
    void Close() noexcept
    {
        if (value && value != INVALID_HANDLE_VALUE)
        {
            CloseHandle(value);
            value = nullptr;
        }
    }
};
struct ProcAttrGuard
{
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    ~ProcAttrGuard()
    {
        if (list)
        {
            DeleteProcThreadAttributeList(list);
        }
    }
};
std::wstring Quote(std::wstring_view text)
{
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : text)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(slashes * (c == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (c == L'"')
        {
            result += L'\\';
        }
        result += c;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
struct GitPathCache
{
    std::mutex mutex;
    std::wstring pathEnv;
    std::wstring executable;
    bool valid = false;
} gitPathCache;

std::wstring CurrentPathEnv()
{
    const DWORD length = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!length)
    {
        return {};
    }
    std::wstring paths(length, L'\0');
    const DWORD written = GetEnvironmentVariableW(L"PATH", paths.data(), length);
    if (!written || written >= length)
    {
        return {};
    }
    paths.resize(written);
    return paths;
}

std::wstring ResolveGitExecutable()
{
    const auto paths = CurrentPathEnv();
    if (paths.empty())
    {
        throw std::runtime_error("Git executable not found in PATH");
    }
    {
        std::lock_guard lock(gitPathCache.mutex);
        if (gitPathCache.valid && gitPathCache.pathEnv == paths &&
            GetFileAttributesW(gitPathCache.executable.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            return gitPathCache.executable;
        }
    }
    wchar_t executable[32768]{};
    if (!SearchPathW(paths.c_str(), L"git.exe", nullptr, _countof(executable), executable, nullptr))
    {
        std::lock_guard lock(gitPathCache.mutex);
        gitPathCache.valid = false;
        gitPathCache.executable.clear();
        throw std::runtime_error("Git executable not found in PATH");
    }
    std::lock_guard lock(gitPathCache.mutex);
    gitPathCache.pathEnv = paths;
    gitPathCache.executable = executable;
    gitPathCache.valid = true;
    return gitPathCache.executable;
}

bool IsUtf16Encoding(files::Encoding encoding)
{
    return encoding == files::Encoding::Utf16LE || encoding == files::Encoding::Utf16BE ||
           encoding == files::Encoding::Utf16LEPlain || encoding == files::Encoding::Utf16BEPlain;
}

void ValidateNoCrOnly(std::string_view utf8)
{
    for (size_t i = 0; i < utf8.size(); ++i)
    {
        if (utf8[i] == '\r' && (i + 1 == utf8.size() || utf8[i + 1] != '\n'))
        {
            throw std::runtime_error(
                "Git blame is unavailable for CR-only line endings: Git byte lines do not match editor lines");
        }
    }
}

void ValidateDiskFileNoCrOnly(const std::filesystem::path& path)
{
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE)
    {
        throw std::runtime_error("Cannot open file for Git blame");
    }
    char buffer[65536];
    DWORD read = 0;
    bool trailingCr = false;
    while (ReadFile(file.value, buffer, sizeof(buffer), &read, nullptr) && read)
    {
        for (DWORD i = 0; i < read; ++i)
        {
            if (trailingCr)
            {
                if (buffer[i] != '\n')
                {
                    throw std::runtime_error(
                        "Git blame is unavailable for CR-only line endings: Git byte lines do not match editor lines");
                }
                trailingCr = false;
            }
            if (buffer[i] == '\r')
            {
                if (i + 1 < read)
                {
                    if (buffer[i + 1] != '\n')
                    {
                        throw std::runtime_error("Git blame is unavailable for CR-only line endings: Git byte lines do "
                                                 "not match editor lines");
                    }
                    ++i;
                }
                else
                {
                    trailingCr = true;
                }
            }
        }
    }
    if (trailingCr)
    {
        throw std::runtime_error(
            "Git blame is unavailable for CR-only line endings: Git byte lines do not match editor lines");
    }
}
} // namespace

void InvalidateGitCache()
{
    std::lock_guard lock(gitPathCache.mutex);
    gitPathCache.valid = false;
    gitPathCache.pathEnv.clear();
    gitPathCache.executable.clear();
}

bool IsHash(std::string_view hash)
{
    return (hash.size() == 40 || hash.size() == 64) && std::all_of(hash.begin(), hash.end(),
                                                                   [](char c)
                                                                   {
                                                                       return (c >= '0' && c <= '9') ||
                                                                              (c >= 'a' && c <= 'f');
                                                                   });
}

Data Parse(std::string_view text)
{
    Data result;
    if (text.size() > 4096)
    {
        result.lines.reserve(text.size() / 64);
    }
    std::string hash;
    Commit* currentCommit = nullptr;
    bool header = true;
    while (!text.empty())
    {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        if (header)
        {
            const auto space = line.find(' ');
            if (space == line.npos || !IsHash(line.substr(0, space)))
            {
                throw std::runtime_error("Invalid Git blame header");
            }
            hash.assign(line.substr(0, space));
            auto [it, inserted] = result.commits.try_emplace(hash);
            if (inserted)
            {
                it->second.hash = hash;
            }
            currentCommit = &it->second;
            header = false;
        }
        else if (line.starts_with('\t'))
        {
            result.lines.push_back(hash);
            header = true;
        }
        else if (currentCommit)
        {
            if (line.starts_with("author "))
            {
                currentCommit->author = line.substr(7);
            }
            else if (line.starts_with("author-mail "))
            {
                currentCommit->mail = line.substr(12);
            }
            else if (line.starts_with("summary "))
            {
                currentCommit->summary = line.substr(8);
            }
            else if (line.starts_with("author-time "))
            {
                const auto value = line.substr(12);
                if (std::from_chars(value.data(), value.data() + value.size(), currentCommit->time).ec != std::errc{})
                {
                    throw std::runtime_error("Invalid Git author time");
                }
            }
        }
    }
    if (!header)
    {
        throw std::runtime_error("Truncated Git blame output");
    }
    return result;
}

std::string Git(const std::filesystem::path& directory, const std::vector<std::wstring>& arguments,
                const std::atomic<unsigned>& generation, unsigned expected, std::string_view stdinData,
                HANDLE cancelEvent)
{
    auto isCancelled = [&]() -> bool
    {
        return generation.load(std::memory_order_acquire) != expected ||
               (cancelEvent && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0);
    };
    if (isCancelled())
    {
        throw std::runtime_error("Git query cancelled");
    }

    std::wstring executable = ResolveGitExecutable();
    auto buildCommand = [&](const std::wstring& exe)
    {
        std::wstring command = Quote(exe) + L" --no-pager -c core.quotePath=false";
        for (const auto& argument : arguments)
        {
            command += L" " + Quote(argument);
        }
        return command;
    };

    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle output, childOut, errPipe, childErr, inPipe, childIn, nullIn, stdoutDone, stderrDone, job;
    std::atomic<HANDLE> stdinThreadHandle{nullptr};
    if (!CreatePipe(&output.value, &childOut.value, &security, 0) ||
        !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0) ||
        !CreatePipe(&errPipe.value, &childErr.value, &security, 0) ||
        !SetHandleInformation(errPipe.value, HANDLE_FLAG_INHERIT, 0))
    {
        throw std::runtime_error("Cannot create Git output pipe");
    }
    if (!stdinData.empty())
    {
        if (!CreatePipe(&childIn.value, &inPipe.value, &security, 0) ||
            !SetHandleInformation(inPipe.value, HANDLE_FLAG_INHERIT, 0))
        {
            throw std::runtime_error("Cannot create Git input pipe");
        }
    }
    else
    {
        nullIn.value =
            CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);
        if (nullIn.value == INVALID_HANDLE_VALUE)
        {
            throw std::runtime_error("Cannot open NUL for Git stdin");
        }
    }
    stdoutDone.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    stderrDone.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stdoutDone.value || !stderrDone.value)
    {
        throw std::runtime_error("Cannot create Git completion event");
    }

    job.value = CreateJobObjectW(nullptr, nullptr);
    if (job.value)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        {
            job.Close();
        }
    }

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size))
    {
        throw std::runtime_error("Cannot initialize Git process");
    }
    ProcAttrGuard attrGuard{attributes};
    HANDLE stdinChild = !stdinData.empty() ? childIn.value : nullIn.value;
    HANDLE inherited[]{stdinChild, childOut.value, childErr.value};
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = stdinChild;
    startup.StartupInfo.hStdOutput = childOut.value;
    startup.StartupInfo.hStdError = childErr.value;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION pi{};
    const bool attrOk = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                  sizeof(inherited), nullptr, nullptr) != FALSE;
    std::wstring command = buildCommand(executable);
    bool ok = attrOk && CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                       directory.c_str(), &startup.StartupInfo, &pi);
    DWORD createError = ok ? 0 : GetLastError();
    if (!ok && attrOk && (createError == ERROR_FILE_NOT_FOUND || createError == ERROR_PATH_NOT_FOUND))
    {
        InvalidateGitCache();
        executable = ResolveGitExecutable();
        command = buildCommand(executable);
        ok = CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                            directory.c_str(), &startup.StartupInfo, &pi);
    }
    DeleteProcThreadAttributeList(attributes);
    attrGuard.list = nullptr;
    if (!ok)
    {
        throw std::runtime_error("Cannot start Git");
    }

    Handle process{pi.hProcess}, thread{pi.hThread};
    const bool jobAssigned = job.value && AssignProcessToJobObject(job.value, process.value) != FALSE;
    ResumeThread(thread.value);
    thread.Close();
    childOut.Close();
    childErr.Close();
    childIn.Close();
    nullIn.Close();

    std::string result;
    std::mutex stderrMutex;
    std::string stderrText;
    bool stdoutOverflow = false;
    std::jthread stdinWriter, stderrReader, stdoutReader;

    auto terminateChild = [&]() noexcept
    {
        if (jobAssigned)
        {
            TerminateJobObject(job.value, 1);
        }
        TerminateProcess(process.value, 1);
    };

    try
    {
        if (!stdinData.empty())
        {
            stdinWriter = std::jthread(
                [&, writerPipe = std::move(inPipe)]() mutable
                {
                    HANDLE duplicated = nullptr;
                    if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &duplicated, 0,
                                        FALSE, DUPLICATE_SAME_ACCESS))
                    {
                        stdinThreadHandle.store(duplicated, std::memory_order_release);
                    }
                    size_t done = 0;
                    while (done < stdinData.size() && !isCancelled())
                    {
                        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(65536, stdinData.size() - done));
                        DWORD written = 0;
                        if (!WriteFile(writerPipe.value, stdinData.data() + done, chunk, &written, nullptr) || !written)
                        {
                            break;
                        }
                        done += written;
                    }
                    writerPipe.Close();
                });
        }
        stderrReader = std::jthread(
            [&]
            {
                char buffer[4096];
                DWORD read = 0;
                while (ReadFile(errPipe.value, buffer, sizeof(buffer), &read, nullptr) && read)
                {
                    std::lock_guard lock(stderrMutex);
                    if (stderrText.size() < 8192)
                    {
                        const size_t take = std::min<size_t>(read, 8192 - stderrText.size());
                        stderrText.append(buffer, take);
                    }
                }
                SetEvent(stderrDone.value);
            });
        stdoutReader = std::jthread(
            [&]
            {
                char buffer[65536];
                DWORD read = 0;
                while (ReadFile(output.value, buffer, sizeof(buffer), &read, nullptr) && read)
                {
                    if (result.size() + read > 64 * 1024 * 1024)
                    {
                        stdoutOverflow = true;
                        break;
                    }
                    result.append(buffer, read);
                }
                SetEvent(stdoutDone.value);
            });

        const auto deadline = GetTickCount64() + 15000;
        for (;;)
        {
            if (isCancelled())
            {
                throw std::runtime_error("Git query cancelled or timed out");
            }
            const auto now = GetTickCount64();
            if (now >= deadline)
            {
                throw std::runtime_error("Git query cancelled or timed out");
            }
            const DWORD remaining = static_cast<DWORD>(deadline - now);
            HANDLE waitHandles[2]{stdoutDone.value, cancelEvent};
            const DWORD handleCount = cancelEvent ? 2u : 1u;
            const DWORD slice = cancelEvent ? remaining : std::min<DWORD>(remaining, 50);
            const DWORD waited = WaitForMultipleObjects(handleCount, waitHandles, FALSE, slice);
            if (waited == WAIT_OBJECT_0)
            {
                break;
            }
            if (cancelEvent && waited == WAIT_OBJECT_0 + 1)
            {
                throw std::runtime_error("Git query cancelled or timed out");
            }
            if (waited == WAIT_FAILED)
            {
                throw std::runtime_error("Git wait failed");
            }
        }

        if (stdoutOverflow)
        {
            throw std::runtime_error("Git output exceeds 64 MiB");
        }
        if (isCancelled())
        {
            throw std::runtime_error("Git query cancelled or timed out");
        }

        const auto now = GetTickCount64();
        const DWORD procWait = now < deadline ? static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 2000)) : 0;
        DWORD exit = 1;
        const bool procExited = WaitForSingleObject(process.value, procWait) == WAIT_OBJECT_0;
        if (!procExited || !GetExitCodeProcess(process.value, &exit) || exit)
        {
            if (procExited)
            {
                WaitForSingleObject(stderrDone.value, 200);
            }
            std::string errCopy;
            {
                std::lock_guard lock(stderrMutex);
                errCopy = stderrText;
            }
            while (!errCopy.empty() && (errCopy.back() == '\n' || errCopy.back() == '\r'))
            {
                errCopy.pop_back();
            }
            if (!errCopy.empty())
            {
                throw std::runtime_error("Git query failed (" + errCopy + ")");
            }
            throw std::runtime_error("Git query failed (file may be untracked or outside a repository)");
        }
    }
    catch (...)
    {
        terminateChild();
        if (HANDLE threadHandle = stdinThreadHandle.load(std::memory_order_acquire))
        {
            CancelSynchronousIo(threadHandle);
        }
        CancelIoEx(output.value, nullptr);
        CancelIoEx(errPipe.value, nullptr);
        if (stdinWriter.joinable())
        {
            stdinWriter.join();
        }
        if (HANDLE threadHandle = stdinThreadHandle.exchange(nullptr, std::memory_order_acq_rel))
        {
            CloseHandle(threadHandle);
        }
        if (stdoutReader.joinable())
        {
            stdoutReader.join();
        }
        if (stderrReader.joinable())
        {
            stderrReader.join();
        }
        WaitForSingleObject(process.value, 1000);
        throw;
    }
    if (stdinWriter.joinable())
    {
        stdinWriter.join();
    }
    if (HANDLE threadHandle = stdinThreadHandle.exchange(nullptr, std::memory_order_acq_rel))
    {
        CloseHandle(threadHandle);
    }
    if (stdoutReader.joinable())
    {
        stdoutReader.join();
    }
    if (stderrReader.joinable())
    {
        stderrReader.join();
    }
    return result;
}

Details LoadDetails(const std::filesystem::path& directory, const std::string& hash,
                    const std::atomic<unsigned>& generation, unsigned expected, HANDLE cancelEvent)
{
    if (!IsHash(hash))
    {
        throw std::runtime_error("Invalid Git commit hash");
    }
    const auto text = Git(directory,
                          {L"show", L"--no-ext-diff", L"--no-textconv", L"--no-renames", L"--no-show-signature",
                           L"--encoding=UTF-8", L"--format=%aD%x00%B%x00", L"--numstat", files::FromUtf8(hash), L"--"},
                          generation, expected, {}, cancelEvent);
    const auto first = text.find('\0'), second = first == text.npos ? text.npos : text.find('\0', first + 1);
    if (second == text.npos)
    {
        throw std::runtime_error("Invalid Git commit details");
    }
    Details details{text.substr(0, first), text.substr(first + 1, second - first - 1), text.substr(second + 1)};
    while (!details.message.empty() && (details.message.back() == '\n' || details.message.back() == '\r'))
    {
        details.message.pop_back();
    }
    while (!details.stats.empty() && (details.stats.front() == '\n' || details.stats.front() == '\r'))
    {
        details.stats.erase(0, 1);
    }
    return details;
}

Data Load(const std::filesystem::path& path, const files::Text& contents, const std::atomic<unsigned>& generation,
          unsigned expected, HANDLE cancelEvent)
{
    if (IsUtf16Encoding(contents.encoding))
    {
        throw std::runtime_error(
            "Git blame is unavailable for UTF-16 documents: Git byte lines do not match editor lines");
    }
    ValidateNoCrOnly(contents.utf8);
    const auto bytes = files::Encode(contents);
    return Parse(
        Git(path.parent_path(),
            {L"blame", L"--porcelain", L"--encoding=UTF-8", L"--contents", L"-", L"--", path.filename().wstring()},
            generation, expected, bytes, cancelEvent));
}

Data LoadFromDisk(const std::filesystem::path& path, files::Encoding encoding, const std::atomic<unsigned>& generation,
                  unsigned expected, HANDLE cancelEvent)
{
    if (IsUtf16Encoding(encoding))
    {
        throw std::runtime_error(
            "Git blame is unavailable for UTF-16 documents: Git byte lines do not match editor lines");
    }
    ValidateDiskFileNoCrOnly(path);
    return Parse(Git(path.parent_path(),
                     {L"blame", L"--porcelain", L"--encoding=UTF-8", L"--", path.filename().wstring()}, generation,
                     expected, {}, cancelEvent));
}
} // namespace blame
