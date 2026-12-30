#include "DirectoryWatch.h"
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <string_view>
#include <algorithm>
#include <cstring>

namespace
{
#ifdef MULTIPAD4_DIRECTORY_WATCH_TEST
std::mutex identityQueryHookMutex;
std::condition_variable identityQueryHookIdle;
DirectoryWatch::IdentityQueryHook identityQueryHook = nullptr;
void* identityQueryHookContext = nullptr;
size_t activeIdentityQueryHooks = 0;
#endif

std::wstring Fold(std::wstring value)
{
    if (!value.empty())
    {
        CharUpperBuffW(value.data(), static_cast<DWORD>(value.size()));
    }
    return value;
}

struct FileIdKey
{
    FILE_ID_INFO info{};
    bool valid = false;
    bool operator==(const FileIdKey& other) const noexcept
    {
        return valid == other.valid && (!valid || std::memcmp(&info, &other.info, sizeof(info)) == 0);
    }
    explicit operator bool() const noexcept
    {
        return valid;
    }
};

struct FileIdKeyHash
{
    size_t operator()(const FileIdKey& key) const noexcept
    {
        if (!key.valid)
        {
            return 0;
        }
        return std::hash<std::string_view>{}(
            std::string_view(reinterpret_cast<const char*>(&key.info), sizeof(key.info)));
    }
};

FileIdKey FileIdentity(HANDLE file)
{
    FileIdKey key;
    if (GetFileInformationByHandleEx(file, FileIdInfo, &key.info, sizeof(key.info)))
    {
        key.valid = true;
    }
    return key;
}

FileIdKey FileIdentity(const std::filesystem::path& path)
{
    HANDLE file =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return {};
    }
    const auto identity = FileIdentity(file);
    CloseHandle(file);
    return identity;
}

struct Pending
{
    bool posted = false;
    std::unordered_map<UINT_PTR, DirectoryWatch::Change> changes;
};
std::mutex pendingMutex;
std::unordered_map<HWND, Pending> pending;

void QueueBatch(HWND owner, const std::vector<DirectoryWatch::Change>& changes)
{
    if (changes.empty())
    {
        return;
    }
    std::lock_guard lock(pendingMutex);
    auto& batch = pending[owner];
    for (const auto& change : changes)
    {
        batch.changes[change.token] = change;
    }
    if (!batch.posted)
    {
        batch.posted = PostMessageW(owner, WM_FILE_CHANGE, 0, 0) != FALSE;
    }
}
} // namespace

struct DirectoryWatch::State
{
    inline static std::unordered_map<HWND, std::unordered_map<std::string, std::weak_ptr<State>>> registry;
    static constexpr size_t maxNegativeCacheEntries = 4096;
    static constexpr size_t maxPendingQueries = 4096;

    struct EventItem
    {
        DWORD action;
        std::wstring name;
        std::wstring folded;
    };

    HWND owner;
    std::filesystem::path path;
    std::string registryKey;
    HANDLE directory = INVALID_HANDLE_VALUE;
    PTP_IO io = nullptr;
    OVERLAPPED overlapped{};
    alignas(DWORD) BYTE buffer[16384]{};
    std::mutex mutex;
    std::atomic<bool> stopping{false};
    bool armed = false;
    DWORD error = ERROR_SUCCESS;
    uint64_t cacheGeneration = 0;
    // One callback owns the active batch. Later callbacks only read it and collect the next batch.
    uint64_t queryGeneration = 0;
    std::unordered_set<std::wstring> activeQueries;
    std::unordered_set<std::wstring> pendingQueries;
    std::unordered_map<UINT_PTR, Change> subscribers;
    std::unordered_map<std::wstring, std::vector<UINT_PTR>> names;
    std::unordered_map<UINT_PTR, FileIdKey> identities;
    std::unordered_map<FileIdKey, std::vector<UINT_PTR>, FileIdKeyHash> tokensByFile;
    // Candidate negative cache for unfamiliar names; invalidated on create, delete,
    // rename, relink, overflow rescan, and subscription/identity changes.
    std::unordered_map<std::wstring, std::vector<std::wstring>> negativeCache;

