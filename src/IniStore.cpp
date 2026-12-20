#include "IniStore.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>

namespace ini
{

namespace
{

constexpr wchar_t EncodedPrefix[] = L"@MultiPad4:utf16:";

bool IsAsciiString(std::wstring_view text) noexcept
{
    for (wchar_t ch : text)
    {
        if (static_cast<unsigned short>(ch) >= 128)
        {
            return false;
        }
    }
    return true;
}

wchar_t FoldAscii(wchar_t ch) noexcept
{
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch + (L'a' - L'A')) : ch;
}

std::wstring_view TrimLeadingSpace(std::wstring_view text) noexcept
{
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t'))
    {
        text.remove_prefix(1);
    }
    return text;
}

std::wstring_view TrimTrailingSpace(std::wstring_view text) noexcept
{
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t'))
    {
        text.remove_suffix(1);
    }
    return text;
}

std::wstring_view TrimSpace(std::wstring_view text) noexcept
{
    return TrimTrailingSpace(TrimLeadingSpace(text));
}

bool ContainsControlOrNul(std::wstring_view text) noexcept
{
    for (wchar_t ch : text)
    {
        if (ch == L'\r' || ch == L'\n' || ch == L'\0')
        {
            return true;
        }
    }
    return false;
}

std::filesystem::path AbsoluteNormalized(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return {};
    }
    DWORD required = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (required > 0)
    {
        std::wstring buffer(required, L'\0');
        DWORD length = GetFullPathNameW(path.c_str(), required, buffer.data(), nullptr);
        if (length > 0 && length < required)
        {
            buffer.resize(length);
            return std::filesystem::path(std::move(buffer));
        }
    }
    std::error_code error;
    auto abs = std::filesystem::absolute(path, error);
    return error ? path : abs.lexically_normal();
}

std::wstring ToInvariantUpper(std::wstring_view text)
{
    if (text.empty())
    {
        return {};
    }
    const std::wstring owned(text);
    const int len = static_cast<int>(owned.size());
    int needed =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, owned.c_str(), len, nullptr, 0, nullptr, nullptr, 0);
    if (needed <= 0)
    {
        std::wstring fallback(owned);
        for (wchar_t& ch : fallback)
        {
            if (ch >= L'a' && ch <= L'z')
            {
                ch = static_cast<wchar_t>(ch - (L'a' - L'A'));
            }
        }
        return fallback;
    }
    std::wstring result(static_cast<size_t>(needed), L'\0');
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, owned.c_str(), len, result.data(), needed, nullptr, nullptr,
                  0);
    return result;
}

void MixBytes128(const void* data, size_t size, uint64_t& h1, uint64_t& h2) noexcept
{
    const auto* ptr = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        const uint8_t b = ptr[i];
        h1 ^= b;
        h1 *= 1099511628211ULL;
        h2 ^= static_cast<uint8_t>(b ^ 0xA5U);
        h2 *= 1099511628211ULL;
    }
}

std::wstring MutexNameForNormalizedPath(const std::filesystem::path& absolute)
{
    const auto normalized = ToInvariantUpper(absolute.native());
    uint64_t h1 = 14695981039346656037ULL;
    uint64_t h2 = 1099511628211ULL ^ 0x9E3779B97F4A7C15ULL;
    for (wchar_t ch : normalized)
    {
        const auto v = static_cast<uint16_t>(ch);
        h1 ^= static_cast<uint8_t>(v & 0xFF);
        h1 *= 1099511628211ULL;
        h1 ^= static_cast<uint8_t>(v >> 8);
        h1 *= 1099511628211ULL;

        h2 ^= static_cast<uint8_t>(v >> 8);
        h2 *= 1099511628211ULL;
        h2 ^= static_cast<uint8_t>(v & 0xFF);
        h2 *= 1099511628211ULL;
    }
    wchar_t name[80]{};
    swprintf_s(name, L"Local\\MultiPad4.Ini.P.%016llX%016llX", static_cast<unsigned long long>(h1),
               static_cast<unsigned long long>(h2));
    return name;
}

