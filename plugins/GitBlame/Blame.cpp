#include "Blame.h"
#include "FileIO.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <stdexcept>

namespace blame {
namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};
std::wstring Quote(std::wstring_view text) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : text) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        result.append(slashes * (c == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (c == L'"') result += L'\\';
        result += c;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
} // namespace
bool IsHash(std::string_view hash) {
    return (hash.size() == 40 || hash.size() == 64) && std::all_of(hash.begin(), hash.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
Data Parse(std::string_view text) {
    Data result;
    std::string hash;
    bool header = true;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        if (header) {
            const auto space = line.find(' ');
            if (space == line.npos || !IsHash(line.substr(0, space)))
                throw std::runtime_error("Invalid Git blame header");
            hash = line.substr(0, space);
            result.commits[hash].hash = hash;
            header = false;
        } else if (line.starts_with('\t')) {
            result.lines.push_back(hash);
            header = true;
        } else {
            auto& commit = result.commits.at(hash);
            if (line.starts_with("author "))
                commit.author = line.substr(7);
            else if (line.starts_with("author-mail "))
                commit.mail = line.substr(12);
            else if (line.starts_with("summary "))
                commit.summary = line.substr(8);
            else if (line.starts_with("author-time ")) {
                const auto value = line.substr(12);
                if (std::from_chars(value.data(), value.data() + value.size(), commit.time).ec != std::errc{})
                    throw std::runtime_error("Invalid Git author time");
            }
        }
    }
    if (!header) throw std::runtime_error("Truncated Git blame output");
    return result;
}
std::string Git(const std::filesystem::path& directory, const std::vector<std::wstring>& arguments,
                const std::atomic<unsigned>& generation, unsigned expected) {
    const DWORD length = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring paths(length, L'\0');
    GetEnvironmentVariableW(L"PATH", paths.data(), length);
    wchar_t executable[32768]{};
    if (!length || !SearchPathW(paths.c_str(), L"git.exe", nullptr, _countof(executable), executable, nullptr))
        throw std::runtime_error("Git executable not found in PATH");
    std::wstring command = Quote(executable) + L" --no-pager -c core.quotePath=false";
    for (const auto& argument : arguments)
        command += L" " + Quote(argument);
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle output, childOut, null;
    if (!CreatePipe(&output.value, &childOut.value, &security, 0) ||
        !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0))
        throw std::runtime_error("Cannot create Git output pipe");
    null.value = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                             OPEN_EXISTING, 0, nullptr);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size))
        throw std::runtime_error("Cannot initialize Git process");
    HANDLE inherited[]{childOut.value, null.value};
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = null.value;
    startup.StartupInfo.hStdOutput = childOut.value;
    startup.StartupInfo.hStdError = null.value;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION pi{};
    const bool ok = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                              sizeof(inherited), nullptr, nullptr) &&
                    CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, directory.c_str(),
                                   &startup.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attributes);
    if (!ok) throw std::runtime_error("Cannot start Git");
    Handle process{pi.hProcess}, thread{pi.hThread};
    CloseHandle(childOut.value);
    childOut.value = nullptr;
    std::string result;
    const auto deadline = GetTickCount64() + 15000;
    try {
        for (;;) {
            if (generation != expected || GetTickCount64() > deadline)
                throw std::runtime_error("Git query cancelled or timed out");
            DWORD available = 0;
            if (!PeekNamedPipe(output.value, nullptr, 0, nullptr, &available, nullptr)) break;
            if (available) {
                char buffer[16384];
                DWORD read = 0;
                if (!ReadFile(output.value, buffer, std::min<DWORD>(available, sizeof(buffer)), &read, nullptr)) break;
                result.append(buffer, read);
                if (result.size() > 64 * 1024 * 1024) throw std::runtime_error("Git output exceeds 64 MiB");
            } else if (WaitForSingleObject(process.value, 10) == WAIT_OBJECT_0) {
                if (!PeekNamedPipe(output.value, nullptr, 0, nullptr, &available, nullptr) || !available) break;
            }
        }
        DWORD exit = 1;
        if (WaitForSingleObject(process.value, 100) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.value, &exit) ||
            exit)
            throw std::runtime_error("Git query failed (file may be untracked or outside a repository)");
    } catch (...) {
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, 1000);
        throw;
    }
    return result;
}
Details LoadDetails(const std::filesystem::path& directory, const std::string& hash,
                    const std::atomic<unsigned>& generation, unsigned expected) {
    if (!IsHash(hash)) throw std::runtime_error("Invalid Git commit hash");
    const auto text = Git(directory,
                          {L"show", L"--no-ext-diff", L"--no-textconv", L"--no-renames", L"--no-show-signature",
                           L"--encoding=UTF-8", L"--format=%aD%x00%B%x00", L"--numstat", files::FromUtf8(hash), L"--"},
                          generation, expected);
    const auto first = text.find('\0'), second = first == text.npos ? text.npos : text.find('\0', first + 1);
    if (second == text.npos) throw std::runtime_error("Invalid Git commit details");
    Details details{text.substr(0, first), text.substr(first + 1, second - first - 1), text.substr(second + 1)};
    while (!details.message.empty() && (details.message.back() == '\n' || details.message.back() == '\r'))
        details.message.pop_back();
    while (!details.stats.empty() && (details.stats.front() == '\n' || details.stats.front() == '\r'))
        details.stats.erase(0, 1);
    return details;
}
Data Load(const std::filesystem::path& path, const files::Text& contents, const std::atomic<unsigned>& generation,
          unsigned expected) {
    if (contents.encoding == files::Encoding::Utf16LE || contents.encoding == files::Encoding::Utf16BE ||
        contents.encoding == files::Encoding::Utf16LEPlain || contents.encoding == files::Encoding::Utf16BEPlain)
        throw std::runtime_error(
            "Git blame is unavailable for UTF-16 documents: Git byte lines do not match editor lines");
    for (size_t i = 0; i < contents.utf8.size(); ++i) {
        if (contents.utf8[i] == '\r' && (i + 1 == contents.utf8.size() || contents.utf8[i + 1] != '\n'))
            throw std::runtime_error(
                "Git blame is unavailable for CR-only line endings: Git byte lines do not match editor lines");
    }
    const auto bytes = files::Encode(contents);
    wchar_t directory[MAX_PATH]{}, name[MAX_PATH]{};
    if (!GetTempPathW(_countof(directory), directory) || !GetTempFileNameW(directory, L"mpb", 0, name))
        throw std::runtime_error("Cannot create Git contents snapshot");
    struct Temp {
        const wchar_t* path;
        ~Temp() { DeleteFileW(path); }
    } temp{name};
    std::ofstream snapshot(std::filesystem::path(name), std::ios::binary | std::ios::trunc);
    snapshot.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    snapshot.close();
    if (!snapshot) throw std::runtime_error("Cannot write Git contents snapshot");
    return Parse(
        Git(path.parent_path(),
            {L"blame", L"--porcelain", L"--encoding=UTF-8", L"--contents", name, L"--", path.filename().wstring()},
            generation, expected));
}
} // namespace blame
