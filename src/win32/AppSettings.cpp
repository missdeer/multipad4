#include "AppSettings.h"
#include <shlobj.h>
#include <algorithm>
#include <cwctype>

void AppSettings::Initialize(bool testMode)
{
    persistent = !testMode;
    portable = false;
    values.clear();
    dirtyOptions.clear();
    defaultOptions.clear();
    strings.clear();
    dirtyStrings.clear();
    missingStrings.clear();
    recentSlots.clear();
    recentValid = false;
    store = ini::IniStore{};
    syncedPath.clear();
    if (testMode)
    {
        path = std::filesystem::temp_directory_path() /
               (L"MultiPad4-test-settings-" + std::to_wstring(GetCurrentProcessId())) / L"Settings.ini";
        return;
    }
    wchar_t executable[32768]{};
    const auto length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    if (length && length < _countof(executable))
    {
        const auto directory = std::filesystem::path(executable).parent_path();
        std::error_code error;
        if (std::filesystem::is_regular_file(directory / L".portable", error))
        {
            portable = true;
            path = directory / L"data" / L"MultiPad4.ini";
            return;
        }
    }
    wchar_t overridePath[32768]{};
    if (GetEnvironmentVariableW(L"MULTIPAD4_SETTINGS", overridePath, _countof(overridePath)))
    {
        path = overridePath;
    }
    else
    {
        PWSTR folder = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &folder)))
        {
            path = std::filesystem::path(folder) / L"MultiPad4" / L"MultiPad4.ini";
            CoTaskMemFree(folder);
        }
    }
    if (path.empty())
    {
        persistent = false;
    }
    else
    {
        path = std::filesystem::absolute(path);
    }
}

void AppSettings::SyncStorePath() const
{
    if (syncedPath == path)
    {
        return;
    }
    store.SetPath(path);
    syncedPath = path;
    for (auto it = values.begin(); it != values.end();)
    {
        if (!dirtyOptions.contains(it->first) && !defaultOptions.contains(it->first))
        {
            it = values.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (auto it = strings.begin(); it != strings.end();)
    {
        if (!dirtyStrings.contains(it->first))
        {
            it = strings.erase(it);
        }
        else
        {
            ++it;
        }
    }
    missingStrings.clear();
    recentValid = false;
}

int AppSettings::Get(UINT command, int fallback) const
{
    SyncStorePath();
    if (auto found = values.find(command); found != values.end())
    {
        return found->second;
    }
    auto key = L"Command" + std::to_wstring(command);
    auto text = ReadString(L"Options", key.c_str(), std::to_wstring(fallback).c_str());
    wchar_t* end = nullptr;
    auto value = wcstol(text.c_str(), &end, 10);
    int result = end != text.c_str() && !*end ? static_cast<int>(value) : fallback;
    values.emplace(command, result);
    if (missingStrings.contains({L"Options", key}) || end == text.c_str() || *end)
    {
        defaultOptions.insert(command);
    }
    return result;
}

void AppSettings::Set(UINT command, int value)
{
    SyncStorePath();
    auto found = values.find(command);
    if (found == values.end() || found->second != value || defaultOptions.contains(command))
    {
        dirtyOptions.insert(command);
        defaultOptions.erase(command);
    }
    values[command] = value;
}

std::wstring AppSettings::ReadString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) const
{
    SyncStorePath();
    auto name = std::make_pair(std::wstring(section), std::wstring(key));
    if (auto found = strings.find(name); found != strings.end())
    {
        return found->second;
    }
    std::wstring text;
    if (persistent)
    {
        if (auto raw = store.TryGetRaw(section, key))
        {
            text = ini::DecodeProfileValue(*raw);
        }
        else
        {
            missingStrings.insert(name);
            text = fallback;
        }
    }
    else
    {
        text = fallback;
        missingStrings.insert(name);
    }
    strings.emplace(std::move(name), text);
    return text;
}

void AppSettings::WriteString(const wchar_t* section, const wchar_t* key, const std::wstring& value)
{
    SyncStorePath();
    auto name = std::make_pair(std::wstring(section), std::wstring(key));
    auto old = ReadString(section, key);
    if (old != value || missingStrings.contains(name))
    {
        dirtyStrings.insert(name);
        if (persistent && !ini::EqualsIgnoreCase(name.first, L"Options"))
        {
            store.SetRaw(section, key, ini::EncodeProfileValue(value));
        }
    }
    strings[name] = value;
    missingStrings.erase(name);
    if (ini::EqualsIgnoreCase(name.first, L"Recent Files"))
    {
        recentValid = false;
    }
}

std::wstring AppSettings::ReadRawString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) const
{
    if (auto found = TryReadRawString(section, key))
    {
        return *found;
    }
    return fallback ? std::wstring(fallback) : std::wstring{};
}

std::optional<std::wstring> AppSettings::TryReadRawString(const wchar_t* section, const wchar_t* key) const
{
    SyncStorePath();
    if (!persistent)
    {
        auto it = strings.find(std::make_pair(std::wstring(section), std::wstring(key)));
        if (it != strings.end() && !missingStrings.contains(it->first))
        {
            return it->second;
        }
        return std::nullopt;
    }
    return store.TryGetRaw(section, key);
}

int AppSettings::ReadInt(const wchar_t* section, const wchar_t* key, int fallback) const
{
    auto found = TryReadRawString(section, key);
    if (!found)
    {
        return fallback;
    }
    return ini::ParseProfileInt(*found, fallback);
}