std::wstring ResolveLockMutexName(const std::filesystem::path& absolute)
{
    const auto streamPos = absolute.native().find(L':', absolute.root_path().native().size());
    const std::filesystem::path basePath =
        streamPos == std::wstring::npos ? absolute : std::filesystem::path(absolute.native().substr(0, streamPos));
    const std::wstring streamSuffix =
        streamPos == std::wstring::npos ? std::wstring{} : ToInvariantUpper(absolute.native().substr(streamPos));

    HANDLE probe =
        CreateFileW(basePath.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (probe != INVALID_HANDLE_VALUE)
    {
        uint64_t h1 = 14695981039346656037ULL;
        uint64_t h2 = 1099511628211ULL ^ 0x9E3779B97F4A7C15ULL;
        FILE_ID_INFO idInfo{};
        bool gotId = false;
        if (GetFileInformationByHandleEx(probe, FileIdInfo, &idInfo, sizeof(idInfo)) != FALSE)
        {
            MixBytes128(&idInfo.VolumeSerialNumber, sizeof(idInfo.VolumeSerialNumber), h1, h2);
            MixBytes128(idInfo.FileId.Identifier, sizeof(idInfo.FileId.Identifier), h1, h2);
            gotId = true;
        }
        else
        {
            BY_HANDLE_FILE_INFORMATION byHandle{};
            if (GetFileInformationByHandle(probe, &byHandle) != FALSE &&
                (byHandle.nFileIndexHigh != 0 || byHandle.nFileIndexLow != 0))
            {
                MixBytes128(&byHandle.dwVolumeSerialNumber, sizeof(byHandle.dwVolumeSerialNumber), h1, h2);
                MixBytes128(&byHandle.nFileIndexHigh, sizeof(byHandle.nFileIndexHigh), h1, h2);
                MixBytes128(&byHandle.nFileIndexLow, sizeof(byHandle.nFileIndexLow), h1, h2);
                gotId = true;
            }
        }
        CloseHandle(probe);
        if (gotId)
        {
            if (!streamSuffix.empty())
            {
                MixBytes128(streamSuffix.data(), streamSuffix.size() * sizeof(wchar_t), h1, h2);
            }
            wchar_t name[80]{};
            swprintf_s(name, L"Local\\MultiPad4.Ini.F.%016llX%016llX", static_cast<unsigned long long>(h1),
                       static_cast<unsigned long long>(h2));
            return name;
        }
    }
    return MutexNameForNormalizedPath(absolute);
}

std::wstring ResolveDirectoryMutexName(const std::filesystem::path& absolute)
{
    // Replacement can temporarily hide even a short-name leaf; serialize its stable directory.
    const auto parent = absolute.parent_path();
    HANDLE probe =
        CreateFileW(parent.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (probe == INVALID_HANDLE_VALUE)
    {
        return MutexNameForNormalizedPath(parent);
    }
    wchar_t finalPath[32768];
    const DWORD length = GetFinalPathNameByHandleW(probe, finalPath, _countof(finalPath), FILE_NAME_NORMALIZED);
    CloseHandle(probe);
    if (length && length < _countof(finalPath))
    {
        return MutexNameForNormalizedPath(std::filesystem::path(std::wstring(finalPath, length)));
    }
    return MutexNameForNormalizedPath(parent);
}

class ScopedDirectoryMutex
{
  public:
    explicit ScopedDirectoryMutex(const std::wstring& name)
    {
        handle = CreateMutexW(nullptr, FALSE, name.c_str());
        if (handle)
        {
            const auto wait = WaitForSingleObject(handle, 15000);
            owned = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
    }
    ~ScopedDirectoryMutex()
    {
        if (owned)
        {
            ReleaseMutex(handle);
        }
        if (handle)
        {
            CloseHandle(handle);
        }
    }
    ScopedDirectoryMutex(const ScopedDirectoryMutex&) = delete;
    ScopedDirectoryMutex& operator=(const ScopedDirectoryMutex&) = delete;
    bool IsOwned() const noexcept
    {
        return owned;
    }

  private:
    HANDLE handle = nullptr;
    bool owned = false;
};

class ScopedIniMutex
{
  public:
    explicit ScopedIniMutex(const std::filesystem::path& absolute) : directoryLock(ResolveDirectoryMutexName(absolute))
    {
        // Keep directory entries serialized after replacement changes the file identity.
        if (!directoryLock.IsOwned())
        {
            return;
        }
        // Atomic replacement changes identity; bound acquisition time rather than the number of races.
        for (;;)
        {
            const std::wstring candidateName = ResolveLockMutexName(absolute);
            HANDLE candidate = CreateMutexW(nullptr, FALSE, candidateName.c_str());
            if (!candidate)
            {
                return;
            }
            const auto elapsed = GetTickCount64() - started;
            if (elapsed >= 15000)
            {
                CloseHandle(candidate);
                return;
            }
            const DWORD wait = WaitForSingleObject(candidate, static_cast<DWORD>(15000 - elapsed));
            if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
            {
                CloseHandle(candidate);
                return;
            }
            const std::wstring currentName = ResolveLockMutexName(absolute);
            if (currentName == candidateName)
            {
                handle = candidate;
                owned = true;
                return;
            }
            ReleaseMutex(candidate);
            CloseHandle(candidate);
        }
    }
    ~ScopedIniMutex()
    {
        if (owned)
        {
            ReleaseMutex(handle);
        }
        if (handle)
        {
            CloseHandle(handle);
        }
    }
    ScopedIniMutex(const ScopedIniMutex&) = delete;
    ScopedIniMutex& operator=(const ScopedIniMutex&) = delete;
    bool IsOwned() const noexcept
    {
        return owned;
    }

  private:
    const ULONGLONG started = GetTickCount64();
    ScopedDirectoryMutex directoryLock;
    HANDLE handle = nullptr;
    bool owned = false;
};

bool WriteAllBytes(HANDLE file, std::string_view bytes)
{
    constexpr size_t Chunk = 1024 * 1024;
    for (size_t offset = 0; offset < bytes.size();)
    {
        const DWORD count = static_cast<DWORD>((std::min)(Chunk, bytes.size() - offset));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + offset, count, &written, nullptr) || written != count)
        {
            return false;
        }
        offset += written;
    }
    return true;
}

enum class LinkedWriteResult
{
    NotLinked,
    Succeeded,
    Failed
};

template <typename Operation> bool RetrySharingViolation(Operation operation)
{
    for (unsigned attempt = 0;; ++attempt)
    {
        if (operation())
        {
            return true;
        }
        const DWORD error = GetLastError();
        if (attempt == 10 || (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION))
        {
            return false;
        }
        Sleep(20);
    }
}

LinkedWriteResult WriteLinkedIniFile(const std::filesystem::path& absolute, std::string_view bytes)
{
    const auto stream = absolute.native().find(L':', absolute.root_path().native().size());
    HANDLE probe = INVALID_HANDLE_VALUE;
    RetrySharingViolation(
        [&]
        {
            probe =
                CreateFileW(absolute.c_str(), FILE_READ_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            return probe != INVALID_HANDLE_VALUE;
        });
    if (probe == INVALID_HANDLE_VALUE)
    {
        const DWORD err = GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? LinkedWriteResult::NotLinked
                                                                            : LinkedWriteResult::Failed;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool inspected = GetFileInformationByHandle(probe, &info) != FALSE;
    CloseHandle(probe);
    if (!inspected)
    {
        return LinkedWriteResult::Failed;
    }
    if (info.nNumberOfLinks <= 1 && stream == std::wstring::npos)
    {
        return LinkedWriteResult::NotLinked;
    }

    HANDLE original = INVALID_HANDLE_VALUE;
    RetrySharingViolation(
        [&]
        {
            original = CreateFileW(absolute.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
            return original != INVALID_HANDLE_VALUE;
        });
    if (original == INVALID_HANDLE_VALUE)
    {
        return LinkedWriteResult::Failed;
    }
    GetFileInformationByHandle(original, &info);

    HANDLE rollback = INVALID_HANDLE_VALUE;
    std::filesystem::path backup;
    const DWORD pid = GetCurrentProcessId();
    for (unsigned i = 0; i < 100 && rollback == INVALID_HANDLE_VALUE; ++i)
    {
        backup = stream == std::wstring::npos ? absolute : std::filesystem::path(absolute.native().substr(0, stream));
        backup += L".multipad4-ini-rollback-" + std::to_wstring(pid) + L"-" + std::to_wstring(i) + L".bak";
        rollback = CreateFileW(backup.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (rollback == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
        {
            break;
        }
    }
    if (rollback == INVALID_HANDLE_VALUE)
    {
        CloseHandle(original);
        return LinkedWriteResult::Failed;
    }

    auto copyFile = [](HANDLE src, HANDLE dst) -> bool
    {
        LARGE_INTEGER zero{};
        if (!SetFilePointerEx(src, zero, nullptr, FILE_BEGIN) || !SetFilePointerEx(dst, zero, nullptr, FILE_BEGIN))
        {
            return false;
        }
        std::vector<char> buf(64 * 1024);
        for (;;)
        {
            DWORD read = 0, written = 0;
            if (!ReadFile(src, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr))
            {
                return false;
            }
            if (!read)
            {
                break;
            }
            if (!WriteFile(dst, buf.data(), read, &written, nullptr) || written != read)
            {
                return false;
            }
        }
        return SetEndOfFile(dst) != FALSE && FlushFileBuffers(dst) != FALSE;
    };

    if (!copyFile(original, rollback))
    {
        CloseHandle(rollback);
        CloseHandle(original);
        DeleteFileW(backup.c_str());
        return LinkedWriteResult::Failed;
    }

    LARGE_INTEGER zero{};
    bool ok = SetFilePointerEx(original, zero, nullptr, FILE_BEGIN) != FALSE && WriteAllBytes(original, bytes) &&
              SetEndOfFile(original) != FALSE && FlushFileBuffers(original) != FALSE;
    if (!ok)
    {
        if (copyFile(rollback, original))
        {
            SetFileTime(original, &info.ftCreationTime, &info.ftLastAccessTime, &info.ftLastWriteTime);
        }
    }
    CloseHandle(original);
    CloseHandle(rollback);
    DeleteFileW(backup.c_str());
    return ok ? LinkedWriteResult::Succeeded : LinkedWriteResult::Failed;
}

std::atomic<unsigned long long> tempSequence{0};

} // namespace

bool EqualsIgnoreCase(std::wstring_view left, std::wstring_view right) noexcept
{
    if (left.size() != right.size())
    {
        return false;
    }
    if (left.empty())
    {
        return true;
    }
    if (IsAsciiString(left) && IsAsciiString(right))
    {
        for (size_t i = 0; i < left.size(); ++i)
        {
            if (FoldAscii(left[i]) != FoldAscii(right[i]))
            {
                return false;
            }
        }
        return true;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

int CompareIgnoreCase(std::wstring_view left, std::wstring_view right) noexcept
{
    const size_t minLen = (std::min)(left.size(), right.size());
    bool ascii = true;
    for (size_t i = 0; i < minLen; ++i)
    {
        const wchar_t a = left[i];
        const wchar_t b = right[i];
        if (static_cast<unsigned short>(a) >= 128 || static_cast<unsigned short>(b) >= 128)
        {
            ascii = false;
            break;
        }
        const wchar_t fa = FoldAscii(a);
        const wchar_t fb = FoldAscii(b);
        if (fa != fb)
        {
            return fa < fb ? -1 : 1;
        }
    }
    if (ascii && IsAsciiString(left.substr(minLen)) && IsAsciiString(right.substr(minLen)))
    {
        if (left.size() == right.size())
        {
            return 0;
        }
        return left.size() < right.size() ? -1 : 1;
    }
    const int cmp = CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                         static_cast<int>(right.size()), TRUE);
    if (cmp == CSTR_LESS_THAN)
    {
        return -1;
    }
    if (cmp == CSTR_GREATER_THAN)
    {
        return 1;
    }
    return 0;
}

size_t OrdinalCaseHash::operator()(std::wstring_view text) const noexcept
{
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&hash](uint16_t unit)
    {
        hash ^= static_cast<uint8_t>(unit & 0xFF);
        hash *= 1099511628211ULL;
        hash ^= static_cast<uint8_t>(unit >> 8);
        hash *= 1099511628211ULL;
    };
    if (IsAsciiString(text))
    {
        for (wchar_t ch : text)
        {
            mix(static_cast<uint16_t>(FoldAscii(ch)));
        }
    }
    else
    {
        const auto upper = ToInvariantUpper(text);
        for (wchar_t ch : upper)
        {
            mix(static_cast<uint16_t>(ch));
        }
    }
    return static_cast<size_t>(hash);
}

std::wstring EncodeProfileValue(std::wstring_view value)
{
    bool encode = value.starts_with(EncodedPrefix) || ContainsControlOrNul(value);
    if (!value.empty())
    {
        encode |= std::iswspace(value.front()) || std::iswspace(value.back()) || value.front() == L'"' ||
                  value.front() == L'\'';
    }
    if (!encode)
    {
        return std::wstring(value);
    }
    static constexpr wchar_t Digits[] = L"0123456789ABCDEF";
    std::wstring result;
    result.reserve(std::size(EncodedPrefix) - 1 + value.size() * 4);
    result.append(EncodedPrefix);
    for (wchar_t character : value)
    {
        for (int shift : {12, 8, 4, 0})
        {
            result += Digits[(static_cast<unsigned>(character) >> shift) & 15];
        }
    }
    return result;
}

std::wstring DecodeProfileValue(std::wstring_view value)
{
    constexpr size_t prefixLength = std::size(EncodedPrefix) - 1;
    if (!value.starts_with(EncodedPrefix) || (value.size() - prefixLength) % 4)
    {
        return std::wstring(value);
    }
    std::wstring result;
    result.reserve((value.size() - prefixLength) / 4);
    for (size_t i = prefixLength; i < value.size(); i += 4)
    {
        unsigned code = 0;
        for (size_t j = 0; j < 4; ++j)
        {
            const wchar_t digit = value[i + j];
            const unsigned number = digit >= L'0' && digit <= L'9'   ? digit - L'0'
                                    : digit >= L'A' && digit <= L'F' ? digit - L'A' + 10
                                                                     : 99;
            if (number > 15)
            {
                return std::wstring(value);
            }
            code = code * 16 + number;
        }
        result += static_cast<wchar_t>(code);
    }
    return result;
}

std::wstring ExtractProfileValue(std::wstring_view rawValue)
{
    auto val = TrimSpace(rawValue);
    if (val.size() >= 2 &&
        ((val.front() == L'"' && val.back() == L'"') || (val.front() == L'\'' && val.back() == L'\'')))
    {
        val.remove_prefix(1);
        val.remove_suffix(1);
    }
    return std::wstring(val);
}

int ParseProfileInt(std::wstring_view extractedValue, int fallback)
{
    auto digits = extractedValue;
    while (!digits.empty() && std::iswspace(digits.front()))
    {
        digits.remove_prefix(1);
    }
    if (digits.empty() || digits.front() == L'\0')
    {
        return fallback;
    }
    // GetPrivateProfileIntW reads at most 255 characters, including the sign and prefix.
    digits = digits.substr(0, 255);
    const bool negative = digits.front() == L'-';
    if (negative || digits.front() == L'+')
    {
        digits.remove_prefix(1);
    }
    const bool hex = digits.starts_with(L"0x") || digits.starts_with(L"0X");
    if (hex)
    {
        digits.remove_prefix(2);
    }

    // GetPrivateProfileIntW keeps the low 32 bits even when the input exceeds 64 bits.
    uint32_t value = 0;
    const uint32_t base = hex ? 16u : 10u;
    for (const wchar_t ch : digits)
    {
        uint32_t digit = static_cast<uint32_t>(ch - L'0');
        if (digit > 9)
        {
            const wchar_t lower = FoldAscii(ch);
            if (!hex || lower < L'a' || lower > L'f')
            {
                break;
            }
            digit = lower - L'a' + 10;
        }
        value = value * base + digit;
    }
    return static_cast<int>(negative ? 0u - value : value);
}

IniDocument::LoadStatus IniDocument::LoadFromFile(const std::filesystem::path& path, IniDocument& out)
{
    out.Clear();
    if (path.empty())
    {
        return LoadStatus::NotFound;
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        {
            return LoadStatus::NotFound;
        }
        return LoadStatus::Error;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart < 0 ||
        static_cast<unsigned long long>(fileSize.QuadPart) > 64ULL * 1024 * 1024)
    {
        CloseHandle(file);
        return LoadStatus::Error;
    }

    std::string bytes(static_cast<size_t>(fileSize.QuadPart), '\0');
    size_t totalRead = 0;
    while (totalRead < bytes.size())
    {
        DWORD chunk = 0;
        const DWORD toRead = static_cast<DWORD>((std::min)(size_t(1024 * 1024), bytes.size() - totalRead));
        if (!ReadFile(file, bytes.data() + totalRead, toRead, &chunk, nullptr))
        {
            CloseHandle(file);
            return LoadStatus::Error;
        }
        if (!chunk)
        {
            break;
        }
        totalRead += chunk;
    }
    bytes.resize(totalRead);
    CloseHandle(file);

    out = ParseBytes(bytes);
    return LoadStatus::Loaded;
}

IniDocument IniDocument::ParseBytes(std::string_view bytes)
{
    if (bytes.empty())
    {
        return {};
    }

    std::wstring text;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE)
    {
        const size_t units = (bytes.size() - 2) / 2;
        text.resize(units);
        if (units)
        {
            std::memcpy(text.data(), bytes.data() + 2, units * sizeof(wchar_t));
        }
    }
    else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
             static_cast<unsigned char>(bytes[1]) == 0xFF)
    {
        const size_t units = (bytes.size() - 2) / 2;
        text.resize(units);
        for (size_t i = 0; i < units; ++i)
        {
            const auto hi = static_cast<unsigned char>(bytes[2 + i * 2]);
            const auto lo = static_cast<unsigned char>(bytes[2 + i * 2 + 1]);
            text[i] = static_cast<wchar_t>((hi << 8) | lo);
        }
    }
    else
    {
        UINT codePage = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF)
        {
            bytes.remove_prefix(3);
            flags = 0;
        }
        if (!bytes.empty())
        {
            int wideLen =
                MultiByteToWideChar(codePage, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
            if (!wideLen && flags != 0 && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
            {
                codePage = CP_ACP;
                flags = 0;
                wideLen =
                    MultiByteToWideChar(codePage, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
            }
            if (wideLen > 0)
            {
                text.resize(static_cast<size_t>(wideLen));
                MultiByteToWideChar(codePage, flags, bytes.data(), static_cast<int>(bytes.size()), text.data(),
                                    wideLen);
            }
        }
    }
    return ParseText(text);
}

IniDocument IniDocument::ParseText(std::wstring_view text)
{
    IniDocument doc;
    size_t currentSection = static_cast<size_t>(-1);

    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = pos;
        while (end < text.size() && text[end] != L'\r' && text[end] != L'\n')
        {
            ++end;
        }
        const std::wstring_view rawLine = text.substr(pos, end - pos);
        if (end < text.size())
        {
            if (text[end] == L'\r' && end + 1 < text.size() && text[end + 1] == L'\n')
            {
                pos = end + 2;
            }
            else
            {
                pos = end + 1;
            }
        }
        else
        {
            pos = end;
        }

        const std::wstring_view trimmed = TrimLeadingSpace(rawLine);
        if (trimmed.empty() || trimmed.front() == L';')
        {
            if (currentSection == static_cast<size_t>(-1))
            {
                doc.preamble.emplace_back(rawLine);
            }
            else
            {
                Line line;
                line.kind = Line::Kind::Raw;
                line.rawLine = std::wstring(rawLine);
                doc.sections[currentSection].lines.push_back(std::move(line));
            }
            continue;
        }

        if (trimmed.front() == L'[')
        {
            const size_t close = trimmed.find(L']');
            if (close != std::wstring_view::npos)
            {
                const std::wstring_view secName = TrimSpace(trimmed.substr(1, close - 1));
                if (!secName.empty())
                {
                    const size_t newIdx = doc.sections.size();
                    Section sec;
                    sec.name = std::wstring(secName);
                    sec.rawHeader = std::wstring(rawLine);
                    doc.sections.push_back(std::move(sec));

                    auto [it, inserted] = doc.sectionIndex.try_emplace(doc.sections[newIdx].name, newIdx);
                    if (!inserted)
                    {
                        size_t tail = it->second;
                        while (doc.sections[tail].nextSameSection != static_cast<size_t>(-1))
                        {
                            tail = doc.sections[tail].nextSameSection;
                        }
                        doc.sections[tail].nextSameSection = newIdx;
                    }
                    currentSection = newIdx;
                    continue;
                }
            }
        }

        if (currentSection != static_cast<size_t>(-1))
        {
            const size_t eq = trimmed.find(L'=');
            if (eq != std::wstring_view::npos)
            {
                const std::wstring_view key = TrimTrailingSpace(trimmed.substr(0, eq));
                if (!key.empty())
                {
                    const std::wstring_view rawVal = trimmed.substr(eq + 1);
                    auto& sec = doc.sections[currentSection];
                    const size_t lineIdx = sec.lines.size();
                    Line line;
                    line.kind = Line::Kind::KeyValue;
                    line.key = std::wstring(key);
                    line.rawValue = std::wstring(rawVal);
                    line.rawLine = std::wstring(rawLine);
                    sec.lines.push_back(std::move(line));
                    sec.keyIndex.try_emplace(sec.lines[lineIdx].key, lineIdx);
                    continue;
                }
            }
            Line line;
            line.kind = Line::Kind::Raw;
            line.rawLine = std::wstring(rawLine);
            doc.sections[currentSection].lines.push_back(std::move(line));
        }
        else
        {
            doc.preamble.emplace_back(rawLine);
        }
    }
    return doc;
}

const IniDocument::Section* IniDocument::FindFirstSection(std::wstring_view section) const
{
    auto it = sectionIndex.find(section);
    if (it == sectionIndex.end())
    {
        return nullptr;
    }
    size_t idx = it->second;
    while (idx != static_cast<size_t>(-1))
    {
        if (!sections[idx].deleted)
        {
            return &sections[idx];
        }
        idx = sections[idx].nextSameSection;
    }
    return nullptr;
}

bool IniDocument::HasSection(std::wstring_view section) const
{
    return FindFirstSection(section) != nullptr;
}

bool IniDocument::HasKey(std::wstring_view section, std::wstring_view key) const
{
    return TryGetRaw(section, key).has_value();
}

std::optional<std::wstring> IniDocument::TryGetRaw(std::wstring_view section, std::wstring_view key) const
{
    auto it = sectionIndex.find(section);
    if (it == sectionIndex.end())
    {
        return std::nullopt;
    }
    size_t idx = it->second;
    while (idx != static_cast<size_t>(-1))
    {
        const auto& sec = sections[idx];
        if (!sec.deleted)
        {
            auto kit = sec.keyIndex.find(key);
            if (kit != sec.keyIndex.end())
            {
                const auto& line = sec.lines[kit->second];
                if (line.kind == Line::Kind::KeyValue)
                {
                    return ExtractProfileValue(line.rawValue);
                }
            }
        }
        idx = sec.nextSameSection;
    }
    return std::nullopt;
}

std::wstring IniDocument::GetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view fallback) const
{
    if (auto found = TryGetRaw(section, key))
    {
        return *found;
    }
    return std::wstring(fallback);
}

int IniDocument::GetInt(std::wstring_view section, std::wstring_view key, int fallback) const
{
    auto found = TryGetRaw(section, key);
    if (!found)
    {
        return fallback;
    }
    return ParseProfileInt(*found, fallback);
}

size_t IniDocument::EnsureSection(std::wstring_view section)
{
    auto it = sectionIndex.find(section);
    if (it != sectionIndex.end())
    {
        size_t idx = it->second;
        while (idx != static_cast<size_t>(-1))
        {
            if (!sections[idx].deleted)
            {
                return idx;
            }
            idx = sections[idx].nextSameSection;
        }
    }
    const size_t newIdx = sections.size();
    Section sec;
    sec.name = std::wstring(section);
    sec.rawHeader = L"[" + sec.name + L"]";
    sections.push_back(std::move(sec));
    if (it == sectionIndex.end())
    {
        sectionIndex.emplace(sections[newIdx].name, newIdx);
    }
    else
    {
        size_t tail = it->second;
        while (sections[tail].nextSameSection != static_cast<size_t>(-1))
        {
            tail = sections[tail].nextSameSection;
        }
        sections[tail].nextSameSection = newIdx;
    }
    return newIdx;
}

void IniDocument::SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    auto it = sectionIndex.find(section);
    if (it != sectionIndex.end())
    {
        size_t idx = it->second;
        while (idx != static_cast<size_t>(-1))
        {
            auto& sec = sections[idx];
            if (!sec.deleted)
            {
                auto kit = sec.keyIndex.find(key);
                if (kit != sec.keyIndex.end())
                {
                    auto& line = sec.lines[kit->second];
                    line.kind = Line::Kind::KeyValue;
                    line.rawValue = std::wstring(rawValue);
                    line.rawLine = line.key + L"=" + line.rawValue;
                    return;
                }
            }
            idx = sec.nextSameSection;
        }
    }
    const size_t secIdx = EnsureSection(section);
    auto& sec = sections[secIdx];
    const size_t lineIdx = sec.lines.size();
    Line line;
    line.kind = Line::Kind::KeyValue;
    line.key = std::wstring(key);
    line.rawValue = std::wstring(rawValue);
    line.rawLine = line.key + L"=" + line.rawValue;
    sec.lines.push_back(std::move(line));
    sec.keyIndex.emplace(sec.lines[lineIdx].key, lineIdx);
}

void IniDocument::DeleteKey(std::wstring_view section, std::wstring_view key)
{
    auto it = sectionIndex.find(section);
    if (it == sectionIndex.end())
    {
        return;
    }
    size_t idx = it->second;
    while (idx != static_cast<size_t>(-1))
    {
        auto& sec = sections[idx];
        if (!sec.deleted)
        {
            auto kit = sec.keyIndex.find(key);
            if (kit != sec.keyIndex.end())
            {
                sec.keyIndex.erase(kit);
                for (auto& line : sec.lines)
                {
                    if (line.kind == Line::Kind::KeyValue && EqualsIgnoreCase(line.key, key))
                    {
                        line.kind = Line::Kind::Deleted;
                    }
                }
            }
        }
        idx = sec.nextSameSection;
    }
}

void IniDocument::DeleteSection(std::wstring_view section)
{
    auto it = sectionIndex.find(section);
    if (it == sectionIndex.end())
    {
        return;
    }
    size_t idx = it->second;
    while (idx != static_cast<size_t>(-1))
    {
        sections[idx].deleted = true;
        sections[idx].lines.clear();
        sections[idx].keyIndex.clear();
        idx = sections[idx].nextSameSection;
    }
}

void IniDocument::Clear()
{
    preamble.clear();
    sections.clear();
    sectionIndex.clear();
}

std::wstring IniDocument::SerializeText() const
{
    size_t estimate = 0;
    for (const auto& line : preamble)
    {
        estimate += line.size() + 2;
    }
    for (const auto& sec : sections)
    {
        if (sec.deleted)
        {
            continue;
        }
        estimate += sec.rawHeader.size() + 2;
        for (const auto& line : sec.lines)
        {
            if (line.kind != Line::Kind::Deleted)
            {
                estimate += line.rawLine.size() + 2;
            }
        }
    }

    std::wstring out;
    out.reserve(estimate);
    for (const auto& line : preamble)
    {
        out.append(line);
        out.append(L"\r\n");
    }
    for (const auto& sec : sections)
    {
        if (sec.deleted)
        {
            continue;
        }
        out.append(sec.rawHeader);
        out.append(L"\r\n");
        for (const auto& line : sec.lines)
        {
            if (line.kind == Line::Kind::Deleted)
            {
                continue;
            }
            out.append(line.rawLine);
            out.append(L"\r\n");
        }
    }
    return out;
}

std::string IniDocument::SerializeUtf16LE() const
{
    const std::wstring text = SerializeText();
    std::string bytes(2 + text.size() * sizeof(wchar_t), '\0');
    bytes[0] = static_cast<char>(0xFF);
    bytes[1] = static_cast<char>(0xFE);
    if (!text.empty())
    {
        std::memcpy(bytes.data() + 2, text.data(), text.size() * sizeof(wchar_t));
    }
    return bytes;
}

void PendingChanges::SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    auto& sec = sections[std::wstring(section)];
    if (sec.sectionName.empty())
    {
        sec.sectionName = std::wstring(section);
    }
    auto it = sec.keys.find(key);
    if (it != sec.keys.end())
    {
        it->second.rawValue = std::wstring(rawValue);
        it->second.onlyIfMissing = false;
    }
    else
    {
        sec.keys.emplace(std::wstring(key), KeyMutation{std::wstring(key), std::wstring(rawValue), false});
    }
}

void PendingChanges::SetRawIfMissing(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    auto& sec = sections[std::wstring(section)];
    if (sec.sectionName.empty())
    {
        sec.sectionName = std::wstring(section);
    }
    const auto it = sec.keys.find(key);
    if (it == sec.keys.end())
    {
        sec.keys.emplace(std::wstring(key), KeyMutation{std::wstring(key), std::wstring(rawValue), true});
    }
    else if (!it->second.rawValue.has_value())
    {
        // The pending delete makes the key absent regardless of the value on disk.
        it->second.rawValue = std::wstring(rawValue);
        it->second.onlyIfMissing = false;
    }
}

void PendingChanges::DeleteKey(std::wstring_view section, std::wstring_view key)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    auto& sec = sections[std::wstring(section)];
    if (sec.sectionName.empty())
    {
        sec.sectionName = std::wstring(section);
    }
    auto it = sec.keys.find(key);
    if (it != sec.keys.end())
    {
        it->second.rawValue.reset();
        it->second.onlyIfMissing = false;
    }
    else
    {
        sec.keys.emplace(std::wstring(key), KeyMutation{std::wstring(key), std::nullopt, false});
    }
}

