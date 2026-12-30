#pragma once
#include "LazySearch.h"
#include <deque>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <map>
#include "ThreadPool.h"
#include "SearchWork.h"

namespace files
{
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../../tests/hooks/FileSearch.h.01.inc"
#endif
struct FileIdentity
{
    unsigned long long volume = 0, high = 0, low = 0;
    bool operator==(const FileIdentity&) const = default;
};
std::optional<FileIdentity> QueryIdentity(const std::filesystem::path& path);
class OpenFileIndex
{
    struct Hash
    {
        size_t operator()(const FileIdentity& value) const noexcept
        {
            return static_cast<size_t>(value.volume ^ value.high ^ value.low);
        }
    };
    std::vector<std::filesystem::path> paths;
    struct PathLess
    {
        bool operator()(const std::wstring& a, const std::wstring& b) const noexcept
        {
            return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()),
                                        TRUE) == CSTR_LESS_THAN;
        }
    };
    std::unordered_map<FileIdentity, std::vector<size_t>, Hash> identities;
    std::map<std::wstring, std::vector<size_t>, PathLess> names;
    std::vector<size_t> unresolved;

  public:
    explicit OpenFileIndex(std::vector<std::filesystem::path> open = {});
    bool Empty() const noexcept
    {
        return paths.empty();
    }
    std::optional<size_t> Find(const std::filesystem::path& path) const;
    std::optional<size_t> Find(const std::filesystem::path& path, const std::optional<FileIdentity>& identity) const;
};
struct DirectorySearchOptions
{
    std::filesystem::path root;
    std::wstring filter = L"*.*";
    bool recursive = true, hidden = false;
    unsigned workers = 0;
    size_t maxQueuedResults = 64;
    size_t maxQueuedBytes = 16 * 1024 * 1024;
};
// Incremental depth-first traversal: memory follows directory depth, not file count.
class SearchWalker
{
    DirectorySearchOptions options;
    struct Directory;
    std::vector<std::unique_ptr<Directory>> stack;
    bool started = false;

    std::optional<std::filesystem::path> NextImpl(const std::atomic<bool>& cancel, size_t& errors,
                                                  unsigned long long* sizeHint);

  public:
    explicit SearchWalker(DirectorySearchOptions value);
    ~SearchWalker();
    std::optional<std::filesystem::path> Next(const std::atomic<bool>& cancel, size_t& errors);
    std::optional<std::filesystem::path> Next(const std::atomic<bool>& cancel, size_t& errors,
                                              unsigned long long& sizeHint);
};
struct ReplacementTarget
{
    large::Position utf8Start, utf8End, nativeStart, nativeEnd;
};
// Four-offset records reuse the bounded disk archive; Finder display stays on the pre-edit snapshot.
class ReplacementTargets
{
    large::HitArchive archive;

  public:
    void Append(ReplacementTarget target)
    {
        large::SearchHit hit;
        hit.start = target.utf8Start;
        hit.end = target.utf8End;
        hit.line = target.nativeStart;
        hit.lineStart = target.nativeEnd;
        archive.Append(hit);
    }
    size_t Count() const
    {
        return archive.Count();
    }
    std::vector<ReplacementTarget> Page(size_t first, size_t count) const
    {
        std::vector<ReplacementTarget> targets;
        for (const auto& hit : archive.Page(first, count))
        {
            targets.push_back({hit.start, hit.end, hit.line, hit.lineStart});
        }
        return targets;
    }
};
// Sequential edits retain original source intervals and stable final-output replacement spans.
struct ReplacementEdit
{
    large::Position sourceStart, sourceEnd, resultStart, resultEnd;
};
class ReplacementEdits
{
    ReplacementTargets records;

  public:
    void Append(ReplacementEdit edit)
    {
        records.Append({edit.sourceStart, edit.sourceEnd, edit.resultStart, edit.resultEnd});
    }
    size_t Count() const
    {
        return records.Count();
    }
    std::vector<ReplacementEdit> Page(size_t first, size_t count) const
    {
        std::vector<ReplacementEdit> edits;
        for (const auto& record : records.Page(first, count))
        {
            edits.push_back({record.utf8Start, record.utf8End, record.nativeStart, record.nativeEnd});
        }
        return edits;
    }
};
struct FileSearchMatch
{
    size_t start, end, line, lineStart;
};
struct FileSearchResult
{
    std::filesystem::path path;
    bool openDocument = false;
    std::shared_ptr<ReplacementTargets> replacementTargets;
    std::shared_ptr<const large::Document::Snapshot> snapshot;
    std::shared_ptr<large::HitArchive> archive;
    unsigned long long originalSize = 0, originalWriteTime = 0;
};
// Worker-only search over an immutable UTF-8 snapshot; offsets and line metadata are spooled.
FileSearchResult SearchSnapshot(const large::Document::Snapshot& snapshot, large::SearchOptions pattern,
                                const std::atomic<bool>& cancel);
// Each worker callback owns its matcher. Workers never access editor windows or documents.
class FileSearch
{
    struct State;
    std::shared_ptr<State> state;
    void Start();

  public:
    FileSearch(const DirectorySearchOptions& options, large::SearchOptions search,
               std::vector<std::filesystem::path> openDocuments = {}, std::function<void()> onNotify = {});
    ~FileSearch();
    void Stop();
    bool Poll(FileSearchResult& result);
    bool HasQueuedResults() const;
    size_t QueuedCount() const;
    size_t QueuedBytes() const;
    bool Done();
    size_t Errors() const;
    std::shared_ptr<work::SearchPermit> WorkerPermit() const;
};

} // namespace files