void AppSettings::WriteRawString(const wchar_t* section, const wchar_t* key, const std::wstring& value)
{
    SyncStorePath();
    auto name = std::make_pair(std::wstring(section), std::wstring(key));
    if (persistent)
    {
        store.SetRaw(section, key, value);
    }
    strings[name] = ini::ExtractProfileValue(value);
    missingStrings.erase(name);
    dirtyStrings.erase(name);
    if (ini::EqualsIgnoreCase(name.first, L"Recent Files"))
    {
        recentValid = false;
    }
}

void AppSettings::DeleteKey(const wchar_t* section, const wchar_t* key)
{
    SyncStorePath();
    auto name = std::make_pair(std::wstring(section), std::wstring(key));
    strings.erase(name);
    dirtyStrings.erase(name);
    missingStrings.erase(name);
    if (persistent)
    {
        store.DeleteKey(section, key);
    }
    if (ini::EqualsIgnoreCase(name.first, L"Recent Files"))
    {
        recentValid = false;
    }
}

void AppSettings::DeleteSection(const wchar_t* section)
{
    SyncStorePath();
    for (auto it = strings.begin(); it != strings.end();)
    {
        if (ini::EqualsIgnoreCase(it->first.first, section))
        {
            it = strings.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (auto it = dirtyStrings.begin(); it != dirtyStrings.end();)
    {
        if (ini::EqualsIgnoreCase(it->first, section))
        {
            it = dirtyStrings.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (auto it = missingStrings.begin(); it != missingStrings.end();)
    {
        if (ini::EqualsIgnoreCase(it->first, section))
        {
            it = missingStrings.erase(it);
        }
        else
        {
            ++it;
        }
    }
    if (ini::EqualsIgnoreCase(section, L"Options"))
    {
        values.clear();
        dirtyOptions.clear();
        defaultOptions.clear();
    }
    if (ini::EqualsIgnoreCase(section, L"Recent Files"))
    {
        recentValid = false;
    }
    if (persistent)
    {
        store.DeleteSection(section);
    }
}

bool AppSettings::HasSection(const wchar_t* section) const
{
    SyncStorePath();
    if (!persistent)
    {
        for (auto it = strings.lower_bound({section, L""});
             it != strings.end() && ini::EqualsIgnoreCase(it->first.first, section); ++it)
        {
            if (!missingStrings.contains(it->first))
            {
                return true;
            }
        }
        return false;
    }
    return store.HasSection(section);
}

bool AppSettings::HasKey(const wchar_t* section, const wchar_t* key) const
{
    SyncStorePath();
    if (!persistent)
    {
        const auto name = std::make_pair(std::wstring(section), std::wstring(key));
        return strings.contains(name) && !missingStrings.contains(name);
    }
    return store.HasKey(section, key);
}

bool AppSettings::SaveOption(UINT command) const
{
    if (!persistent)
    {
        return true;
    }
    SyncStorePath();
    auto key = L"Command" + std::to_wstring(command);
    auto value = std::to_wstring(Get(command));
    ini::PendingChanges single;
    single.SetRaw(L"Options", key, value);
    ini::IniDocument merged;
    if (!ini::IniStore::CommitMutations(path, single, &merged))
    {
        return false;
    }
    dirtyOptions.erase(command);
    defaultOptions.erase(command);
    auto optName = std::make_pair(std::wstring(L"Options"), key);
    strings.erase(optName);
    missingStrings.erase(optName);
    store.RefreshDocumentPreservingPending(std::move(merged), L"Options", key);
    return true;
}

bool AppSettings::Save() const
{
    if (!persistent)
    {
        return true;
    }
    SyncStorePath();

    for (UINT command : defaultOptions)
    {
        if (dirtyOptions.contains(command))
        {
            continue;
        }
        auto key = L"Command" + std::to_wstring(command);
        auto text = std::to_wstring(values.at(command));
        store.SetRawIfMissing(L"Options", key, text);
    }
    for (UINT command : dirtyOptions)
    {
        auto key = L"Command" + std::to_wstring(command);
        auto text = std::to_wstring(values.at(command));
        store.SetRaw(L"Options", key, text);
    }
    for (auto it = dirtyStrings.begin(); it != dirtyStrings.end();)
    {
        const auto& name = *it;
        if (ini::EqualsIgnoreCase(name.first, L"Options"))
        {
            it = dirtyStrings.erase(it);
            continue;
        }
        store.SetRaw(name.first, name.second, ini::EncodeProfileValue(strings.at(name)));
        ++it;
    }

    if (!store.Commit())
    {
        return false;
    }

    dirtyOptions.clear();
    defaultOptions.clear();
    dirtyStrings.clear();
    missingStrings.clear();
    values.clear();
    strings.clear();
    recentValid = false;
    return true;
}

void AppSettings::UpdateRecentFiles(const std::filesystem::path& file, int count, recent::Change change)
{
    if (change == recent::Change::Keep)
    {
        return;
    }
    count = std::clamp(count, 32, 4096);
    if (!recentValid || recentSlots.size() != static_cast<size_t>(count))
    {
        recentSlots.clear();
        recentSlots.reserve(count);
        for (int i = 0; i < count; ++i)
        {
            recentSlots.push_back(ReadString(L"Recent Files", std::to_wstring(i).c_str()));
        }
    }
    auto next = recent::Updated(recentSlots, file.native(), change, count,
                                [](const std::wstring& a, const std::wstring& b)
                                {
                                    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
                                });
    next.resize(count);
    for (int i = 0; i < count; ++i)
    {
        if (next[i] != recentSlots[i])
        {
            WriteString(L"Recent Files", std::to_wstring(i).c_str(), next[i]);
        }
    }
    recentSlots = std::move(next);
    recentValid = true;
}
