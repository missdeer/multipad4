#include <windows.h>
DWORD WINAPI FinalPathDuringReplacement(HANDLE file, LPWSTR path, DWORD capacity, DWORD flags);
#define GetFinalPathNameByHandleW FinalPathDuringReplacement
#include "../src/IniStore.cpp" // NOLINT(bugprone-suspicious-include): exercise the private transaction lock.
#undef GetFinalPathNameByHandleW
#include <cstdio>
#include <future>
#include <stdexcept>

std::filesystem::path replacementTarget;
bool replaceDuringFinalPath = false;

DWORD WINAPI FinalPathDuringReplacement(HANDLE file, LPWSTR path, DWORD capacity, DWORD flags) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (replaceDuringFinalPath && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        replaceDuringFinalPath = false;
        const auto renamed = std::filesystem::path(replacementTarget.native() + L"~RF-test.TMP");
        if (!MoveFileExW(replacementTarget.c_str(), renamed.c_str(), 0) ||
            !CopyFileW(renamed.c_str(), replacementTarget.c_str(), FALSE))
            throw std::runtime_error("Cannot simulate replacement during path resolution");
    }
    return GetFinalPathNameByHandleW(file, path, capacity, flags);
}

int main() try {
    const auto directory = std::filesystem::temp_directory_path() /
                           (L"MultiPad4-ini-transaction-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto path = directory / L"LongProfileSettings.ini";
    auto require = [](bool condition) {
        if (!condition) throw std::runtime_error("INI transaction assertion failed");
    };
    ini::IniDocument initial;
    initial.SetRaw(L"Test", L"First", L"before");
    const auto pathKey = ini::ResolveDirectoryMutexName(path);
    require(ini::WriteIniFileAtomic(path, initial.SerializeUtf16LE()));
    require(ini::ResolveDirectoryMutexName(path) == pathKey);
    replacementTarget = path;
    replaceDuringFinalPath = true;
    const auto duringReplacement = ini::ResolveDirectoryMutexName(path);
    replaceDuringFinalPath = false;
    require(duringReplacement == pathKey);
    wchar_t shortPath[32768];
    const auto shortLength = GetShortPathNameW(path.c_str(), shortPath, _countof(shortPath));
    require(shortLength && shortLength < _countof(shortPath));
    require(ini::ResolveDirectoryMutexName(shortPath) == pathKey);
    const auto intermediate = directory / L"LongProfileSettings.ini~RF-test.TMP";
    require(MoveFileExW(path.c_str(), intermediate.c_str(), 0) != FALSE);
    const auto missingLeafKey = ini::ResolveDirectoryMutexName(shortPath);
    require(MoveFileExW(intermediate.c_str(), path.c_str(), 0) != FALSE);
    require(missingLeafKey == pathKey);
    auto upperPath = path.native();
    std::transform(upperPath.begin(), upperPath.end(), upperPath.begin(), towupper);
    require(ini::ResolveDirectoryMutexName(upperPath) == pathKey);
    const auto alias = std::filesystem::path(directory.native() + L"-alias");
    if (CreateSymbolicLinkW(alias.c_str(), directory.c_str(),
                            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        const bool sameKey = ini::ResolveDirectoryMutexName(alias / path.filename()) == pathKey;
        require(RemoveDirectoryW(alias.c_str()) != FALSE);
        require(sameKey);
    } else {
        fprintf(stderr, "Directory symlink alias check skipped: Win32 error %lu\n", GetLastError());
    }
    const std::filesystem::path workerPath(shortPath);
    std::future<bool> second;
    {
        ini::ScopedIniMutex first(path);
        require(first.IsOwned());
        initial.SetRaw(L"Test", L"First", L"published");
        require(ini::WriteIniFileAtomic(path, initial.SerializeUtf16LE()));
        auto blocked = std::async(std::launch::async, [&pathKey] {
            HANDLE probe = CreateMutexW(nullptr, FALSE, pathKey.c_str());
            if (!probe) return false;
            const auto wait = WaitForSingleObject(probe, 0);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) ReleaseMutex(probe);
            CloseHandle(probe);
            return wait == WAIT_TIMEOUT;
        });
        require(blocked.get());
        second = std::async(std::launch::async, [&workerPath] {
            ini::PendingChanges pending;
            pending.SetRaw(L"Test", L"Second", L"preserved");
            return ini::IniStore::CommitMutations(workerPath, pending);
        });
    }
    require(second.get());
    ini::IniDocument result;
    require(ini::IniDocument::LoadFromFile(path, result) == ini::IniDocument::LoadStatus::Loaded);
    require(result.GetRaw(L"Test", L"First") == L"published");
    require(result.GetRaw(L"Test", L"Second") == L"preserved");
    std::filesystem::remove_all(directory);
    return 0;
} catch (const std::exception& error) {
    fprintf(stderr, "%s\n", error.what());
    return 1;
}
