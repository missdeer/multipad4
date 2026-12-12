#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ini
{

bool EqualsIgnoreCase(std::wstring_view left, std::wstring_view right) noexcept;
int CompareIgnoreCase(std::wstring_view left, std::wstring_view right) noexcept;

struct OrdinalCaseLess
{
    using is_transparent = void;
    bool operator()(std::wstring_view left, std::wstring_view right) const noexcept
    {
        return CompareIgnoreCase(left, right) < 0;
    }
};

struct OrdinalCaseHash
{
    using is_transparent = void;
    size_t operator()(std::wstring_view text) const noexcept;
};

struct OrdinalCaseEqual
{
    using is_transparent = void;
    bool operator()(std::wstring_view left, std::wstring_view right) const noexcept
    {
        return EqualsIgnoreCase(left, right);
    }
};

std::wstring EncodeProfileValue(std::wstring_view value);
std::wstring DecodeProfileValue(std::wstring_view value);
std::wstring ExtractProfileValue(std::wstring_view rawValue);
int ParseProfileInt(std::wstring_view extractedValue, int fallback);

class IniDocument
{
  public:
    enum class LoadStatus
    {
        Loaded,
        NotFound,
        Error
    };

    static LoadStatus LoadFromFile(const std::filesystem::path& path, IniDocument& out);
    static IniDocument ParseBytes(std::string_view bytes);
    static IniDocument ParseText(std::wstring_view text);

    bool HasSection(std::wstring_view section) const;
    bool HasKey(std::wstring_view section, std::wstring_view key) const;
    std::optional<std::wstring> TryGetRaw(std::wstring_view section, std::wstring_view key) const;
    std::wstring GetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view fallback = {}) const;
    int GetInt(std::wstring_view section, std::wstring_view key, int fallback) const;

    void SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void SetRawIfMissing(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void DeleteKey(std::wstring_view section, std::wstring_view key);
    void DeleteSection(std::wstring_view section);
    void Clear();

    std::wstring SerializeText() const;
    std::string SerializeUtf16LE() const;

  private:
    struct Line
    {
        enum class Kind
        {
            Raw,
            KeyValue,
            Deleted
        };
        Kind kind = Kind::Raw;
        std::wstring key;
        std::wstring rawValue;
        std::wstring rawLine;
    };
    struct Section
    {
        std::wstring name;
        std::wstring rawHeader;
        std::vector<Line> lines;
        std::map<std::wstring, size_t, OrdinalCaseLess> keyIndex;
        size_t nextSameSection = static_cast<size_t>(-1);
        bool deleted = false;
    };

    std::vector<std::wstring> preamble;
    std::vector<Section> sections;
    std::map<std::wstring, size_t, OrdinalCaseLess> sectionIndex;

    size_t EnsureSection(std::wstring_view section);
    const Section* FindFirstSection(std::wstring_view section) const;
};

struct PendingChanges
{
    struct KeyMutation
    {
        std::wstring keyName;
        std::optional<std::wstring> rawValue;
        bool onlyIfMissing = false;
    };
    struct SectionMutations
    {
        std::wstring sectionName;
        bool deleteSectionFirst = false;
        std::map<std::wstring, KeyMutation, OrdinalCaseLess> keys;
    };

    std::map<std::wstring, SectionMutations, OrdinalCaseLess> sections;

    bool Empty() const noexcept
    {
        return sections.empty();
    }
    void Clear() noexcept
    {
        sections.clear();
    }

    void SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void SetRawIfMissing(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void DeleteKey(std::wstring_view section, std::wstring_view key);
    void DeleteSection(std::wstring_view section);
    void ClearKey(std::wstring_view section, std::wstring_view key);
    void ApplyTo(IniDocument& doc) const;
};

class IniStore
{
  public:
    void SetPath(const std::filesystem::path& path);
    const std::filesystem::path& Path() const noexcept
    {
        return filePath;
    }

    void InvalidateCache() noexcept;
    void RefreshDocumentPreservingPending(IniDocument merged, std::wstring_view committedSection = {},
                                          std::wstring_view committedKey = {});
    bool EnsureLoaded() const;
    bool IsLoaded() const noexcept
    {
        return loaded;
    }

    bool HasSection(std::wstring_view section) const;
    bool HasKey(std::wstring_view section, std::wstring_view key) const;
    std::optional<std::wstring> TryGetRaw(std::wstring_view section, std::wstring_view key) const;
    std::wstring GetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view fallback = {}) const;
    int GetInt(std::wstring_view section, std::wstring_view key, int fallback) const;

    void SetRaw(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void SetRawIfMissing(std::wstring_view section, std::wstring_view key, std::wstring_view rawValue);
    void DeleteKey(std::wstring_view section, std::wstring_view key);
    void DeleteSection(std::wstring_view section);

    bool HasPendingChanges() const noexcept
    {
        return !pending.Empty();
    }
    bool Commit();
    static bool CommitMutations(const std::filesystem::path& path, const PendingChanges& mutations,
                                IniDocument* mergedOut = nullptr);
    static bool EnsureProfileFile(const std::filesystem::path& path);

  private:
    std::filesystem::path filePath;
    mutable IniDocument document;
    mutable bool loaded = false;
    PendingChanges pending;
};

bool WriteIniFileAtomic(const std::filesystem::path& path, std::string_view bytes);

} // namespace ini