void PendingChanges::DeleteSection(std::wstring_view section)
{
    if (section.empty())
    {
        return;
    }
    auto& sec = sections[std::wstring(section)];
    if (sec.sectionName.empty())
    {
        sec.sectionName = std::wstring(section);
    }
    sec.deleteSectionFirst = true;
    sec.keys.clear();
}

void PendingChanges::ClearKey(std::wstring_view section, std::wstring_view key)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    auto secIt = sections.find(section);
    if (secIt == sections.end())
    {
        return;
    }
    if (auto keyIt = secIt->second.keys.find(key); keyIt != secIt->second.keys.end())
    {
        secIt->second.keys.erase(keyIt);
    }
    if (!secIt->second.deleteSectionFirst && secIt->second.keys.empty())
    {
        sections.erase(secIt);
    }
}

void PendingChanges::ApplyTo(IniDocument& doc) const
{
    for (const auto& [sectionKey, mutations] : sections)
    {
        const auto& sectionName = mutations.sectionName.empty() ? sectionKey : mutations.sectionName;
        if (mutations.deleteSectionFirst)
        {
            doc.DeleteSection(sectionName);
        }
        for (const auto& [keyLookup, entry] : mutations.keys)
        {
            const auto& keyName = entry.keyName.empty() ? keyLookup : entry.keyName;
            if (entry.rawValue.has_value())
            {
                if (!entry.onlyIfMissing || !doc.HasKey(sectionName, keyName))
                {
                    doc.SetRaw(sectionName, keyName, *entry.rawValue);
                }
            }
            else
            {
                doc.DeleteKey(sectionName, keyName);
            }
        }
    }
}