    State(HWND owner, HANDLE directory, const std::filesystem::path& path, const std::string& registryKey)
        : owner(owner), path(path), registryKey(registryKey), directory(directory)
    {
        io = CreateThreadpoolIo(directory, Complete, this, nullptr);
        if (!io)
        {
            error = GetLastError();
        }
    }
    ~State()
    {
        {
            std::lock_guard lock(mutex);
            stopping.store(true, std::memory_order_release);
            if (io)
            {
                CancelIoEx(directory, &overlapped);
            }
        }
        if (io)
        {
            WaitForThreadpoolIoCallbacks(io, FALSE);
            CloseThreadpoolIo(io);
        }
        CloseHandle(directory);
        auto batch = registry.find(owner);
        if (batch != registry.end())
        {
            auto entry = batch->second.find(registryKey);
            // A failed backend may already have a live replacement under the same key.
            if (entry != batch->second.end() && entry->second.expired())
            {
                batch->second.erase(entry);
            }
            if (batch->second.empty())
            {
                registry.erase(batch);
            }
        }
    }
    void InvalidateNegativeCache()
    {
        negativeCache.clear();
        ++cacheGeneration;
    }
    void InvalidateNegativeCacheEntry(const std::wstring& folded)
    {
        negativeCache.erase(folded);
        ++cacheGeneration;
    }
    bool IsNegativeCached(const std::wstring& folded, const std::wstring& exact) const
    {
        const auto found = negativeCache.find(folded);
        if (found == negativeCache.end())
        {
            return false;
        }
        return std::find(found->second.begin(), found->second.end(), exact) != found->second.end();
    }
    void InsertNegativeCache(const std::wstring& folded, const std::wstring& exact)
    {
        if (negativeCache.size() >= maxNegativeCacheEntries && !negativeCache.contains(folded))
        {
            negativeCache.clear();
        }
        auto& bucket = negativeCache[folded];
        if (bucket.size() >= 16)
        {
            bucket.clear();
        }
        if (std::find(bucket.begin(), bucket.end(), exact) == bucket.end())
        {
            bucket.push_back(exact);
        }
    }
    bool Arm()
    {
        if (stopping.load(std::memory_order_relaxed) || error != ERROR_SUCCESS)
        {
            return false;
        }
        if (armed)
        {
            return true;
        }
        overlapped = {};
        StartThreadpoolIo(io);
        if (ReadDirectoryChangesW(directory, buffer, sizeof(buffer), FALSE,
                                  FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES |
                                      FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
                                  nullptr, &overlapped, nullptr))
        {
            armed = true;
            return true;
        }
        error = GetLastError();
        CancelThreadpoolIo(io);
        return false;
    }
    bool BeginQueryBatch()
    {
        if (!activeQueries.empty() || pendingQueries.empty())
        {
            return false;
        }
        activeQueries.swap(pendingQueries);
        queryGeneration = cacheGeneration;
        return true;
    }
    void Reconcile()
    {
        InvalidateNegativeCache();
        pendingQueries.clear();
        std::vector<Change> notifications;
        notifications.reserve(subscribers.size());
        for (auto [subscriberToken, change] : subscribers)
        {
            change.error = error;
            notifications.push_back(change);
        }
        QueueBatch(owner, notifications);
    }
    static void CALLBACK Complete(PTP_CALLBACK_INSTANCE instance, void* context, void*, ULONG status, ULONG_PTR bytes,
                                  PTP_IO)
    {
        auto& self = *static_cast<State*>(context);
        std::vector<DirectoryWatch::Change> notifications;

        {
            std::lock_guard lock(self.mutex);
            self.armed = false;
            if (self.stopping.load(std::memory_order_relaxed) || status == ERROR_OPERATION_ABORTED)
            {
                return;
            }

            bool reconcile = status != ERROR_SUCCESS || bytes == 0 || bytes > sizeof(self.buffer);
            std::vector<EventItem> events;
            if (!reconcile)
            {
                size_t offset = 0;
                for (;;)
                {
                    constexpr size_t header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
                    if (offset + header > bytes)
                    {
                        reconcile = true;
                        break;
                    }
                    const auto& item = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(self.buffer + offset);
                    if (item.FileNameLength % sizeof(wchar_t) || item.FileNameLength > bytes - offset - header)
                    {
                        reconcile = true;
                        break;
                    }
                    std::wstring name(item.FileName, item.FileNameLength / sizeof(wchar_t));
                    std::wstring folded = Fold(name);
                    if (item.Action == FILE_ACTION_RENAMED_OLD_NAME || item.Action == FILE_ACTION_RENAMED_NEW_NAME ||
                        name.find(L'~') != std::wstring::npos ||
                        ((item.Action == FILE_ACTION_ADDED || item.Action == FILE_ACTION_REMOVED) &&
                         self.names.contains(folded)))
                    {
                        reconcile = true;
                    }
                    events.push_back({item.Action, std::move(name), std::move(folded)});
                    if (!item.NextEntryOffset)
                    {
                        break;
                    }
                    if (item.NextEntryOffset < header + item.FileNameLength || item.NextEntryOffset % alignof(DWORD) ||
                        item.NextEntryOffset > bytes - offset)
                    {
                        reconcile = true;
                        break;
                    }
                    offset += item.NextEntryOffset;
                }
            }

            self.error = status == ERROR_NOTIFY_ENUM_DIR ? ERROR_SUCCESS : status;
            // Rearm under the same mutex teardown uses, before any UI or disk queries.
            if (!self.Arm())
            {
                reconcile = true;
            }

            if (reconcile)
            {
                self.Reconcile();
                return;
            }

            if (self.subscribers.empty())
            {
                return;
            }

            std::unordered_set<FileIdKey, FileIdKeyHash> expanded;
            for (auto& event : events)
            {
                const auto found = self.names.find(event.folded);
                if (found != self.names.end())
                {
                    for (auto token : found->second)
                    {
                        const auto& identity = self.identities.at(token);
                        if (!identity)
                        {
                            notifications.push_back(self.subscribers.at(token));
                        }
                        else if (expanded.insert(identity).second)
                        {
                            for (auto sibling : self.tokensByFile.at(identity))
                            {
                                notifications.push_back(self.subscribers.at(sibling));
                            }
                        }
                    }
                    continue;
                }

                const bool lifecycleChange = event.action == FILE_ACTION_ADDED || event.action == FILE_ACTION_REMOVED;
                if (lifecycleChange)
                {
                    // Reopening a replaced link can no longer identify the target of its earlier write.
                    if (self.pendingQueries.contains(event.name) || self.activeQueries.contains(event.name))
                    {
                        self.Reconcile();
                        return;
                    }
                    self.InvalidateNegativeCacheEntry(event.folded);
                }
                if (event.action == FILE_ACTION_REMOVED)
                {
                    continue;
                }
                if (!lifecycleChange && self.IsNegativeCached(event.folded, event.name))
                {
                    continue;
                }
                if (self.queryGeneration != self.cacheGeneration || !self.activeQueries.contains(event.name))
                {
                    self.pendingQueries.insert(std::move(event.name));
                    if (self.pendingQueries.size() > maxPendingQueries)
                    {
                        self.Reconcile();
                        return;
                    }
                }
            }

            QueueBatch(self.owner, notifications);
            if (!self.BeginQueryBatch())
            {
                return;
            }
        }

        CallbackMayRunLong(instance);
        for (;;)
        {
            // Publish each match before another disk lookup can block it.
            const auto current = self.activeQueries.cbegin();
            const auto identity = self.QueryIdentity(*current);
            std::unordered_set<std::wstring>::node_type finished;
            std::lock_guard lock(self.mutex);
            if (self.stopping.load(std::memory_order_relaxed) || self.error != ERROR_SUCCESS)
            {
                return;
            }
            if (!identity)
            {
                self.Reconcile();
                self.activeQueries.clear();
                return;
            }
            finished = self.activeQueries.extract(current);
            self.Publish(finished.value(), identity, notifications);
            if (self.activeQueries.empty() && !self.BeginQueryBatch())
            {
                return;
            }
        }
    }

