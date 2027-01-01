#pragma once
#include "IniStore.h"
#include "RecentFiles.h"
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <windows.h>

class AppSettings
{
  public:
    std::filesystem::path path;
    bool persistent = true;
    bool portable = false;

    void Initialize(bool testMode = false);
    int Get(UINT command, int fallback = 0) const;
    void Set(UINT command, int value);

    std::wstring ReadString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback = L"") const;
    void WriteString(const wchar_t* section, const wchar_t* key, const std::wstring& value);

    std::wstring ReadRawString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback = L"") const;
    std::optional<std::wstring> TryReadRawString(const wchar_t* section, const wchar_t* key) const;
    int ReadInt(const wchar_t* section, const wchar_t* key, int fallback = 0) const;
    void WriteRawString(const wchar_t* section, const wchar_t* key, const std::wstring& value);
    void DeleteKey(const wchar_t* section, const wchar_t* key);
    void DeleteSection(const wchar_t* section);
    bool HasSection(const wchar_t* section) const;
    bool HasKey(const wchar_t* section, const wchar_t* key) const;

    void RecordRecentFile(const std::filesystem::path& file, int count)
    {
        UpdateRecentFiles(file, count, recent::Change::Record);
    }
    void UpdateRecentFiles(const std::filesystem::path& file, int count, recent::Change change);
    bool Save() const;
    bool SaveOption(UINT command) const;

  private:
    struct CaseInsensitivePairLess
    {
        using is_transparent = void;
        bool operator()(const std::pair<std::wstring, std::wstring>& left,
                        const std::pair<std::wstring, std::wstring>& right) const noexcept
        {
            const int sectionCmp = ini::CompareIgnoreCase(left.first, right.first);
            if (sectionCmp != 0)
            {
                return sectionCmp < 0;
            }
            return ini::CompareIgnoreCase(left.second, right.second) < 0;
        }
    };

    void SyncStorePath() const;

    mutable ini::IniStore store;
    mutable std::filesystem::path syncedPath;
    mutable std::set<UINT> dirtyOptions, defaultOptions;
    mutable std::set<std::pair<std::wstring, std::wstring>, CaseInsensitivePairLess> dirtyStrings, missingStrings;
    std::vector<std::wstring> recentSlots;
    mutable bool recentValid = false;
    mutable std::map<UINT, int> values;
    mutable std::map<std::pair<std::wstring, std::wstring>, std::wstring, CaseInsensitivePairLess> strings;
};