bool WriteIniFileAtomic(const std::filesystem::path& path, std::string_view bytes)
{
    if (path.empty())
    {
        return false;
    }
    const auto absolute = AbsoluteNormalized(path);
    const DWORD originalAttributes = GetFileAttributesW(absolute.c_str());
    if (originalAttributes != INVALID_FILE_ATTRIBUTES &&
        (originalAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)))
    {
        return false;
    }
    if (originalAttributes != INVALID_FILE_ATTRIBUTES)
    {
        switch (WriteLinkedIniFile(absolute, bytes))
        {
        case LinkedWriteResult::Succeeded:
            return true;
        case LinkedWriteResult::Failed:
            return false;
        case LinkedWriteResult::NotLinked:
            break;
        }
    }

    const DWORD pid = GetCurrentProcessId();
    const DWORD tid = GetCurrentThreadId();
    const unsigned long long seq = tempSequence.fetch_add(1, std::memory_order_relaxed);
    std::filesystem::path temporary;
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned i = 0; i < 100 && file == INVALID_HANDLE_VALUE; ++i)
    {
        temporary = absolute;
        temporary += L".multipad4-" + std::to_wstring(pid) + L"-" + std::to_wstring(tid) + L"-" + std::to_wstring(seq) +
                     L"-" + std::to_wstring(i) + L".tmp";
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
        {
            return false;
        }
    }
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    const bool wrote = WriteAllBytes(file, bytes) && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!wrote)
    {
        DeleteFileW(temporary.c_str());
        return false;
    }

    const bool exists = GetFileAttributesW(absolute.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool replaced = RetrySharingViolation(
        [&]
        {
            return exists ? ReplaceFileW(absolute.c_str(), temporary.c_str(), nullptr, 0, nullptr, nullptr) != FALSE
                          : MoveFileExW(temporary.c_str(), absolute.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        });
    if (!replaced)
    {
        DeleteFileW(temporary.c_str());
        return false;
    }

    if (originalAttributes != INVALID_FILE_ATTRIBUTES)
    {
        DWORD attributes =
            originalAttributes &
            (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
             FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY);
        if (!attributes)
        {
            attributes = FILE_ATTRIBUTE_NORMAL;
        }
        SetFileAttributesW(absolute.c_str(), attributes);
    }
    return true;
}

void IniStore::SetPath(const std::filesystem::path& path)
{
    if (filePath != path)
    {
        filePath = path;
        InvalidateCache();
    }
}

void IniStore::InvalidateCache() noexcept
{
    document.Clear();
    loaded = false;
}

void IniStore::RefreshDocumentPreservingPending(IniDocument merged, std::wstring_view committedSection,
                                                std::wstring_view committedKey)
{
    if (!committedSection.empty() && !committedKey.empty())
    {
        pending.ClearKey(committedSection, committedKey);
    }
    document = std::move(merged);
    pending.ApplyTo(document);
    loaded = true;
}

bool IniStore::EnsureLoaded() const
{
    if (loaded)
    {
        return true;
    }
    document.Clear();
    if (!filePath.empty())
    {
        const auto absolute = AbsoluteNormalized(filePath);
        ScopedIniMutex mutex(absolute);
        if (!mutex.IsOwned() || IniDocument::LoadFromFile(absolute, document) == IniDocument::LoadStatus::Error)
        {
            return false;
        }
    }
    pending.ApplyTo(document);
    loaded = true;
    return true;
}

bool IniStore::HasSection(std::wstring_view section) const
{
    EnsureLoaded();
    return document.HasSection(section);
}

bool IniStore::HasKey(std::wstring_view section, std::wstring_view key) const
{
    EnsureLoaded();
    return document.HasKey(section, key);
}

std::optional<std::wstring> IniStore::TryGetRaw(std::wstring_view section, std::wstring_view key) const
{
    EnsureLoaded();
    return document.TryGetRaw(section, key);
}

std::wstring IniStore::GetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view fallback) const
{
    if (auto found = TryGetRaw(section, key))
    {
        return *found;
    }
    return std::wstring(fallback);
}

