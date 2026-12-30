#include <windows.h>
DWORD WINAPI FinalPathDuringReplacement(HANDLE file, LPWSTR path, DWORD capacity, DWORD flags);
void WINAPI RetryDelay(DWORD milliseconds);
#define GetFinalPathNameByHandleW FinalPathDuringReplacement
#define Sleep RetryDelay
#include "../src/win32/IniStore.cpp" // NOLINT(bugprone-suspicious-include): exercise the private transaction lock.
#undef GetFinalPathNameByHandleW
#undef Sleep
#include <cstdio>
#include <future>
#include <memory>
#include <source_location>
#include <stdexcept>

std::filesystem::path replacementTarget;
bool replaceDuringFinalPath = false;
HANDLE sharingBlocker = INVALID_HANDLE_VALUE;
unsigned retryDelays = 0;

void WINAPI RetryDelay(DWORD milliseconds) {
    ++retryDelays;
    if (sharingBlocker != INVALID_HANDLE_VALUE) {
        CloseHandle(sharingBlocker);
        sharingBlocker = INVALID_HANDLE_VALUE;
    }
    Sleep(milliseconds);
}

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
    auto require = [](bool condition, const std::source_location location = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("INI transaction assertion failed at line " + std::to_string(location.line()));
    };
    const auto numbers = directory / L"Integers.ini";
    constexpr int fallback = 77;
    const auto overlong = std::wstring(251, L'0') + L"12345";
    const auto padded = std::wstring(255, L' ') + L"1";
    const auto quoted = L'"' + padded + L'"';
    const auto clipped = L'"' + std::wstring(251, L' ') + L"12345\"";
    for (const auto* text : {L"0x7FFFFFFF",  L"0x80000000",
                             L"0xFFFFFFFF",  L"0x10000000f",
                             L"-0xff",       L"+0x80",
                             L"2147483647",  L"2147483648",
                             L"4294967295",  L"4294967296",
                             L"4294967297",  L"-1",
                             L"-2147483648", L"-2147483649",
                             L"-4294967297", L"18446744073709551617",
                             L"008",         L"123tail",
                             L"0xG",         L"invalid",
                             L"+",           L"",
                             L"   ",         L"\t -12",
                             L"\v42",        overlong.c_str(),
                             padded.c_str(), quoted.c_str(),
                             clipped.c_str()})
    {
        require(WritePrivateProfileStringW(L"Test", L"Value", text, numbers.c_str()) != FALSE);
        const auto expected = GetPrivateProfileIntW(L"Test", L"Value", fallback, numbers.c_str());
        const auto actual = static_cast<UINT>(ini::ParseProfileInt(ini::ExtractProfileValue(text), fallback));
        if (actual != expected)
        {
            fprintf(stderr, "INI integer '%ls': expected %#x, got %#x\n", text, expected, actual);
        }
        require(actual == expected);
    }
    // MultiPad4 also accepts an uppercase hexadecimal prefix.
    require(ini::ParseProfileInt(L"0XFFFFFFFF", fallback) == -1);
    require(ini::ParseProfileInt(std::wstring_view(L"\0", 1), fallback) == fallback);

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

    // Hold the transaction open at a missing pathname or a partially overwritten stream.
    const auto checkSnapshot = [&](const std::filesystem::path& target, bool missingPath) {
        require(ini::WriteIniFileAtomic(target, initial.SerializeUtf16LE()));
        std::future<std::wstring> reader;
        std::promise<void> started;
        auto ready = started.get_future();
        bool blocked = false;
        {
            ini::ScopedIniMutex writer(target);
            require(writer.IsOwned());
            const auto hidden = std::filesystem::path(target.native() + L".hidden");
            if (missingPath) {
                require(MoveFileExW(target.c_str(), hidden.c_str(), 0) != FALSE);
            } else {
                HANDLE partial = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                             TRUNCATE_EXISTING, 0, nullptr);
                require(partial != INVALID_HANDLE_VALUE);
                require(ini::WriteAllBytes(partial, "[Test]\r\nFirst=partial\r\n"));
                CloseHandle(partial);
            }
            reader = std::async(std::launch::async, [&] {
                ini::IniStore store;
                store.SetPath(target);
                started.set_value();
                return store.GetRaw(L"Test", L"First");
            });
            ready.wait();
            blocked = reader.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
            if (missingPath) require(MoveFileExW(hidden.c_str(), target.c_str(), 0) != FALSE);
            require(ini::WriteIniFileAtomic(target, initial.SerializeUtf16LE()));
        }
        require(reader.get() == L"published");
        require(blocked);
    };
    checkSnapshot(path, true);
    const auto hardLink = directory / L"hardlink.ini";
    require(CreateHardLinkW(hardLink.c_str(), path.c_str(), nullptr) != FALSE);
    checkSnapshot(hardLink, false);
    const auto stream = std::filesystem::path(path.native() + L":settings");
    HANDLE streamFile = CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    require(streamFile != INVALID_HANDLE_VALUE);
    CloseHandle(streamFile);
    checkSnapshot(stream, false);

    const auto checkSharingRetry = [&](const std::filesystem::path& target, DWORD shareMode) {
        sharingBlocker = CreateFileW(target.c_str(), GENERIC_READ, shareMode, nullptr, OPEN_EXISTING, 0, nullptr);
        require(sharingBlocker != INVALID_HANDLE_VALUE);
        retryDelays = 0;
        const bool saved = ini::WriteIniFileAtomic(target, initial.SerializeUtf16LE());
        if (sharingBlocker != INVALID_HANDLE_VALUE) CloseHandle(sharingBlocker);
        sharingBlocker = INVALID_HANDLE_VALUE;
        require(saved && retryDelays > 0 && retryDelays <= 10);
    };
    const auto ordinary = directory / L"ordinary.ini";
    require(ini::WriteIniFileAtomic(ordinary, initial.SerializeUtf16LE()));
    checkSharingRetry(ordinary, FILE_SHARE_READ | FILE_SHARE_WRITE);
    checkSharingRetry(hardLink, FILE_SHARE_READ);
    checkSharingRetry(stream, FILE_SHARE_READ);

    retryDelays = 0;
    require(!ini::RetrySharingViolation([] {
        SetLastError(ERROR_SHARING_VIOLATION);
        return false;
    }));
    require(retryDelays == 10);
    retryDelays = 0;
    require(!ini::RetrySharingViolation([] {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }));
    require(retryDelays == 0);
    HANDLE permanentBlocker = CreateFileW(ordinary.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                          OPEN_EXISTING, 0, nullptr);
    require(permanentBlocker != INVALID_HANDLE_VALUE);
    const bool failedSave = ini::WriteIniFileAtomic(ordinary, "invalid replacement");
    CloseHandle(permanentBlocker);
    require(!failedSave);
    require(ini::IniDocument::LoadFromFile(ordinary, result) == ini::IniDocument::LoadStatus::Loaded);
    require(result.GetRaw(L"Test", L"First") == L"published");
    // A fully sharing reader is compatible with atomic replacement.
    HANDLE compatibleReader =
        CreateFileW(ordinary.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, 0, nullptr);
    require(compatibleReader != INVALID_HANDLE_VALUE);
    retryDelays = 0;
    const bool compatibleSave = ini::WriteIniFileAtomic(ordinary, initial.SerializeUtf16LE());
    CloseHandle(compatibleReader);
    require(compatibleSave && retryDelays == 0);

    initial.SetRaw(L"Test", L"Remove", L"old");
    initial.SetRaw(L"Obsolete", L"Key", L"old");
    require(ini::WriteIniFileAtomic(ordinary, initial.SerializeUtf16LE()));
    ini::IniStore store;
    store.SetPath(ordinary);
    {
        const HANDLE file = CreateFileW(ordinary.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        require(file != INVALID_HANDLE_VALUE);
        const std::unique_ptr<void, decltype(&CloseHandle)> blocker(file, CloseHandle);
        store.SetRaw(L"Test", L"First", L"pending");
        store.DeleteKey(L"Test", L"Remove");
        store.DeleteSection(L"Obsolete");
        store.SetRawIfMissing(L"Test", L"New", L"default");
        store.SetRawIfMissing(L"Test", L"New", L"ignored");
        require(!store.IsLoaded() && store.HasPendingChanges());
    }
    const auto checkPending = [&](const auto& view)
    {
        require(view.GetRaw(L"Test", L"First") == L"pending");
        require(!view.HasKey(L"Test", L"Remove"));
        require(!view.HasSection(L"Obsolete"));
        require(view.GetRaw(L"Test", L"New") == L"default");
    };
    checkPending(store);
    store.InvalidateCache();
    checkPending(store);
    store.SetRaw(L"Test", L"First", L"pending");
    require(store.Commit() && !store.HasPendingChanges());
    store.SetRaw(L"Test", L"First", L"pending");
    require(!store.HasPendingChanges());
    require(ini::IniDocument::LoadFromFile(ordinary, result) == ini::IniDocument::LoadStatus::Loaded);
    checkPending(result);

    for (const auto* key : {L"First", L"Missing"})
    {
        store.DeleteKey(L"Test", key);
        store.SetRawIfMissing(L"Test", key, L"replacement");
        store.SetRawIfMissing(L"Test", key, L"ignored");
        require(store.GetRaw(L"Test", key) == L"replacement");
    }
    store.SetRawIfMissing(L"Test", L"New", L"ignored");
    store.SetRawIfMissing(L"Test", L"Concurrent", L"default");
    store.DeleteSection(L"Other");
    store.SetRawIfMissing(L"Other", L"First", L"rebuilt");

    ini::PendingChanges concurrent;
    concurrent.SetRaw(L"Test", L"Concurrent", L"external");
    concurrent.SetRaw(L"Other", L"Old", L"external");
    require(ini::IniStore::CommitMutations(ordinary, concurrent));
    require(store.Commit() && !store.HasPendingChanges());
    ini::IniStore reopened;
    reopened.SetPath(ordinary);
    require(reopened.GetRaw(L"Test", L"First") == L"replacement");
    require(reopened.GetRaw(L"Test", L"Missing") == L"replacement");
    require(reopened.GetRaw(L"Test", L"New") == L"default");
    require(reopened.GetRaw(L"Test", L"Concurrent") == L"external");
    require(reopened.GetRaw(L"Other", L"First") == L"rebuilt");
    require(!reopened.HasKey(L"Other", L"Old"));

    ini::IniStore memory;
    memory.SetRaw(L"Test", L"First", L"pending");
    memory.InvalidateCache();
    require(memory.GetRaw(L"Test", L"First") == L"pending");
    std::filesystem::remove_all(directory);
    return 0;
} catch (const std::exception& error) {
    fprintf(stderr, "%s\n", error.what());
    return 1;
}