    FileIdKey QueryIdentity(const std::wstring& name) const
    {
        if (stopping.load(std::memory_order_acquire))
        {
            return {};
        }
        const auto targetPath = path / name;
#ifdef MULTIPAD4_DIRECTORY_WATCH_TEST
        IdentityQueryHook hook = nullptr;
        void* hookContext = nullptr;
        {
            std::lock_guard lock(identityQueryHookMutex);
            hook = identityQueryHook;
            hookContext = identityQueryHookContext;
            if (hook)
            {
                ++activeIdentityQueryHooks;
            }
        }
        if (hook)
        {
            struct HookGuard
            {
                ~HookGuard()
                {
                    std::lock_guard lock(identityQueryHookMutex);
                    if (--activeIdentityQueryHooks == 0)
                    {
                        identityQueryHookIdle.notify_all();
                    }
                }
            } guard;
            hook(hookContext, targetPath);
        }
        if (stopping.load(std::memory_order_acquire))
        {
            return {};
        }
#endif
        return FileIdentity(targetPath);
    }
    void Publish(const std::wstring& name, const FileIdKey& identity, std::vector<Change>& notifications)
    {
        const auto folded = Fold(name);
        const auto aliases = tokensByFile.find(identity);
        if (aliases != tokensByFile.end())
        {
            negativeCache.erase(folded);
            notifications.clear();
            for (auto subscriberToken : aliases->second)
            {
                const auto subscriber = subscribers.find(subscriberToken);
                if (subscriber != subscribers.end())
                {
                    notifications.push_back(subscriber->second);
                }
            }
            QueueBatch(owner, notifications);
        }
        else if (cacheGeneration == queryGeneration)
        {
            InsertNegativeCache(folded, name);
        }
    }
};