int IniStore::GetInt(std::wstring_view section, std::wstring_view key, int fallback) const
{
    EnsureLoaded();
    return document.GetInt(section, key, fallback);
}

void IniStore::SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    if (EnsureLoaded())
    {
        if (auto current = document.TryGetRaw(section, key);
            current.has_value() && *current == ExtractProfileValue(rawValue))
        {
            auto secIt = pending.sections.find(section);
            if (secIt == pending.sections.end() ||
                (!secIt->second.deleteSectionFirst && !secIt->second.keys.contains(key)))
            {
                return;
            }
        }
        document.SetRaw(section, key, rawValue);
    }
    pending.SetRaw(section, key, rawValue);
}

void IniStore::SetRawIfMissing(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    if (EnsureLoaded())
    {
        if (document.HasKey(section, key))
        {
            return;
        }
        document.SetRaw(section, key, rawValue);
    }
    pending.SetRawIfMissing(section, key, rawValue);
}

void IniStore::DeleteKey(std::wstring_view section, std::wstring_view key)
{
    if (section.empty() || key.empty())
    {
        return;
    }
    if (EnsureLoaded())
    {
        document.DeleteKey(section, key);
    }
    pending.DeleteKey(section, key);
}

void IniStore::DeleteSection(std::wstring_view section)
{
    if (section.empty())
    {
        return;
    }
    if (EnsureLoaded())
    {
        document.DeleteSection(section);
    }
    pending.DeleteSection(section);
}

bool IniStore::EnsureProfileFile(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return false;
    }
    const auto absolute = AbsoluteNormalized(path);
    std::error_code error;
    if (!absolute.parent_path().empty())
    {
        std::filesystem::create_directories(absolute.parent_path(), error);
    }
    if (error)
    {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(absolute.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES)
    {
        return (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    ScopedIniMutex mutex(absolute);
    if (!mutex.IsOwned())
    {
        return false;
    }
    if (GetFileAttributesW(absolute.c_str()) != INVALID_FILE_ATTRIBUTES)
    {
        return true;
    }
    static constexpr char Utf16Bom[2] = {static_cast<char>(0xFF), static_cast<char>(0xFE)};
    return WriteIniFileAtomic(absolute, std::string_view(Utf16Bom, sizeof(Utf16Bom)));
}

bool IniStore::CommitMutations(const std::filesystem::path& path, const PendingChanges& mutations,
                               IniDocument* mergedOut)
{
    if (path.empty())
    {
        return false;
    }
    const auto absolute = AbsoluteNormalized(path);
    std::error_code error;
    if (!absolute.parent_path().empty())
    {
        std::filesystem::create_directories(absolute.parent_path(), error);
    }
    if (error)
    {
        return false;
    }

    ScopedIniMutex mutex(absolute);
    if (!mutex.IsOwned())
    {
        return false;
    }

    IniDocument diskDoc;
    if (IniDocument::LoadFromFile(absolute, diskDoc) == IniDocument::LoadStatus::Error)
    {
        return false;
    }
    mutations.ApplyTo(diskDoc);
    const std::string bytes = diskDoc.SerializeUtf16LE();
    if (!WriteIniFileAtomic(absolute, bytes))
    {
        return false;
    }

    // Invalidate Win32's in-process profile cache so legacy/test GetPrivateProfile* sees the update.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, absolute.c_str());
    if (mergedOut)
    {
        *mergedOut = std::move(diskDoc);
    }
    return true;
}

bool IniStore::Commit()
{
    if (filePath.empty())
    {
        return false;
    }
    if (pending.Empty())
    {
        return EnsureProfileFile(filePath);
    }
    IniDocument merged;
    if (!CommitMutations(filePath, pending, &merged))
    {
        return false;
    }
    pending.Clear();
    document = std::move(merged);
    loaded = true;
    return true;
}

} // namespace ini