DirectoryWatch::DirectoryWatch(HWND owner, UINT_PTR document, const std::filesystem::path& path)
    : path(path), token(
                      []
                      {
                          static UINT_PTR next = 0;
                          return ++next;
                      }())
{
    HANDLE directory = CreateFileW(path.parent_path().c_str(), FILE_LIST_DIRECTORY,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory == INVALID_HANDLE_VALUE)
    {
        error = GetLastError();
        return;
    }
    std::wstring key(32768, L'\0');
    auto length =
        GetFinalPathNameByHandleW(directory, key.data(), static_cast<DWORD>(key.size()), FILE_NAME_NORMALIZED);
    if (!length || length >= key.size())
    {
        error = length ? ERROR_FILENAME_EXCED_RANGE : GetLastError();
        CloseHandle(directory);
        return;
    }
    key.resize(length);
    const auto directoryIdentity = FileIdentity(directory);
    const auto registryKey =
        directoryIdentity
            ? "id:" +
                  std::string(reinterpret_cast<const char*>(&directoryIdentity.info), sizeof(directoryIdentity.info))
            : "path:" + std::string(reinterpret_cast<const char*>(key.data()), key.size() * sizeof(wchar_t));
    // Subscriptions are created and destroyed on the UI thread; callbacks never touch the registry.
    state = State::registry[owner][registryKey].lock();
    if (state)
    {
        bool usable;
        {
            std::lock_guard lock(state->mutex);
            usable = state->error == ERROR_SUCCESS && !state->stopping.load(std::memory_order_relaxed);
        }
        if (!usable)
        {
            state.reset();
        }
    }
    if (state)
    {
        CloseHandle(directory);
    }
    else
    {
        state = std::make_shared<State>(owner, directory, path.parent_path(), registryKey);
        State::registry[owner][registryKey] = state;
    }
    const auto identity = FileIdentity(path);
    std::wstring alias(32768, L'\0');
    const auto count = GetLongPathNameW(path.c_str(), alias.data(), static_cast<DWORD>(alias.size()));
    if (count && count < alias.size())
    {
        alias.resize(count);
    }
    else
    {
        alias.clear();
    }

    std::lock_guard lock(state->mutex);
    state->subscribers.emplace(token, Change{document, token, ERROR_SUCCESS});
    state->identities.emplace(token, identity);
    if (identity)
    {
        state->tokensByFile[identity].push_back(token);
    }
    auto addName = [&](const std::filesystem::path& name)
    {
        auto& tokens = state->names[Fold(name.filename().wstring())];
        if (tokens.empty() || tokens.back() != token)
        {
            tokens.push_back(token);
        }
    };
    addName(path);
    // Cache subscription names only; other hard links resolve their current identity on demand.
    if (!alias.empty())
    {
        addName(alias);
    }
    state->InvalidateNegativeCache();
}

DirectoryWatch::~DirectoryWatch()
{
    if (!state)
    {
        return;
    }
    {
        std::lock_guard lock(state->mutex);
        state->subscribers.erase(token);
        const auto identity = state->identities.at(token);
        if (identity)
        {
            auto& tokens = state->tokensByFile.at(identity);
            std::erase(tokens, token);
            if (tokens.empty())
            {
                state->tokensByFile.erase(identity);
            }
        }
        state->identities.erase(token);
        for (auto& [name, tokens] : state->names)
        {
            std::erase(tokens, token);
        }
        std::erase_if(state->names,
                      [](const auto& entry)
                      {
                          return entry.second.empty();
                      });
        state->InvalidateNegativeCache();
    }
    std::lock_guard lock(pendingMutex);
    auto found = pending.find(state->owner);
    if (found != pending.end())
    {
        found->second.changes.erase(token);
        if (found->second.changes.empty())
        {
            pending.erase(found);
        }
    }
}

bool DirectoryWatch::Arm(bool* replaced)
{
    if (!state)
    {
        return false;
    }
    {
        std::lock_guard lock(state->mutex);
        if (!state->Arm())
        {
            error = state->error;
            if (replaced)
            {
                *replaced = false;
            }
            return false;
        }
    }
    const auto identity = FileIdentity(path);
    std::lock_guard lock(state->mutex);
    auto& previous = state->identities.at(token);
    if (replaced)
    {
        *replaced = previous && identity && identity != previous;
    }
    if (previous != identity)
    {
        if (previous)
        {
            auto& tokens = state->tokensByFile.at(previous);
            std::erase(tokens, token);
            if (tokens.empty())
            {
                state->tokensByFile.erase(previous);
            }
        }
        previous = identity;
        if (identity)
        {
            state->tokensByFile[identity].push_back(token);
        }
        state->InvalidateNegativeCache();
    }
    const auto ok = state->Arm();
    error = state->error;
    return ok;
}

std::vector<DirectoryWatch::Change> DirectoryWatch::Drain(HWND owner)
{
    std::lock_guard lock(pendingMutex);
    std::vector<Change> result;
    auto found = pending.find(owner);
    if (found == pending.end())
    {
        return result;
    }
    result.reserve(found->second.changes.size());
    for (const auto& [token, change] : found->second.changes)
    {
        result.push_back(change);
    }
    pending.erase(found);
    return result;
}

#ifdef MULTIPAD4_DIRECTORY_WATCH_TEST
#include "../../tests/hooks/DirectoryWatch.cpp.01.inc"
#endif
