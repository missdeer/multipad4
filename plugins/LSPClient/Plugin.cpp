// Win32 adaptation of Kate LSP client's lifecycle, revision guards and completion flow.
// Reference: Kate addons/lspclient, Mark Nauwelaerts, MIT (see Kate.License.txt).
#include "PluginInterface.h"
#include "../PluginApi.h"
#include "FileIO.h"
#include "Transport.h"
#include "../../src/win32/IniStore.h"
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>

namespace
{
using namespace lsp;
namespace fs = std::filesystem;
NppData host{};
HINSTANCE instance;
HWND timerWindow;
bool enabled = false, processing = false, reprocessIncoming = false;
std::atomic<bool> transportWakePending{false};
constexpr UINT FormatAfterInput = WM_APP + 1;
constexpr UINT TransportWakeMessage = WM_APP + 2;
enum TimerId : UINT_PTR
{
    TimerSync = 1,
    TimerScheduled = 2,
    TimerRetry = 3,
    TimerHousekeeping = 4,
};
constexpr ULONGLONG SyncDebounceMs = 180;
constexpr ULONGLONG CharActionDelayMs = 200;
constexpr ULONGLONG CompletionRetryDelayMs = 500;
constexpr ULONGLONG InitTimeoutMs = 15000;
constexpr ULONGLONG PendingTimeoutMs = 10000;
constexpr size_t MaxPendingChanges = 512;
constexpr size_t MaxPendingChangeBytes = 2 * 1024 * 1024;
constexpr size_t MaxRootCacheEntries = 256;
enum Option
{
    Documentation,
    AutoSignature,
    IncludeDeclaration,
    Parentheses,
    AutoHover,
    OnTyping,
    OnSave,
    Incremental,
    GotoHighlight,
    DiagnosticNotifications,
    Messages,
    OptionCount
};
bool options[OptionCount]{true, true, true, true, true, false, false, false, true, true, true};
bool suspended = false;
int highlightIndicator = -1;
std::map<UINT_PTR, std::pair<std::vector<Json>, PositionEncoding>> resultTabs;
std::set<HWND> highlightedEditors;
std::vector<UINT_PTR> suspendedBuffers;
int indicator = -1, nextRequest = 1;
std::string lastError;
constexpr size_t MaxDocument = 8 * 1024 * 1024;
LRESULT Host(UINT m, WPARAM w = 0, LPARAM l = 0)
{
    return SendMessageW(host._nppHandle, m, w, l);
}
LRESULT Sci(HWND h, UINT m, WPARAM w = 0, LPARAM l = 0)
{
    return SendMessageW(h, m, w, l);
}
UINT_PTR Active()
{
    return Host(NPPM_GETCURRENTBUFFERID);
}
HWND Editor(UINT_PTR id)
{
    return reinterpret_cast<HWND>(Host(MPM_GETBUFFEREDITORWINDOW, id));
}
std::string Text(HWND h)
{
    const auto length = Sci(h, SCI_GETLENGTH);
    if (length < 0 || length > static_cast<LRESULT>(MaxDocument))
    {
        throw std::runtime_error("LSP is limited to documents up to 8 MiB");
    }
    std::string text(static_cast<size_t>(length) + 1, '\0');
    Sci(h, SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
    text.resize(length);
    return text;
}
struct LspPos
{
    LRESULT line = 0;
    LRESULT character = 0;
};
LspPos EditorPosition(HWND h, LRESULT byte, PositionEncoding encoding)
{
    const LRESULT docLen = Sci(h, SCI_GETLENGTH);
    byte = std::clamp<LRESULT>(byte, 0, docLen);
    const LRESULT line = Sci(h, SCI_LINEFROMPOSITION, byte);
    const LRESULT lineStart = Sci(h, SCI_POSITIONFROMLINE, line);
    LRESULT column = 0;
    switch (encoding)
    {
    case PositionEncoding::Utf8:
        column = byte - lineStart;
        break;
    case PositionEncoding::Utf16:
        column = Sci(h, SCI_COUNTCODEUNITS, lineStart, byte);
        break;
    case PositionEncoding::Utf32:
        column = Sci(h, SCI_COUNTCHARACTERS, lineStart, byte);
        break;
    }
    return {line, column};
}
Json EditorPositionJson(HWND h, LRESULT byte, PositionEncoding encoding)
{
    const auto pos = EditorPosition(h, byte, encoding);
    return {{"line", pos.line}, {"character", pos.character}};
}
size_t EditorOffset(HWND h, const Json& position, PositionEncoding encoding, bool clamp = false)
{
    if (!position.at("line").is_number_integer() || !position.at("character").is_number_integer())
    {
        throw std::runtime_error("Non-integer LSP position");
    }
    const auto line = position.at("line").get<int64_t>(), column = position.at("character").get<int64_t>();
    if (line < 0 || column < 0 || column > INT_MAX)
    {
        throw std::runtime_error("LSP position out of range");
    }
    if (line >= Sci(h, SCI_GETLINECOUNT))
    {
        if (clamp)
        {
            return static_cast<size_t>(Sci(h, SCI_GETLENGTH));
        }
        throw std::runtime_error("LSP line out of range");
    }
    const auto start = Sci(h, SCI_POSITIONFROMLINE, line);
    const auto end = Sci(h, SCI_GETLINEENDPOSITION, line);
    if (encoding == PositionEncoding::Utf8)
    {
        if (clamp && column > end - start)
        {
            return static_cast<size_t>(end);
        }
        const auto byte = start + static_cast<LRESULT>(column);
        if (byte < start || byte > end)
        {
            throw std::runtime_error("LSP column out of range");
        }
        if (byte < end && (Sci(h, SCI_GETCHARAT, byte) & 0xc0) == 0x80)
        {
            throw std::runtime_error("LSP column out of range");
        }
        return static_cast<size_t>(byte);
    }
    if (encoding == PositionEncoding::Utf32)
    {
        if (clamp && column > Sci(h, SCI_COUNTCHARACTERS, start, end))
        {
            return static_cast<size_t>(end);
        }
        const auto byte = Sci(h, SCI_POSITIONRELATIVE, start, static_cast<LPARAM>(column));
        if (byte < start || byte > end || Sci(h, SCI_COUNTCHARACTERS, start, byte) != column)
        {
            throw std::runtime_error("LSP column out of range");
        }
        return static_cast<size_t>(byte);
    }
    if (clamp && column > Sci(h, SCI_COUNTCODEUNITS, start, end))
    {
        return static_cast<size_t>(end);
    }
    const auto byte = Sci(h, SCI_POSITIONRELATIVECODEUNITS, start, column);
    if (byte < start || byte > end || Sci(h, SCI_COUNTCODEUNITS, start, byte) != column)
    {
        throw std::runtime_error("LSP column out of range");
    }
    return static_cast<size_t>(byte);
}
fs::path Path(UINT_PTR id)
{
    auto length = Host(MPM_GETBUFFERFILEPATH, id);
    if (length <= 0)
    {
        return {};
    }
    std::wstring value(length + 1, L'\0');
    Host(MPM_GETBUFFERFILEPATH, id, reinterpret_cast<LPARAM>(value.data()));
    value.resize(length);
    return value;
}
std::string Uri(const fs::path& path)
{
    wchar_t url[65536];
    DWORD size = _countof(url);
    if (FAILED(UrlCreateFromPathW(path.c_str(), url, &size, 0)))
    {
        throw std::runtime_error("Cannot create document URI");
    }
    return files::ToUtf8(url);
}
fs::path FromUri(const std::string& uri)
{
    auto wide = files::FromUtf8(uri);
    if (!wide.starts_with(L"file://"))
    {
        throw std::runtime_error("Only file URIs are supported");
    }
    wchar_t path[32768];
    DWORD length = _countof(path);
    if (FAILED(PathCreateFromUrlW(wide.c_str(), path, &length, 0)))
    {
        throw std::runtime_error("Invalid file URI");
    }
    return path;
}
fs::path Config()
{
    const auto length = Host(NPPM_GETPLUGINSCONFIGDIR);
    if (length <= 0)
    {
        throw std::runtime_error("Plugin configuration directory unavailable");
    }
    std::wstring value(length + 1, '\0');
    if (!Host(NPPM_GETPLUGINSCONFIGDIR, value.size(), reinterpret_cast<LPARAM>(value.data())))
    {
        throw std::runtime_error("Cannot read plugin configuration directory");
    }
    value.resize(length);
    return fs::path(value) / L"LSPClient.json";
}
void Log(const std::string& text) noexcept
{
    try
    {
        std::ofstream output(Config().parent_path() / L"LSPClient-client.log", std::ios::app);
        SYSTEMTIME now{};
        GetLocalTime(&now);
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u ", now.wYear, now.wMonth, now.wDay, now.wHour,
                 now.wMinute, now.wSecond);
        output << stamp << text << '\n';
    }
    catch (...)
    {
    }
}
struct Session
{
    std::unique_ptr<Transport> transport;
    ~Session()
    {
        Transport::Retire(std::move(transport));
    }
    fs::path stderrFile;
    Json capabilities, settings;
    fs::path root;
    PositionEncoding encoding = PositionEncoding::Utf16;
    bool ready = false, failed = false;
    ULONGLONG started = GetTickCount64();
    int initialize = 0;
    std::deque<Json> deferred;
    int SyncKind() const
    {
        const auto sync = capabilities.value("textDocumentSync", Json(0));
        return sync.is_number() ? sync.get<int>() : sync.value("change", 0);
    }
    bool Supports(const char* name) const
    {
        auto it = capabilities.find(name);
        return ready && !failed && it != capabilities.end() && (it->is_object() || *it == true);
    }
    bool CanComplete() const
    {
        const auto provider = capabilities.find("completionProvider");
        return provider != capabilities.end() && provider->is_object();
    }
    void Send(std::string_view method, Json params)
    {
        if (!transport)
        {
            throw std::runtime_error("Language server is not running");
        }
        transport->Send({{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}});
    }
};
struct PendingRange
{
    bool isDelete = false;
    LRESULT position = 0;
    LRESULT length = 0;
    LspPos start{};
    LspPos end{};
};
struct TextChange
{
    LspPos start{};
    LspPos end{};
    std::string text;
};
struct Document
{
    UINT_PTR id = 0;
    HWND editor = nullptr;
    Session* session = nullptr;
    fs::path path;
    std::string uri, language;
    int version = 0;
    uint64_t revision = 0;
    bool opened = false, dirty = true, disabled = false, pendingFullSync = false;
    bool syncRejected = false;
    ULONGLONG changed = 0;
    LspPos syncedEnd{};
    std::optional<PendingRange> pendingEdit;
    std::vector<TextChange> pendingChanges;
    size_t pendingChangeBytes = 0;
    std::vector<Json> diagnostics;
    std::vector<std::pair<LRESULT, LRESULT>> selections;
    std::pair<LRESULT, LRESULT> expanded;

    bool NeedsSyncTimer() const
    {
        return dirty && !syncRejected && !disabled && session->ready && !session->failed;
    }
};
struct ServerConfigEntry
{
    std::string languageId;
    std::vector<std::string> extensions;
    std::vector<std::string> rootMarkers;
    std::wstring command;
    Json initializationOptions;
    Json settings;
};
struct ConfigCache
{
    fs::path path;
    ULONGLONG lastWriteTime = 0;
    ULONGLONG fileSize = 0;
    bool loaded = false;
    uint64_t version = 0;
    std::vector<ServerConfigEntry> entries;
} configCache;
struct RootCacheKey
{
    std::wstring directory;
    size_t serverIndex = 0;
    bool operator<(const RootCacheKey& other) const
    {
        return std::tie(serverIndex, directory) < std::tie(other.serverIndex, other.directory);
    }
};
std::map<RootCacheKey, fs::path> rootCache;
uint64_t rootCacheVersion = 0;
std::map<std::wstring, std::unique_ptr<Session>> sessions;
std::map<UINT_PTR, Document> documents;
struct Pending
{
    std::string method;
    UINT_PTR buffer;
    uint64_t revision, epoch, hoverEpoch;
    LRESULT caret, position;
    ULONGLONG started;
    Session* session;
};
std::map<int, Pending> pending;
std::optional<Pending> completionRetry;
ULONGLONG completionRetryAt = 0;
uint64_t epoch = 0, hoverEpoch = 0;
std::string scheduledMethod;
ULONGLONG scheduledAt = 0;
struct Completion
{
    UINT_PTR buffer = 0;
    uint64_t revision = 0;
    LRESULT start = 0;
    std::map<std::string, Json> items;
    LRESULT separator = ' ', typeSeparator = '?', order = 0, chooseSingle = 0, popupOptions = 0;
} completion;
std::vector<Json> signatures;
size_t signatureIndex = 0;
UINT_PTR signatureBuffer = 0;
LRESULT signatureAnchor = 0;

void PostTransportWake() noexcept
{
    if (timerWindow && !transportWakePending.exchange(true, std::memory_order_acq_rel))
    {
        PostMessageW(timerWindow, TransportWakeMessage, 0, 0);
    }
}
void ScheduleSyncTimer();
void ScheduleScheduledTimer();
void ScheduleRetryTimer();
void ScheduleHousekeepingTimer();

void ClearCompletion(bool cancel = true)
{
    auto previous = std::move(completion);
    completion = {};
    if (auto h = Editor(previous.buffer))
    {
        if (cancel)
        {
            Sci(h, SCI_AUTOCCANCEL);
        }
        Sci(h, SCI_AUTOCSETSEPARATOR, previous.separator);
        Sci(h, SCI_AUTOCSETTYPESEPARATOR, previous.typeSeparator);
        Sci(h, SCI_AUTOCSETORDER, previous.order);
        Sci(h, SCI_AUTOCSETCHOOSESINGLE, previous.chooseSingle);
        Sci(h, SCI_AUTOCSETOPTIONS, previous.popupOptions);
    }
}
void ClearDiagnostics(Document& d)
{
    if (d.diagnostics.empty())
    {
        return;
    }
    auto h = Editor(d.id);
    if (h && indicator >= 0)
    {
        Sci(h, SCI_SETINDICATORCURRENT, indicator);
        Sci(h, SCI_INDICATORCLEARRANGE, 0, Sci(h, SCI_GETLENGTH));
    }
    d.diagnostics.clear();
}
void ClearHighlights(HWND);
void Stop()
{
    enabled = false;
    completionRetry.reset();
    scheduledMethod.clear();
    transportWakePending.store(false, std::memory_order_release);
    ++epoch;
    ClearCompletion();
    for (auto& [id, d] : documents)
    {
        ClearHighlights(d.editor);
        ClearDiagnostics(d);
        Host(MPM_SETEXTERNALCOMPLETION, id, FALSE);
        if (auto h = Editor(id))
        {
            Sci(h, SCI_CALLTIPCANCEL);
        }
    }
    // The process job also stops descendants when a server ignores shutdown.
    for (auto& [key, s] : sessions)
    {
        if (!s->failed)
        {
            try
            {
                s->transport->Send(
                    {{"jsonrpc", "2.0"}, {"id", nextRequest++}, {"method", "shutdown"}, {"params", nullptr}});
            }
            catch (...)
            {
            }
        }
    }
    documents.clear();
    pending.clear();
    sessions.clear();
    signatures.clear();
    signatureBuffer = 0;
    if (timerWindow)
    {
        for (UINT_PTR id : {TimerSync, TimerScheduled, TimerRetry, TimerHousekeeping})
        {
            KillTimer(timerWindow, id);
        }
    }
}
void Error(const std::exception& e, bool display = false)
{
    lastError = e.what();
    Log(lastError);
    if (dynamic_cast<const InvalidMessage*>(&e))
    {
        wchar_t message[256]{};
        if (LoadStringW(instance, 1, message, _countof(message)))
        {
            lastError = files::ToUtf8(message);
        }
    }
    if (display)
    {
        MessageBoxW(host._nppHandle, files::FromUtf8(lastError).c_str(), L"LSP Client", MB_OK | MB_ICONERROR);
    }
}
const std::vector<ServerConfigEntry>& ReadConfig(bool forceReload = false)
{
    const auto path = Config();
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs))
    {
        configCache.loaded = false;
        throw std::runtime_error("Use LSP Client > More Options > Configure Servers first");
    }
    const ULONGLONG writeTime =
        (static_cast<ULONGLONG>(attrs.ftLastWriteTime.dwHighDateTime) << 32) | attrs.ftLastWriteTime.dwLowDateTime;
    const ULONGLONG fileSize = (static_cast<ULONGLONG>(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
    if (!forceReload && configCache.loaded && configCache.path == path && configCache.lastWriteTime == writeTime &&
        configCache.fileSize == fileSize)
    {
        return configCache.entries;
    }
    std::ifstream input(path);
    if (!input)
    {
        configCache.loaded = false;
        throw std::runtime_error("Use LSP Client > More Options > Configure Servers first");
    }
    auto config = Json::parse(input);
    if (!config.is_object() || !config.contains("servers") || !config["servers"].is_array())
    {
        configCache.loaded = false;
        throw std::runtime_error("Expected a servers array in LSPClient.json");
    }
    std::vector<ServerConfigEntry> parsed;
    for (const auto& entry : config.at("servers"))
    {
        if (!entry.value("enabled", true))
        {
            continue;
        }
        ServerConfigEntry server;
        server.extensions = entry.at("extensions").get<std::vector<std::string>>();
        server.languageId = entry.at("languageId").get<std::string>();
        server.rootMarkers = entry.value("rootMarkers", std::vector<std::string>{".git"});
        auto args = entry.at("command").get<std::vector<std::string>>();
        if (args.empty() || args.front().empty())
        {
            throw std::runtime_error("Empty language-server command");
        }
        for (const auto& arg : args)
        {
            if (!server.command.empty())
            {
                server.command += L' ';
            }
            server.command += Quote(files::FromUtf8(arg));
        }
        server.initializationOptions = entry.value("initializationOptions", Json(nullptr));
        server.settings = entry.value("settings", Json::object());
        parsed.push_back(std::move(server));
    }
    configCache.path = path;
    configCache.lastWriteTime = writeTime;
    configCache.fileSize = fileSize;
    configCache.loaded = true;
    ++configCache.version;
    configCache.entries = std::move(parsed);
    rootCache.clear();
    rootCacheVersion = configCache.version;
    return configCache.entries;
}
fs::path ResolveRoot(const fs::path& startDirectory, size_t serverIndex, const std::vector<std::string>& markers)
{
    if (rootCacheVersion != configCache.version)
    {
        rootCache.clear();
        rootCacheVersion = configCache.version;
    }
    const RootCacheKey cacheKey{startDirectory.wstring(), serverIndex};
    if (const auto found = rootCache.find(cacheKey); found != rootCache.end())
    {
        return found->second;
    }
    fs::path root = startDirectory;
    for (auto directory = root; !directory.empty();)
    {
        if (std::any_of(markers.begin(), markers.end(),
                        [&](const auto& marker)
                        {
                            return fs::exists(directory / files::FromUtf8(marker));
                        }))
        {
            root = std::move(directory);
            break;
        }
        auto parent = directory.parent_path();
        if (parent == directory)
        {
            break;
        }
        directory = parent;
    }
    if (rootCache.size() >= MaxRootCacheEntries)
    {
        rootCache.clear();
    }
    rootCache.emplace(cacheKey, root);
    return root;
}
void Attach(UINT_PTR id = Active())
{
    const auto path = Path(id);
    auto h = Editor(id);
    if (!enabled || !h || path.empty() || Sci(h, SCI_GETCODEPAGE) != SC_CP_UTF8 ||
        Sci(h, SCI_GETLENGTH) > static_cast<LRESULT>(MaxDocument))
    {
        return;
    }
    if (const auto existingDoc = documents.find(id); existingDoc != documents.end())
    {
        if (existingDoc->second.path == path)
        {
            return;
        }
        auto& old = existingDoc->second;
        if (old.opened && !old.session->failed)
        {
            old.session->Send("textDocument/didClose", {{"textDocument", {{"uri", old.uri}}}});
        }
        Host(MPM_SETEXTERNALCOMPLETION, id, FALSE);
        ClearDiagnostics(old);
        documents.erase(existingDoc);
    }
    const auto& entries = ReadConfig();
    const auto extension = files::ToUtf8(path.extension().wstring());
    for (size_t serverIndex = 0; serverIndex < entries.size(); ++serverIndex)
    {
        const auto& entry = entries[serverIndex];
        if (std::none_of(entry.extensions.begin(), entry.extensions.end(),
                         [&](const auto& ext)
                         {
                             return _stricmp(ext.c_str(), extension.c_str()) == 0;
                         }))
        {
            continue;
        }
        const auto root = ResolveRoot(path.parent_path(), serverIndex, entry.rootMarkers);
        auto key = root.wstring() + L"\n" + entry.command;
        auto existing = sessions.find(key);
        Session* session = existing == sessions.end() ? nullptr : existing->second.get();
        if (!session)
        {
            auto created = std::make_unique<Session>();
            created->root = root;
            created->settings = entry.settings;
            created->initialize = nextRequest++;
            created->stderrFile =
                Config().parent_path() / (L"LSPClient-server-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                          std::to_wstring(created->initialize) + L".log");
            created->transport =
                std::make_unique<Transport>(entry.command, root, created->stderrFile, PostTransportWake);
            Log("Started server; stderr: " + files::ToUtf8(created->stderrFile.wstring()));
            created->transport->Send(
                {{"jsonrpc", "2.0"},
                 {"id", created->initialize},
                 {"method", "initialize"},
                 {"params",
                  {{"processId", GetCurrentProcessId()},
                   {"rootUri", Uri(root)},
                   {"workspaceFolders",
                    Json::array({{{"uri", Uri(root)}, {"name", files::ToUtf8(root.filename().wstring())}}})},
                   {"initializationOptions", entry.initializationOptions},
                   {"capabilities",
                    {{"general", {{"positionEncodings", Json::array({"utf-8", "utf-16", "utf-32"})}}},
                     {"workspace", {{"configuration", true}, {"workspaceFolders", true}, {"applyEdit", false}}},
                     {"textDocument",
                      {{"completion",
                        {{"completionItem",
                          {{"snippetSupport", false}, {"insertReplaceSupport", true}, {"labelDetailsSupport", true}}}}},
                       {"hover", {{"contentFormat", Json::array({"markdown", "plaintext"})}}},
                       {"signatureHelp",
                        {{"signatureInformation",
                          {{"documentationFormat", Json::array({"plaintext"})},
                           {"parameterInformation", {{"labelOffsetSupport", true}}}}}}},
                       {"publishDiagnostics", {{"versionSupport", true}}}}}}}}}});
            session = created.get();
            sessions.emplace(key, std::move(created));
            ScheduleHousekeepingTimer();
        }
        Document doc;
        doc.id = id;
        doc.editor = h;
        doc.path = path;
        doc.uri = Uri(path);
        doc.language = entry.languageId;
        doc.session = session;
        documents.emplace(id, std::move(doc));
        if (session->ready && !session->failed)
        {
            ScheduleSyncTimer();
        }
        return;
    }
}
void ScheduleSyncTimer();
void Sync(Document& d)
{
    auto& s = *d.session;
    auto h = Editor(d.id);
    if (!s.ready || s.failed || d.disabled || !h || (!d.dirty && d.opened))
    {
        return;
    }
    if (Sci(h, SCI_GETLENGTH) > static_cast<LRESULT>(MaxDocument) || Sci(h, SCI_GETCODEPAGE) != SC_CP_UTF8)
    {
        if (d.opened)
        {
            s.Send("textDocument/didClose", {{"textDocument", {{"uri", d.uri}}}});
        }
        d.disabled = true;
        d.opened = false;
        d.dirty = false;
        d.pendingFullSync = false;
        d.pendingEdit.reset();
        d.pendingChanges.clear();
        d.pendingChangeBytes = 0;
        Host(MPM_SETEXTERNALCOMPLETION, d.id, FALSE);
        ClearDiagnostics(d);
        lastError = "Document left LSP limits; restart LSP after reducing its size.";
        return;
    }
    try
    {
        if (!d.opened)
        {
            auto text = Text(h);
            const auto nextEnd = EditorPosition(h, static_cast<LRESULT>(text.size()), s.encoding);
            s.Send("textDocument/didOpen", {{"textDocument",
                                             {{"uri", d.uri},
                                              {"languageId", d.language},
                                              {"version", d.version + 1},
                                              {"text", std::move(text)}}}});
            ++d.version;
            d.syncedEnd = nextEnd;
            d.opened = true;
            d.pendingFullSync = false;
            d.pendingEdit.reset();
            d.pendingChanges.clear();
            d.pendingChangeBytes = 0;
            if (s.CanComplete())
            {
                Host(MPM_SETEXTERNALCOMPLETION, d.id, TRUE);
            }
        }
        else
        {
            const int kind = s.SyncKind();
            if (kind == 0)
            {
                d.pendingFullSync = false;
                d.pendingEdit.reset();
                d.pendingChanges.clear();
                d.pendingChangeBytes = 0;
            }
            else if (d.pendingFullSync || !options[Incremental] || kind == 1)
            {
                auto text = Text(h);
                const auto newEnd = EditorPosition(h, static_cast<LRESULT>(text.size()), s.encoding);
                Json change{{"text", std::move(text)}};
                if (kind == 2)
                {
                    change["range"] = {{"start", {{"line", 0}, {"character", 0}}},
                                       {"end", {{"line", d.syncedEnd.line}, {"character", d.syncedEnd.character}}}};
                }
                s.Send("textDocument/didChange", {{"textDocument", {{"uri", d.uri}, {"version", d.version + 1}}},
                                                  {"contentChanges", Json::array({std::move(change)})}});
                ++d.version;
                d.syncedEnd = newEnd;
                d.pendingFullSync = false;
                d.pendingEdit.reset();
                d.pendingChanges.clear();
                d.pendingChangeBytes = 0;
            }
            else if (!d.pendingChanges.empty())
            {
                Json changes = Json::array();
                for (const auto& item : d.pendingChanges)
                {
                    changes.push_back({{"range",
                                        {{"start", {{"line", item.start.line}, {"character", item.start.character}}},
                                         {"end", {{"line", item.end.line}, {"character", item.end.character}}}}},
                                       {"text", item.text}});
                }
                s.Send("textDocument/didChange", {{"textDocument", {{"uri", d.uri}, {"version", d.version + 1}}},
                                                  {"contentChanges", std::move(changes)}});
                ++d.version;
                d.syncedEnd = EditorPosition(h, Sci(h, SCI_GETLENGTH), s.encoding);
                d.pendingChanges.clear();
                d.pendingChangeBytes = 0;
            }
        }
        d.dirty = false;
    }
    catch (const InvalidMessage&)
    {
        // An invalid edit may already have been undone. Clear the batch before retrying once from the buffer.
        if (!d.pendingChanges.empty())
        {
            d.pendingFullSync = true;
            d.pendingEdit.reset();
            d.pendingChanges.clear();
            d.pendingChangeBytes = 0;
            return Sync(d);
        }
        d.syncRejected = true;
        ScheduleSyncTimer();
        throw;
    }
    catch (...)
    {
        d.changed = GetTickCount64() - SyncDebounceMs + 50;
        ScheduleSyncTimer();
        throw;
    }
}
Json FormatOptions(HWND h)
{
    return {{"tabSize", Sci(h, SCI_GETTABWIDTH)}, {"insertSpaces", !Sci(h, SCI_GETUSETABS)}};
}
void Request(const std::string& method, LRESULT position = -1, ULONGLONG retryStarted = 0, std::string argument = {})
{
    Attach();
    auto it = documents.find(Active());
    if (it == documents.end())
    {
        return;
    }
    auto& d = it->second;
    if (!d.session->ready || d.session->failed)
    {
        return;
    }
    if (method == "textDocument/completion" && !d.session->CanComplete())
    {
        return;
    }
    auto h = Editor(d.id);
    if (!h || Sci(h, SCI_GETSELECTIONS) != 1 || (Host(MPM_GETCOMPLETIONSTATE, d.id) & MPC_COMPOSING))
    {
        return;
    }
    Sync(d);
    if (!d.opened || d.disabled)
    {
        return;
    }
    if (pending.size() >= 128)
    {
        return;
    }
    if (position < 0)
    {
        position = Sci(h, SCI_GETCURRENTPOS);
    }
    const int request = nextRequest++;
    if (method == "textDocument/completion" && !retryStarted)
    {
        completionRetry.reset();
        ScheduleRetryTimer();
    }
    pending.emplace(request, Pending{method, d.id, d.revision, epoch, hoverEpoch, Sci(h, SCI_GETCURRENTPOS), position,
                                     retryStarted ? retryStarted : GetTickCount64(), d.session});
    ScheduleHousekeepingTimer();
    const auto enc = d.session->encoding;
    Json params{{"textDocument", {{"uri", d.uri}}}, {"position", EditorPositionJson(h, position, enc)}};
    if (method == "textDocument/completion")
    {
        params["context"] = {{"triggerKind", retryStarted ? 3 : 1}};
    }
    if (method == "workspace/symbol")
    {
        params = {{"query", argument}};
    }
    if (method == "textDocument/selectionRange")
    {
        params["positions"] = Json::array({EditorPositionJson(h, Sci(h, SCI_GETSELECTIONSTART), enc)});
        params.erase("position");
    }
    if (method == "textDocument/formatting" || method == "textDocument/onTypeFormatting")
    {
        params["options"] = FormatOptions(h);
        if (argument.empty())
        {
            params.erase("position");
        }
        else
        {
            params["ch"] = argument;
        }
    }
    if (method == "textDocument/references")
    {
        params["context"] = {{"includeDeclaration", options[IncludeDeclaration]}};
    }
    d.session->transport->Send(
        {{"jsonrpc", "2.0"}, {"id", request}, {"method", method}, {"params", std::move(params)}});
}
std::string Content(const Json& content)
{
    if (content.is_null())
    {
        return {};
    }
    if (content.is_string())
    {
        return content.get<std::string>();
    }
    if (content.is_object())
    {
        const auto value = content.value("value", "");
        return content.contains("language") ? "```" + content.value("language", "") + "\n" + value + "\n```" : value;
    }
    if (content.is_array())
    {
        std::string text;
        for (const auto& c : content)
        {
            if (!text.empty())
            {
                text += '\n';
            }
            text += Content(c);
        }
        return text;
    }
    return {};
}
void Tip(HWND h, LRESULT anchor, std::string text)
{
    // Scintilla's CallTipShow cancels its completion list.
    if (Sci(h, SCI_AUTOCACTIVE))
    {
        return;
    }
    if (text.size() > 16000)
    {
        text.resize(16000);
    }
    std::replace(text.begin(), text.end(), '\r', ' ');
    // Scintilla reserves these control bytes for clickable overload arrows.
    std::replace(text.begin(), text.end(), '\1', ' ');
    std::replace(text.begin(), text.end(), '\2', ' ');
    if (!text.empty())
    {
        Sci(h, SCI_CALLTIPSHOWRICH, anchor, reinterpret_cast<LPARAM>(text.c_str()));
    }
}
void Signature()
{
    auto h = Editor(signatureBuffer);
    if (!h || signatures.empty())
    {
        return;
    }
    auto& signature = signatures[signatureIndex];
    auto label = signature.at("label").get<std::string>();
    auto tip = label;
    if (signatures.size() > 1)
    {
        tip = "\1\2 " + std::to_string(signatureIndex + 1) + "/" + std::to_string(signatures.size()) + " " + label;
    }
    tip = "```\n" + tip;
    const auto prefix = tip.size() - label.size();
    tip += "\n```\n" + Content(signature.value("documentation", Json()));
    Sci(h, SCI_CALLTIPSHOWRICH, signatureAnchor, reinterpret_cast<LPARAM>(tip.c_str()));
    const auto parameters = signature.value("parameters", Json::array());
    auto active = signature.contains("activeParameter") && !signature["activeParameter"].is_null()
                      ? signature["activeParameter"].get<unsigned>()
                      : 0u;
    if (active < parameters.size())
    {
        const auto& parameter = parameters[active].at("label");
        size_t start = 0, end = 0;
        if (parameter.is_array() && parameter.size() == 2)
        {
            // ParameterInformation.label offsets are always UTF-16 code units regardless of positionEncoding.
            start = Offset(label, {{"line", 0}, {"character", parameter[0]}}, PositionEncoding::Utf16);
            end = Offset(label, {{"line", 0}, {"character", parameter[1]}}, PositionEncoding::Utf16);
        }
        else if (parameter.is_string())
        {
            auto value = parameter.get<std::string>();
            start = label.find(value);
            end = start + value.size();
        }
        if (start != std::string::npos && end >= start && end <= label.size())
        {
            Sci(h, SCI_CALLTIPSETHLT, prefix + start, prefix + end);
        }
    }
}
void ShowCompletion(Document& d, const Json& result)
{
    const auto items = result.is_array() ? result : result.value("items", Json::array());
    if (!items.is_array())
    {
        return;
    }
    auto h = Editor(d.id);
    ClearCompletion();
    completion.buffer = d.id;
    completion.revision = d.revision;
    completion.separator = Sci(h, SCI_AUTOCGETSEPARATOR);
    completion.typeSeparator = Sci(h, SCI_AUTOCGETTYPESEPARATOR);
    completion.order = Sci(h, SCI_AUTOCGETORDER);
    completion.chooseSingle = Sci(h, SCI_AUTOCGETCHOOSESINGLE);
    completion.popupOptions = Sci(h, SCI_AUTOCGETOPTIONS);
    std::vector<std::pair<std::string, Json>> sorted;
    for (const auto& item : items)
    {
        if (!item.is_object() || !item.contains("label") || item.value("insertTextFormat", 1) == 2)
        {
            continue;
        }
        auto label = item.at("label").get<std::string>();
        if (label.empty())
        {
            continue;
        }
        sorted.emplace_back(item.value("sortText", label), item);
        if (sorted.size() == 1000)
        {
            break;
        }
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const auto& a, const auto& b)
                     {
                         return a.first < b.first;
                     });
    std::string list;
    for (const auto& [sort, item] : sorted)
    {
        auto label = item.at("label").get<std::string>();
        const auto details = item.value("labelDetails", Json::object());
        if (details.is_object())
        {
            label += details.value("detail", "");
            const auto description = details.value("description", "");
            if (!description.empty())
            {
                label += "  ";
                label += description;
            }
        }
        const auto detail = item.value("detail", "");
        if (!item.contains("labelDetails") && detail.find('(') != std::string::npos &&
            detail.find('\n') == std::string::npos)
        {
            if (detail.find(label) != std::string::npos)
            {
                label = detail;
            }
            else
            {
                label += "  ";
                label += detail;
            }
        }
        for (auto& c : label)
        {
            if (static_cast<unsigned char>(c) < 32 || c == '\x7f')
            {
                c = ' ';
            }
        }
        const auto first = label.find_first_not_of(' '), last = label.find_last_not_of(' ');
        if (first == std::string::npos)
        {
            continue;
        }
        label = label.substr(first, last - first + 1);
        if (!completion.items.emplace(label, item).second)
        {
            continue;
        }
        if (!list.empty())
        {
            list += '\n';
        }
        list += label;
    }
    if (list.empty())
    {
        ClearCompletion();
        return;
    }
    // Single-choice insertion bypasses SCN_AUTOCSELECTION and loses LSP TextEdits.
    Sci(h, SCI_AUTOCSETCHOOSESINGLE, FALSE);
    Sci(h, SCI_AUTOCSETOPTIONS, completion.popupOptions | SC_AUTOCOMPLETE_RICH_TEXT);
    Sci(h, SCI_AUTOCSETSEPARATOR, '\n');
    Sci(h, SCI_AUTOCSETTYPESEPARATOR, 0x1f);
    Sci(h, SCI_AUTOCSETORDER, SC_ORDER_CUSTOM);
    const auto caret = Sci(h, SCI_GETCURRENTPOS);
    completion.start = Sci(h, SCI_WORDSTARTPOSITION, caret, TRUE);
    // The server has already filtered candidates; labels may be fuzzy matches.
    Sci(h, SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(list.c_str()));
}
struct Edit
{
    size_t start, end;
    std::string text;
};
Edit ReadEdit(HWND h, const Json& edit, PositionEncoding encoding)
{
    const auto& range = edit.contains("range") ? edit.at("range") : edit.at("replace");
    Edit parsed{EditorOffset(h, range.at("start"), encoding), EditorOffset(h, range.at("end"), encoding),
                edit.at("newText").get<std::string>()};
    if (parsed.end < parsed.start || parsed.text.find('\0') != std::string::npos)
    {
        throw std::runtime_error("Invalid text edit");
    }
    return parsed;
}
void PrepareEdits(std::vector<Edit>& edits)
{
    std::stable_sort(edits.begin(), edits.end(),
                     [](const auto& a, const auto& b)
                     {
                         return std::tie(a.start, a.end) < std::tie(b.start, b.end);
                     });
    for (size_t i = 1; i < edits.size(); ++i)
    {
        if (edits[i].start < edits[i - 1].end)
        {
            throw std::runtime_error("Overlapping text edits");
        }
    }
}
void ApplyEdits(HWND h, const std::vector<Edit>& edits)
{
    if (Sci(h, SCI_GETREADONLY) || edits.empty())
    {
        return;
    }
    Sci(h, SCI_BEGINUNDOACTION);
    for (auto it = edits.rbegin(); it != edits.rend(); ++it)
    {
        Sci(h, SCI_SETTARGETRANGE, it->start, it->end);
        Sci(h, SCI_REPLACETARGET, it->text.size(), reinterpret_cast<LPARAM>(it->text.data()));
    }
    Sci(h, SCI_ENDUNDOACTION);
}
// Follow unchanged text across reindentation, including a whole-document edit.
size_t FormattedOffset(std::string_view before, std::string_view after, size_t position)
{
    if (position == before.size())
    {
        return after.size();
    }
    const auto whitespace = [](char c)
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    size_t oldByte = 0, newByte = 0;
    while (oldByte < before.size())
    {
        const auto oldStart = oldByte, newStart = newByte;
        while (oldByte < before.size() && whitespace(before[oldByte]))
        {
            ++oldByte;
        }
        while (newByte < after.size() && whitespace(after[newByte]))
        {
            ++newByte;
        }
        if (position < oldByte)
        {
            return newStart + std::min(position - oldStart, newByte - newStart);
        }
        if (position == oldByte)
        {
            return newByte;
        }
        if (newByte == after.size() || before[oldByte] != after[newByte])
        {
            break;
        }
        ++oldByte;
        ++newByte;
    }
    // A formatter may rewrite tokens too. Keep positions in the common suffix exact.
    size_t oldEnd = before.size(), newEnd = after.size();
    while (oldEnd > oldByte && newEnd > newByte && before[oldEnd - 1] == after[newEnd - 1])
    {
        --oldEnd;
        --newEnd;
    }
    size_t mapped =
        position >= oldEnd ? newEnd + (position - oldEnd) : newByte + std::min(position - oldByte, newEnd - newByte);
    while (mapped && mapped < after.size() && (static_cast<unsigned char>(after[mapped]) & 0xc0) == 0x80)
    {
        --mapped;
    }
    return mapped;
}
void FormatResult(HWND h, const Json& result, PositionEncoding encoding)
{
    if (!result.is_array() || result.empty() || Sci(h, SCI_GETREADONLY))
    {
        return;
    }
    std::vector<Edit> edits;
    for (const auto& edit : result)
    {
        edits.push_back(ReadEdit(h, edit, encoding));
    }
    std::vector<std::pair<size_t, size_t>> selections;
    const auto count = Sci(h, SCI_GETSELECTIONS);
    selections.reserve(count);
    for (LRESULT i = 0; i < count; ++i)
    {
        selections.emplace_back(Sci(h, SCI_GETSELECTIONNANCHOR, i), Sci(h, SCI_GETSELECTIONNCARET, i));
    }
    PrepareEdits(edits);
    for (auto it = edits.rbegin(); it != edits.rend(); ++it)
    {
        auto length = it->end - it->start;
        const char* bytes = length ? reinterpret_cast<const char*>(Sci(h, SCI_GETRANGEPOINTER, it->start, length)) : "";
        if (!bytes)
        {
            throw std::runtime_error("Cannot read formatting range");
        }
        auto map = [&](size_t position)
        {
            if (position < it->start)
            {
                return position;
            }
            if (position >= it->end)
            {
                return position - length + it->text.size();
            }
            return it->start + FormattedOffset({bytes, length}, it->text, position - it->start);
        };
        for (auto& [anchor, caret] : selections)
        {
            anchor = map(anchor);
            caret = map(caret);
        }
    }
    ApplyEdits(h, edits);
    for (size_t i = 0; i < selections.size(); ++i)
    {
        Sci(h, SCI_SETSELECTIONNANCHOR, i, selections[i].first);
        Sci(h, SCI_SETSELECTIONNCARET, i, selections[i].second);
    }
}
void StatusText(const std::string& message)
{
    const auto wide = files::FromUtf8(message);
    Host(NPPM_SETSTATUSBAR, 0, reinterpret_cast<LPARAM>(wide.c_str()));
}
void MarkRange(HWND h, const Json& range, PositionEncoding encoding)
{
    if (highlightIndicator < 0)
    {
        return;
    }
    auto start = EditorOffset(h, range.at("start"), encoding), end = EditorOffset(h, range.at("end"), encoding);
    Sci(h, SCI_INDICSETSTYLE, highlightIndicator, INDIC_ROUNDBOX);
    Sci(h, SCI_INDICSETFORE, highlightIndicator, RGB(65, 150, 225));
    Sci(h, SCI_SETINDICATORCURRENT, highlightIndicator);
    if (end > start)
    {
        Sci(h, SCI_INDICATORFILLRANGE, start, end - start);
        highlightedEditors.insert(h);
    }
}
void ClearHighlights(HWND h)
{
    if (highlightedEditors.erase(h))
    {
        Sci(h, SCI_SETINDICATORCURRENT, highlightIndicator);
        Sci(h, SCI_INDICATORCLEARRANGE, 0, Sci(h, SCI_GETLENGTH));
    }
}
void Jump(const Json& location, PositionEncoding encoding)
{
    auto path = FromUri(location.value("uri", location.value("targetUri", std::string())));
    auto range = location.contains("range") ? location.at("range") : location.at("targetSelectionRange");
    if (!Host(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str())))
    {
        return;
    }
    if (auto h = Editor(Active()))
    {
        Sci(h, SCI_GOTOPOS, EditorOffset(h, range.at("start"), encoding));
        Sci(h, SCI_SCROLLCARET);
        if (options[GotoHighlight])
        {
            ClearHighlights(h);
            MarkRange(h, range, encoding);
        }
    }
}
void ShowLocations(const Json& result, const wchar_t* title, PositionEncoding encoding)
{
    std::string lines;
    std::vector<Json> locations;
    for (const auto& entry : result)
    {
        auto& location = entry.contains("location") ? entry.at("location") : entry;
        const auto range = location.contains("range") ? location.at("range") : location.at("targetSelectionRange");
        const auto path = FromUri(location.value("uri", location.value("targetUri", std::string())));
        auto name = entry.value("name", "");
        std::replace_if(name.begin(), name.end(),
                        [](char c)
                        {
                            return c == '\r' || c == '\n';
                        },
                        ' ');
        lines += name + (name.empty() ? "" : "  ") + files::ToUtf8(path.wstring()) + ":" +
                 std::to_string(range.at("start").at("line").get<int64_t>() + 1) + "\r\n";
        locations.push_back(location);
    }
    if (locations.empty())
    {
        StatusText("No matching locations");
        return;
    }
    auto previous = Active();
    if (!Host(NPPM_MENUCOMMAND, 0, 41001) || Active() == previous)
    {
        return;
    }
    auto id = Active();
    auto h = Editor(id);
    if (!h || !Path(id).empty() || Sci(h, SCI_GETLENGTH))
    {
        return;
    }
    Host(NPPM_SETUNTITLEDNAME, id, reinterpret_cast<LPARAM>(title));
    Sci(h, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(lines.c_str()));
    Sci(h, SCI_EMPTYUNDOBUFFER);
    Sci(h, SCI_SETSAVEPOINT);
    Sci(h, SCI_SETREADONLY, TRUE);
    resultTabs.emplace(id, std::pair{std::move(locations), encoding});
}
void InsertCompletion(const SCNotification& notification)
{
    const auto id = completion.buffer;
    auto h = Editor(id);
    auto found = documents.find(id);
    auto item = completion.items.find(notification.text ? notification.text : "");
    if (!h || found == documents.end() || item == completion.items.end() ||
        found->second.revision != completion.revision || Sci(h, SCI_GETREADONLY))
    {
        ClearCompletion();
        return;
    }
    const auto state = Host(MPM_GETCOMPLETIONSTATE, id);
    if ((notification.listCompletionMethod == SC_AC_NEWLINE && !(state & MPC_ACCEPTENTER)) ||
        (notification.listCompletionMethod == SC_AC_TAB && !(state & MPC_ACCEPTTAB)))
    {
        ClearCompletion();
        Sci(h, notification.listCompletionMethod == SC_AC_NEWLINE ? SCI_NEWLINE : SCI_TAB);
        return;
    }
    auto value = item->second;
    const auto enc = found->second.session->encoding;
    std::vector<Edit> edits;
    if (value.contains("textEdit"))
    {
        edits.push_back(ReadEdit(h, value.at("textEdit"), enc));
    }
    else
    {
        edits.push_back({static_cast<size_t>(completion.start), static_cast<size_t>(Sci(h, SCI_GETCURRENTPOS)),
                         value.value("insertText", value.at("label").get<std::string>())});
    }
    const int kind = value.value("kind", 0);
    bool addParens = options[Parentheses] && (kind == 2 || kind == 3) &&
                     edits.front().text.find('(') == std::string::npos &&
                     Sci(h, SCI_GETCHARAT, edits.front().end) != '(';
    if (addParens)
    {
        edits.front().text += "()";
    }
    const auto mainStart = edits[0].start;
    auto caret = edits[0].start + edits[0].text.size() - addParens;
    for (const auto& edit : value.value("additionalTextEdits", Json::array()))
    {
        edits.push_back(ReadEdit(h, edit, enc));
        const auto& added = edits.back();
        if (added.end <= mainStart)
        {
            caret = caret + added.text.size() - (added.end - added.start);
        }
    }
    PrepareEdits(edits);
    ClearCompletion();
    ApplyEdits(h, edits);
    Sci(h, SCI_SETSEL, caret, caret);
}
void Diagnostics(Session& session, const Json& params)
{
    for (auto& [id, d] : documents)
    {
        if (d.session != &session || d.uri != params.at("uri").get<std::string>() || d.dirty || !d.opened ||
            (params.contains("version") && !params["version"].is_null() && params["version"] != d.version))
        {
            continue;
        }
        auto h = Editor(id);
        if (!h)
        {
            continue;
        }
        ClearDiagnostics(d);
        if (indicator < 0)
        {
            continue;
        }
        Sci(h, SCI_INDICSETSTYLE, indicator, INDIC_SQUIGGLE);
        Sci(h, SCI_INDICSETFORE, indicator, RGB(220, 55, 55));
        Sci(h, SCI_SETINDICATORCURRENT, indicator);
        if (options[DiagnosticNotifications] && id == Active() && !params.at("diagnostics").empty())
        {
            StatusText(params.at("diagnostics").front().value("message", ""));
        }
        size_t count = 0;
        bool reported = false;
        for (const auto& diagnostic : params.at("diagnostics"))
        {
            if (++count > 2000)
            {
                break;
            }
            try
            {
                const auto& range = diagnostic.at("range");
                auto start = EditorOffset(h, range.at("start"), session.encoding, true);
                auto end = EditorOffset(h, range.at("end"), session.encoding, true);
                if (end < start)
                {
                    continue;
                }
                Sci(h, SCI_INDICATORFILLRANGE, start, end - start);
                d.diagnostics.push_back(diagnostic);
            }
            catch (const std::exception& e)
            {
                if (!reported)
                {
                    Error(std::runtime_error(std::string("Ignored diagnostic: ") + e.what()));
                }
                reported = true;
            }
        }
    }
}
void Receive(Session& session, const Json& message)
{
    if (message.contains("method"))
    {
        const auto method = message.at("method").get<std::string>();
        if (message.contains("id"))
        {
            Json result = nullptr;
            if (method == "workspace/configuration")
            {
                result = Json::array();
                for (const auto& item : message.at("params").at("items"))
                {
                    Json setting = session.settings;
                    auto section = item.value("section", "");
                    for (size_t start = 0; start < section.size();)
                    {
                        auto end = section.find('.', start);
                        auto key = section.substr(start, end - start);
                        setting = setting.is_object() ? setting.value(key, Json(nullptr)) : Json(nullptr);
                        if (end == std::string::npos)
                        {
                            break;
                        }
                        start = end + 1;
                    }
                    result.push_back(std::move(setting));
                }
            }
            else if (method == "workspace/workspaceFolders")
            {
                result = Json::array(
                    {{{"uri", Uri(session.root)}, {"name", files::ToUtf8(session.root.filename().wstring())}}});
            }
            else
            {
                session.transport->Send({{"jsonrpc", "2.0"},
                                         {"id", message["id"]},
                                         {"error", {{"code", -32601}, {"message", "Client method not supported"}}}});
                return;
            }
            session.transport->Send({{"jsonrpc", "2.0"}, {"id", message["id"]}, {"result", result}});
        }
        else if (method == "textDocument/publishDiagnostics")
        {
            Diagnostics(session, message.at("params"));
        }
        else if (method == "window/logMessage" || method == "window/showMessage")
        {
            lastError = message.at("params").value("message", "");
            if (options[Messages])
            {
                StatusText(lastError);
            }
        }
        return;
    }
    if (!message.contains("id") || !message["id"].is_number_integer())
    {
        return;
    }
    const auto id = message["id"].get<int>();
    if (id == session.initialize)
    {
        if (message.contains("error"))
        {
            throw std::runtime_error(message["error"].dump());
        }
        session.capabilities = message.at("result").at("capabilities");
        const auto encodingStr = session.capabilities.value("positionEncoding", "utf-16");
        if (encodingStr == "utf-8")
        {
            session.encoding = PositionEncoding::Utf8;
        }
        else if (encodingStr == "utf-16")
        {
            session.encoding = PositionEncoding::Utf16;
        }
        else if (encodingStr == "utf-32")
        {
            session.encoding = PositionEncoding::Utf32;
        }
        else
        {
            throw std::runtime_error("Server selected unsupported position encoding");
        }
        session.Send("initialized", Json::object());
        session.Send("workspace/didChangeConfiguration", {{"settings", session.settings}});
        session.ready = true;
        for (auto& [docId, doc] : documents)
        {
            if (doc.session == &session && doc.dirty && !doc.opened)
            {
                try
                {
                    Sync(doc);
                }
                catch (const std::exception& e)
                {
                    Error(e);
                }
            }
        }
        ScheduleSyncTimer();
        ScheduleHousekeepingTimer();
        return;
    }
    auto it = pending.find(id);
    if (it == pending.end() || it->second.session != &session)
    {
        return;
    }
    auto request = it->second;
    pending.erase(it);
    ScheduleHousekeepingTimer();
    if (message.contains("error"))
    {
        lastError = message["error"].dump();
        return;
    }
    auto doc = documents.find(request.buffer);
    auto h = Editor(request.buffer);
    if (doc == documents.end() || Active() != request.buffer || !h || doc->second.dirty ||
        request.revision != doc->second.revision || request.epoch != epoch ||
        request.caret != Sci(h, SCI_GETCURRENTPOS) || GetFocus() != h)
    {
        return;
    }
    if (Host(MPM_GETCOMPLETIONSTATE, request.buffer) & MPC_COMPOSING)
    {
        return;
    }
    if (request.method == "textDocument/hover" && request.hoverEpoch != hoverEpoch)
    {
        return;
    }
    const auto& result = message.at("result");
    if (result.is_null())
    {
        return;
    }
    if (request.method == "textDocument/completion")
    {
        ShowCompletion(doc->second, result);
        completionRetry.reset();
        if (result.is_object() && result.value("isIncomplete", false))
        {
            completionRetry = request;
            completionRetryAt = GetTickCount64() + CompletionRetryDelayMs;
        }
        ScheduleRetryTimer();
    }
    else if (request.method == "textDocument/hover")
    {
        Tip(h, request.position, Content(result.at("contents")));
    }
    else if (request.method == "textDocument/signatureHelp")
    {
        signatures = result.at("signatures").get<std::vector<Json>>();
        if (signatures.empty())
        {
            return;
        }
        signatureIndex = (std::min)(result.contains("activeSignature") && !result["activeSignature"].is_null()
                                        ? result["activeSignature"].get<size_t>()
                                        : size_t(0),
                                    signatures.size() - 1);
        if (!signatures[signatureIndex].contains("activeParameter"))
        {
            signatures[signatureIndex]["activeParameter"] =
                result.contains("activeParameter") ? result["activeParameter"] : Json(0u);
        }
        signatureBuffer = request.buffer;
        signatureAnchor = request.caret;
        Signature();
    }
    else if (request.method == "textDocument/documentHighlight")
    {
        ClearHighlights(h);
        for (const auto& item : result)
        {
            MarkRange(h, item.at("range"), session.encoding);
        }
    }
    else if (request.method == "textDocument/selectionRange")
    {
        auto start = Sci(h, SCI_GETSELECTIONSTART), end = Sci(h, SCI_GETSELECTIONEND);
        if (result.empty())
        {
            return;
        }
        for (const Json* node = &result.at(0); node;)
        {
            const auto& range = node->at("range");
            auto left = static_cast<LRESULT>(EditorOffset(h, range.at("start"), session.encoding));
            auto right = static_cast<LRESULT>(EditorOffset(h, range.at("end"), session.encoding));
            if (left <= start && end <= right && (left < start || end < right))
            {
                if (doc->second.expanded != std::pair{start, end})
                {
                    doc->second.selections.clear();
                }
                doc->second.expanded = {left, right};
                doc->second.selections.emplace_back(Sci(h, SCI_GETANCHOR), request.caret);
                Sci(h, SCI_SETSEL, left, right);
                break;
            }
            auto parent = node->find("parent");
            node = parent == node->end() ? nullptr : &*parent;
        }
    }
    else if (request.method == "textDocument/formatting" || request.method == "textDocument/onTypeFormatting")
    {
        FormatResult(h, result, session.encoding);
    }
    else if (request.method == "workspace/symbol" || request.method == "textDocument/references" ||
             (result.is_array() && result.size() > 1))
    {
        ShowLocations(result, request.method == "workspace/symbol" ? L"LSP Symbols" : L"LSP References",
                      session.encoding);
    }
    else if (!result.empty())
    {
        Jump(result.is_array() ? result.front() : result, session.encoding);
    }
}
void ScheduleSyncTimer()
{
    if (!timerWindow || !enabled)
    {
        return;
    }
    const auto now = GetTickCount64();
    ULONGLONG minDelay = UINT_MAX;
    bool any = false;
    for (const auto& [id, d] : documents)
    {
        if (!d.NeedsSyncTimer())
        {
            continue;
        }
        const auto due = d.changed + SyncDebounceMs;
        const auto delay = due > now ? due - now : 1;
        minDelay = (std::min)(minDelay, delay);
        any = true;
    }
    if (any)
    {
        SetTimer(timerWindow, TimerSync, static_cast<UINT>((std::min<ULONGLONG>)(minDelay, 60000)), nullptr);
    }
    else
    {
        KillTimer(timerWindow, TimerSync);
    }
}
void ScheduleScheduledTimer()
{
    if (!timerWindow)
    {
        return;
    }
    if (!enabled || scheduledMethod.empty())
    {
        KillTimer(timerWindow, TimerScheduled);
        return;
    }
    const auto now = GetTickCount64();
    const auto delay = scheduledAt > now ? scheduledAt - now : 1;
    SetTimer(timerWindow, TimerScheduled, static_cast<UINT>((std::min<ULONGLONG>)(delay, 60000)), nullptr);
}
void ScheduleRetryTimer()
{
    if (!timerWindow)
    {
        return;
    }
    if (!enabled || !completionRetry)
    {
        KillTimer(timerWindow, TimerRetry);
        return;
    }
    const auto now = GetTickCount64();
    const auto delay = completionRetryAt > now ? completionRetryAt - now : 1;
    SetTimer(timerWindow, TimerRetry, static_cast<UINT>((std::min<ULONGLONG>)(delay, 60000)), nullptr);
}
void ScheduleHousekeepingTimer()
{
    if (!timerWindow)
    {
        return;
    }
    if (!enabled)
    {
        KillTimer(timerWindow, TimerHousekeeping);
        return;
    }
    const auto now = GetTickCount64();
    ULONGLONG minDelay = UINT_MAX;
    bool needed = false;
    for (const auto& [key, s] : sessions)
    {
        if (s->failed || s->ready)
        {
            continue;
        }
        const auto due = s->started + InitTimeoutMs;
        minDelay = (std::min)(minDelay, due > now ? due - now : 1);
        needed = true;
    }
    for (const auto& [id, p] : pending)
    {
        const auto due = p.started + PendingTimeoutMs;
        minDelay = (std::min)(minDelay, due > now ? due - now : 1);
        needed = true;
    }
    if (needed)
    {
        SetTimer(timerWindow, TimerHousekeeping, static_cast<UINT>(std::clamp<ULONGLONG>(minDelay, 50, 5000)), nullptr);
    }
    else
    {
        KillTimer(timerWindow, TimerHousekeeping);
    }
}
void ProcessIncoming()
{
    if (!enabled || processing)
    {
        return;
    }
    processing = true;
    try
    {
        do
        {
            reprocessIncoming = false;
            transportWakePending.store(false, std::memory_order_release);
            for (auto& [key, s] : sessions)
            {
                if (s->failed)
                {
                    continue;
                }
                try
                {
                    auto failure = s->transport->Error();
                    if (!failure.empty())
                    {
                        throw std::runtime_error(failure);
                    }
                    if (!s->ready && GetTickCount64() - s->started > InitTimeoutMs)
                    {
                        throw std::runtime_error("Language server initialization timed out");
                    }
                    auto incoming = s->transport->Poll();
                    if (!s->deferred.empty())
                    {
                        s->deferred.insert(s->deferred.end(), std::make_move_iterator(incoming.begin()),
                                           std::make_move_iterator(incoming.end()));
                        incoming.clear();
                        incoming.swap(s->deferred);
                    }
                    for (const auto& message : incoming)
                    {
                        try
                        {
                            Receive(*s, message);
                        }
                        catch (const std::exception& e)
                        {
                            if (!s->ready)
                            {
                                throw;
                            }
                            const auto method = message.find("method");
                            const auto name = method != message.end() && method->is_string()
                                                  ? method->get<std::string>()
                                                  : "response";
                            Error(std::runtime_error("Ignored LSP message " + name + ": " + e.what()));
                        }
                    }
                }
                catch (const std::exception& e)
                {
                    Error(std::runtime_error(std::string(e.what()) +
                                             "; server log: " + files::ToUtf8(s->stderrFile.wstring())));
                    s->failed = true;
                    Transport::Retire(std::move(s->transport));
                    for (auto& [id, d] : documents)
                    {
                        if (d.session == s.get())
                        {
                            d.opened = false;
                            Host(MPM_SETEXTERNALCOMPLETION, id, FALSE);
                            ClearDiagnostics(d);
                        }
                    }
                }
            }
            std::erase_if(pending,
                          [](const auto& item)
                          {
                              return GetTickCount64() - item.second.started > PendingTimeoutMs;
                          });
            ScheduleHousekeepingTimer();
        } while (enabled && (reprocessIncoming || transportWakePending.load(std::memory_order_acquire)));
    }
    catch (const std::exception& e)
    {
        Error(e);
    }
    processing = false;
}
void FlushDirtyDocuments()
{
    if (!enabled)
    {
        return;
    }
    const auto now = GetTickCount64();
    for (auto& [id, d] : documents)
    {
        if (d.NeedsSyncTimer() && now - d.changed >= SyncDebounceMs)
        {
            try
            {
                Sync(d);
            }
            catch (const std::exception& e)
            {
                Error(e);
                d.changed = now - SyncDebounceMs + 50;
            }
        }
    }
    ScheduleSyncTimer();
}
UINT_PTR inputSequence = 0;
LRESULT CALLBACK WindowProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == TransportWakeMessage)
    {
        if (processing)
        {
            reprocessIncoming = true;
        }
        else
        {
            ProcessIncoming();
        }
        return 0;
    }
    if (m == WM_TIMER)
    {
        try
        {
            switch (w)
            {
            case TimerSync:
                KillTimer(h, TimerSync);
                FlushDirtyDocuments();
                break;
            case TimerScheduled:
                KillTimer(h, TimerScheduled);
                if (enabled && !scheduledMethod.empty() && GetTickCount64() >= scheduledAt)
                {
                    auto method = std::exchange(scheduledMethod, {});
                    if (GetFocus() == Editor(Active()))
                    {
                        Request(method);
                    }
                }
                else
                {
                    ScheduleScheduledTimer();
                }
                break;
            case TimerRetry:
                KillTimer(h, TimerRetry);
                if (enabled && completionRetry && GetTickCount64() >= completionRetryAt)
                {
                    const auto retry = *completionRetry;
                    completionRetry.reset();
                    const auto doc = documents.find(retry.buffer);
                    auto ed = Editor(retry.buffer);
                    if (doc != documents.end() && Active() == retry.buffer && ed && GetFocus() == ed &&
                        retry.epoch == epoch && retry.revision == doc->second.revision &&
                        retry.caret == Sci(ed, SCI_GETCURRENTPOS) &&
                        GetTickCount64() - retry.started < PendingTimeoutMs)
                    {
                        Request("textDocument/completion", -1, retry.started);
                    }
                }
                else
                {
                    ScheduleRetryTimer();
                }
                break;
            case TimerHousekeeping:
                ProcessIncoming();
                break;
            }
        }
        catch (const std::exception& e)
        {
            Error(e);
        }
        return 0;
    }
    if (m == FormatAfterInput)
    {
        if (w == inputSequence && enabled && options[OnTyping] && GetFocus() == Editor(Active()))
        {
            try
            {
                Request("textDocument/onTypeFormatting", -1, 0, std::string(1, static_cast<char>(l)));
            }
            catch (const std::exception& e)
            {
                Error(e);
            }
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
void SetSuspended(bool value);
void StartServers(bool displayErrors)
{
    auto buffers = std::move(suspendedBuffers);
    for (const auto& [id, doc] : documents)
    {
        buffers.push_back(id);
    }
    SetSuspended(false);
    try
    {
        Stop();
        ReadConfig(true);
        enabled = true;
        lastError.clear();
        for (auto id : buffers)
        {
            Attach(id);
        }
        Attach();
    }
    catch (const std::exception& e)
    {
        Stop();
        Error(e, displayErrors);
    }
}
void Start()
{
    StartServers(true);
}
void Configure()
{
    try
    {
        auto path = Config();
        if (!fs::exists(path))
        {
            wchar_t module[32768];
            GetModuleFileNameW(instance, module, _countof(module));
            fs::copy_file(fs::path(module).parent_path() / L"servers.example.json", path, fs::copy_options::none);
        }
        Host(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str()));
    }
    catch (const std::exception& e)
    {
        Error(e, true);
    }
}
template <const char* Method> void Command()
{
    try
    {
        Request(Method);
    }
    catch (const std::exception& e)
    {
        Error(e, true);
    }
}
constexpr char CompleteMethod[] = "textDocument/completion", HoverMethod[] = "textDocument/hover",
               SignatureMethod[] = "textDocument/signatureHelp", DefinitionMethod[] = "textDocument/definition";
void Status()
{
    MessageBoxW(host._nppHandle,
                files::FromUtf8(lastError.empty()
                                    ? (enabled ? "LSP enabled. Servers: " + std::to_string(sessions.size())
                                               : "LSP stopped. Configure Servers, then Restart All LSP Servers.")
                                    : lastError)
                    .c_str(),
                L"LSP Client", MB_OK);
}
constexpr char DeclarationMethod[] = "textDocument/declaration", TypeMethod[] = "textDocument/typeDefinition",
               ImplementationMethod[] = "textDocument/implementation",
               HighlightMethod[] = "textDocument/documentHighlight", FormatMethod[] = "textDocument/formatting",
               SelectionMethod[] = "textDocument/selectionRange", ReferencesMethod[] = "textDocument/references";
INT_PTR CALLBACK QueryProc(HWND dialog, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(dialog, DWLP_USER, l);
        return TRUE;
    }
    if (message != WM_COMMAND)
    {
        return FALSE;
    }
    if (LOWORD(w) == IDOK)
    {
        GetDlgItemTextW(dialog, 101, reinterpret_cast<wchar_t*>(GetWindowLongPtrW(dialog, DWLP_USER)), 512);
    }
    else if (LOWORD(w) != IDCANCEL)
    {
        return FALSE;
    }
    EndDialog(dialog, LOWORD(w));
    return TRUE;
}
void SearchSymbol()
{
    wchar_t query[512]{};
    if (DialogBoxParamW(instance, MAKEINTRESOURCEW(100), host._nppHandle, QueryProc, reinterpret_cast<LPARAM>(query)) ==
        IDOK)
    {
        try
        {
            Request("workspace/symbol", -1, 0, files::ToUtf8(query));
        }
        catch (const std::exception& e)
        {
            Error(e, true);
        }
    }
}
void Shrink()
{
    auto& d = documents.at(Active());
    auto [anchor, caret] = d.selections.back();
    d.selections.pop_back();
    d.expanded = std::minmax(anchor, caret);
    Sci(d.editor, SCI_SETSEL, anchor, caret);
}
void CloseResults()
{
    std::vector<UINT_PTR> ids;
    ids.reserve(resultTabs.size());
    for (auto& [id, locations] : resultTabs)
    {
        ids.push_back(id);
    }
    for (auto id : ids)
    {
        Host(MPM_CLOSEBUFFER, id);
    }
}
void RestartCurrent()
{
    auto it = documents.find(Active());
    if (it == documents.end())
    {
        return;
    }
    auto* session = it->second.session;
    ++epoch;
    completionRetry.reset();
    scheduledMethod.clear();
    ClearCompletion();
    std::erase_if(pending,
                  [&](const auto& entry)
                  {
                      return entry.second.session == session;
                  });
    std::vector<UINT_PTR> buffers;
    for (auto doc = documents.begin(); doc != documents.end();)
    {
        auto& d = doc->second;
        if (d.session != session)
        {
            ++doc;
            continue;
        }
        Host(MPM_SETEXTERNALCOMPLETION, d.id, FALSE);
        ClearDiagnostics(d);
        ClearHighlights(d.editor);
        Sci(d.editor, SCI_CALLTIPCANCEL);
        buffers.push_back(d.id);
        doc = documents.erase(doc);
    }
    std::erase_if(sessions,
                  [&](const auto& entry)
                  {
                      return entry.second.get() == session;
                  });
    try
    {
        ReadConfig(true);
        for (auto id : buffers)
        {
            Attach(id);
        }
    }
    catch (const std::exception& e)
    {
        Error(e, true);
    }
    ScheduleSyncTimer();
    ScheduleScheduledTimer();
    ScheduleRetryTimer();
    ScheduleHousekeepingTimer();
}
void Suspend();
template <Option option> void Toggle();
ShortcutKey completeKey{true, true, false, VK_SPACE}, signatureKey{true, true, true, VK_SPACE},
    definitionKey{false, true, false, VK_F12};
ShortcutKey symbolKey{true, true, false, 'P'}, expandKey{true, false, false, '2'};
FuncItem commands[]{
    {L"Go to Definition", Command<DefinitionMethod>, 0, false, &definitionKey},
    {L"Go to Declaration", Command<DeclarationMethod>},
    {L"Go to Type Definition", Command<TypeMethod>},
    {L"Find Implementations", Command<ImplementationMethod>},
    {L"Highlight", Command<HighlightMethod>},
    {L"Symbol Info", Command<HoverMethod>},
    {L"Search and Go to Symbol\tCtrl+Alt+P", SearchSymbol, 0, false, &symbolKey},
    {L"Format\tCtrl+T, F", Command<FormatMethod>},
    {L"Expand Selection\tCtrl+2", Command<SelectionMethod>, 0, false, &expandKey},
    {L"Shrink Selection\tCtrl+Shift+2", Shrink},
    {},
    {L"Close All Dynamic Reference Tabs", CloseResults},
    {L"Suspend All", Suspend},
    {},
    {L"Restart LSP Server", RestartCurrent},
    {L"Restart All LSP Servers", Start},
    {},
    {L"Show selected completion documentation", Toggle<Documentation>},
    {L"Enable signature help with auto completion", Toggle<AutoSignature>},
    {L"Include declaration in references", Toggle<IncludeDeclaration>},
    {L"Add parentheses upon function completion", Toggle<Parentheses>},
    {L"Show hover information", Toggle<AutoHover>},
    {L"Format on typing", Toggle<OnTyping>},
    {L"Format on save", Toggle<OnSave>},
    {L"Incremental document synchronization", Toggle<Incremental>},
    {L"Highlight goto location", Toggle<GotoHighlight>},
    {L"Show Diagnostics Notifications", Toggle<DiagnosticNotifications>},
    {L"Show Messages", Toggle<Messages>},
    {},
    {L"Configure Servers...", Configure},
    {L"Complete", Command<CompleteMethod>, 0, false, &completeKey},
    {L"Signature Help", Command<SignatureMethod>, 0, false, &signatureKey},
    {L"Find References", Command<ReferencesMethod>},
    {L"Status / Last Server Message", Status},
    {L"Stop", Stop},
};
FuncItem& Item(PFUNCPLUGINCMD function)
{
    return *std::find_if(std::begin(commands), std::end(commands),
                         [&](auto& item)
                         {
                             return item._pFunc == function;
                         });
}
void SetSuspended(bool value)
{
    suspended = value;
    Host(NPPM_SETMENUITEMCHECK, Item(Suspend)._cmdID, value);
}
void Suspend()
{
    if (suspended)
    {
        Start();
    }
    else
    {
        suspendedBuffers.clear();
        for (const auto& [id, doc] : documents)
        {
            suspendedBuffers.push_back(id);
        }
        Stop();
        SetSuspended(true);
    }
}
template <Option option> void Toggle()
{
    try
    {
        auto& item = (&Item(Toggle<Documentation>))[option];
        auto path = Config().parent_path() / L"LSPClient.ini";
        ini::PendingChanges changes;
        changes.SetRaw(L"Options", item._itemName, options[option] ? L"0" : L"1");
        if (!ini::IniStore::CommitMutations(path, changes))
        {
            throw std::runtime_error("Cannot save LSP menu options");
        }
        options[option] = !options[option];
        Host(NPPM_SETMENUITEMCHECK, item._cmdID, options[option]);
        if constexpr (option == AutoHover)
        {
            ++hoverEpoch;
            Sci(Editor(Active()), SCI_CALLTIPCANCEL);
        }
    }
    catch (const std::exception& e)
    {
        Error(e, true);
    }
}
void BuildOptionsMenu(HMENU root)
{
    const auto first = &Item(Toggle<Documentation>) - commands;
    HMENU menu = CreatePopupMenu();
    if (!menu)
    {
        return;
    }
    const auto path = Config().parent_path() / L"LSPClient.ini";
    ini::IniDocument doc;
    ini::IniDocument::LoadFromFile(path, doc);
    for (auto i = first; i < std::ssize(commands); ++i)
    {
        auto& item = commands[i];
        DeleteMenu(root, static_cast<UINT>(first), MF_BYPOSITION);
        if (i - first == DiagnosticNotifications || i - first == Messages)
        {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        UINT flags = item._pFunc ? MF_STRING : MF_SEPARATOR;
        if (i - first < OptionCount)
        {
            auto& flag = options[i - first];
            flag = doc.GetInt(L"Options", item._itemName, flag) != 0;
            if (flag)
            {
                flags |= MF_CHECKED;
            }
        }
        AppendMenuW(menu, flags, item._cmdID, item._itemName);
    }
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(menu), L"More Options");
}
bool Available(UINT id)
{
    auto found = std::find_if(std::begin(commands), std::end(commands),
                              [&](const auto& item)
                              {
                                  return static_cast<UINT>(item._cmdID) == id;
                              });
    if (found == std::end(commands))
    {
        return false;
    }
    auto f = found->_pFunc;
    if (f == CloseResults)
    {
        return !resultTabs.empty();
    }
    auto doc = documents.find(Active());
    if (f == RestartCurrent)
    {
        return doc != documents.end();
    }
    if (f == Shrink)
    {
        return doc != documents.end() && !doc->second.selections.empty() &&
               doc->second.expanded == std::pair{Sci(doc->second.editor, SCI_GETSELECTIONSTART),
                                                 Sci(doc->second.editor, SCI_GETSELECTIONEND)};
    }
    const char* provider = nullptr;
    if (f == Command<DefinitionMethod>)
    {
        provider = "definitionProvider";
    }
    if (f == Command<DeclarationMethod>)
    {
        provider = "declarationProvider";
    }
    if (f == Command<TypeMethod>)
    {
        provider = "typeDefinitionProvider";
    }
    if (f == Command<ImplementationMethod>)
    {
        provider = "implementationProvider";
    }
    if (f == Command<HighlightMethod>)
    {
        provider = "documentHighlightProvider";
    }
    if (f == Command<HoverMethod>)
    {
        provider = "hoverProvider";
    }
    if (f == SearchSymbol)
    {
        provider = "workspaceSymbolProvider";
    }
    if (f == Command<ReferencesMethod>)
    {
        provider = "referencesProvider";
    }
    if (f == Command<FormatMethod>)
    {
        provider = "documentFormattingProvider";
    }
    if (f == Command<SelectionMethod>)
    {
        provider = "selectionRangeProvider";
    }
    if (!provider)
    {
        return true;
    }
    return doc != documents.end() && !doc->second.disabled && doc->second.session->Supports(provider) &&
           (f != Command<FormatMethod> || !Sci(doc->second.editor, SCI_GETREADONLY));
}
void FormatBeforeSave(Document& d)
{
    auto& s = *d.session;
    struct WakeDeferred
    {
        const Session& session;
        ~WakeDeferred()
        {
            if (!session.deferred.empty())
            {
                PostTransportWake();
            }
        }
    } wake{s};
    if (!s.Supports("documentFormattingProvider") || Sci(d.editor, SCI_GETREADONLY))
    {
        return;
    }
    Sync(d);
    if (!d.opened)
    {
        return;
    }
    const int id = nextRequest++;
    s.transport->Send({{"jsonrpc", "2.0"},
                       {"id", id},
                       {"method", FormatMethod},
                       {"params", {{"textDocument", {{"uri", d.uri}}}, {"options", FormatOptions(d.editor)}}}});
    // Save is synchronous. Wait on the transport event while pumping paint/sent messages without re-entrant commands.
    HANDLE wakeEvent = s.transport->EventHandle();
    const auto deadline = GetTickCount64() + 1000;
    for (;;)
    {
        Json response;
        for (auto& message : s.transport->Poll())
        {
            if (!message.contains("method") && message.contains("id") && message["id"] == id)
            {
                response = std::move(message);
            }
            else if (message.contains("method") && message.contains("id"))
            {
                Receive(s, message);
            }
            else
            {
                s.deferred.push_back(std::move(message));
            }
        }
        if (!response.is_null())
        {
            if (response.contains("result"))
            {
                FormatResult(d.editor, response.at("result"), s.encoding);
            }
            return;
        }
        if (!s.transport->Error().empty())
        {
            break;
        }
        const auto now = GetTickCount64();
        if (now >= deadline)
        {
            break;
        }
        const DWORD remaining = static_cast<DWORD>(deadline - now);
        const DWORD waitResult =
            wakeEvent ? MsgWaitForMultipleObjects(1, &wakeEvent, FALSE, remaining, QS_SENDMESSAGE | QS_PAINT)
                      : WAIT_TIMEOUT;
        if (waitResult == WAIT_OBJECT_0 + 1)
        {
            MSG msg{};
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
            while (PeekMessageW(&msg, nullptr, WM_PAINT, WM_PAINT, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        else if (waitResult == WAIT_TIMEOUT || waitResult == WAIT_FAILED)
        {
            break;
        }
    }
    Log("Format on save timed out; saving current text");
}
} // namespace
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        instance = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL isUnicode()
{
    return TRUE;
}
extern "C" __declspec(dllexport) const wchar_t* getName()
{
    return L"LSP Client";
}
extern "C" __declspec(dllexport) const wchar_t* multipadGetMainMenuLabel()
{
    return L"LSP Client";
}
extern "C" __declspec(dllexport) BOOL multipadCommandEnabled(UINT id)
{
    return Available(id);
}
extern "C" __declspec(dllexport) void multipadCustomizeMenu(HMENU menu)
{
    try
    {
        BuildOptionsMenu(menu);
    }
    catch (const std::exception& e)
    {
        Error(e);
    }
}
extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* count)
{
    *count = _countof(commands);
    return commands;
}
extern "C" __declspec(dllexport) void setInfo(NppData data)
{
    host = data;
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = WindowProc;
    cls.lpszClassName = L"MultiPad4.LSPClient";
    RegisterClassW(&cls);
    timerWindow = CreateWindowW(cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (!Host(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&highlightIndicator)))
    {
        highlightIndicator = -1;
    }
    if (!Host(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&indicator)))
    {
        indicator = -1;
    }
}
extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM)
{
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL multipadPreTranslateMessage(MSG* m)
{
    static ULONGLONG chordDeadline = 0;
    // Selection Actions also binds Ctrl+Shift+2. Claim it only while an LSP expansion can be undone.
    if (m->message == WM_KEYDOWN && m->wParam == '2' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) < 0 &&
        GetKeyState(VK_MENU) >= 0 && m->hwnd == Editor(Active()) && Available(Item(Shrink)._cmdID))
    {
        Shrink();
        return TRUE;
    }
    if (m->message == WM_KEYDOWN &&
        (chordDeadline || (m->wParam == 'T' && GetKeyState(VK_CONTROL) < 0) ||
         (m->wParam == VK_RETURN && !resultTabs.empty())) &&
        m->hwnd == Editor(Active()))
    {
        if (m->wParam != VK_CONTROL && m->wParam != VK_SHIFT && m->wParam != VK_MENU)
        {
            bool format = chordDeadline && GetTickCount64() < chordDeadline && m->wParam == 'F';
            chordDeadline = 0;
            if ((format || (m->wParam == 'T' && GetKeyState(VK_CONTROL) < 0)) &&
                Available(Item(Command<FormatMethod>)._cmdID))
            {
                if (format)
                {
                    Command<FormatMethod>();
                    return TRUE;
                }
                if (m->wParam == 'T' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) >= 0 &&
                    GetKeyState(VK_MENU) >= 0)
                {
                    chordDeadline = GetTickCount64() + 1500;
                    return TRUE;
                }
            }
        }
        if (m->wParam == VK_RETURN && resultTabs.contains(Active()))
        {
            const auto& [rows, tabEncoding] = resultTabs.at(Active());
            auto line = Sci(m->hwnd, SCI_LINEFROMPOSITION, Sci(m->hwnd, SCI_GETCURRENTPOS));
            try
            {
                if (line >= 0 && static_cast<size_t>(line) < rows.size())
                {
                    Jump(rows[line], tabEncoding);
                }
            }
            catch (const std::exception& e)
            {
                Error(e);
            }
            return TRUE;
        }
    }
    if (m->message == WM_KEYDOWN && m->wParam == VK_ESCAPE)
    {
        ++epoch;
        scheduledMethod.clear();
        ScheduleScheduledTimer();
        ClearCompletion();
        signatureBuffer = 0;
    }
    if (m->message == WM_IME_STARTCOMPOSITION)
    {
        ++epoch;
        ClearCompletion();
    }
    return FALSE;
}
extern "C" __declspec(dllexport) BOOL multipadHandleEditorNotification(const SCNotification* n)
{
    if (!n)
    {
        return FALSE;
    }
    if (n->nmhdr.code == SCN_DOUBLECLICK && resultTabs.contains(Active()) && n->nmhdr.hwndFrom == Editor(Active()))
    {
        const auto& [rows, tabEncoding] = resultTabs.at(Active());
        try
        {
            if (n->line >= 0 && static_cast<size_t>(n->line) < rows.size())
            {
                Jump(rows[n->line], tabEncoding);
            }
        }
        catch (const std::exception& e)
        {
            Error(e);
        }
        return TRUE;
    }
    if (!enabled)
    {
        return FALSE;
    }
    const bool selecting = n->nmhdr.code == SCN_AUTOCSELECTION && completion.buffer != 0;
    try
    {
        auto found = documents.find(Active());
        if (found == documents.end() || found->second.editor != n->nmhdr.hwndFrom)
        {
            found = std::find_if(documents.begin(), documents.end(),
                                 [&](const auto& item)
                                 {
                                     return item.second.editor == n->nmhdr.hwndFrom;
                                 });
        }
        if (found == documents.end())
        {
            return FALSE;
        }
        auto& d = found->second;
        switch (n->nmhdr.code)
        {
        case SCN_MODIFIED:
            if (n->modificationType & (SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE))
            {
                if (d.opened && !d.disabled && !d.session->failed && d.session->SyncKind() == 2 &&
                    options[Incremental] && !d.pendingFullSync && n->length > 0)
                {
                    auto splitsBoundary = [](HWND h, LRESULT pos)
                    {
                        const LRESULT docLen = Sci(h, SCI_GETLENGTH);
                        if (pos > 0 && pos < docLen)
                        {
                            if (Sci(h, SCI_GETCHARAT, pos - 1) == '\r' && Sci(h, SCI_GETCHARAT, pos) == '\n')
                            {
                                return true;
                            }
                            if ((Sci(h, SCI_GETCHARAT, pos) & 0xc0) == 0x80)
                            {
                                return true;
                            }
                        }
                        return false;
                    };
                    if (n->modificationType & SC_MOD_BEFOREDELETE)
                    {
                        if (splitsBoundary(d.editor, n->position) || splitsBoundary(d.editor, n->position + n->length))
                        {
                            d.pendingFullSync = true;
                            d.pendingEdit.reset();
                            d.pendingChanges.clear();
                            d.pendingChangeBytes = 0;
                        }
                        else
                        {
                            const auto start = EditorPosition(d.editor, n->position, d.session->encoding);
                            const auto end = EditorPosition(d.editor, n->position + n->length, d.session->encoding);
                            d.pendingEdit = PendingRange{true, n->position, n->length, start, end};
                        }
                    }
                    else
                    {
                        if (splitsBoundary(d.editor, n->position))
                        {
                            d.pendingFullSync = true;
                            d.pendingEdit.reset();
                            d.pendingChanges.clear();
                            d.pendingChangeBytes = 0;
                        }
                        else
                        {
                            const auto start = EditorPosition(d.editor, n->position, d.session->encoding);
                            d.pendingEdit = PendingRange{false, n->position, n->length, start, start};
                        }
                    }
                }
            }
            if (n->modificationType == 0 || (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
            {
                d.selections.clear();
                ClearHighlights(d.editor);
                ++d.revision;
                d.dirty = true;
                d.syncRejected = false;
                d.changed = GetTickCount64();
                if (completion.buffer == d.id)
                {
                    ClearCompletion();
                }
                ClearDiagnostics(d);
                if (d.opened && !d.disabled && !d.session->failed)
                {
                    const int kind = d.session->SyncKind();
                    if (n->modificationType == 0 || kind == 1 || !options[Incremental])
                    {
                        d.pendingFullSync = true;
                        d.pendingEdit.reset();
                        d.pendingChanges.clear();
                        d.pendingChangeBytes = 0;
                    }
                    else if (kind == 2 && !d.pendingFullSync && n->length > 0)
                    {
                        const auto before = std::exchange(d.pendingEdit, std::nullopt);
                        if (n->modificationType & SC_MOD_INSERTTEXT)
                        {
                            if (!before || before->isDelete || before->position != n->position ||
                                before->length != n->length)
                            {
                                d.pendingFullSync = true;
                                d.pendingChanges.clear();
                                d.pendingChangeBytes = 0;
                            }
                            else
                            {
                                std::string inserted;
                                if (n->text)
                                {
                                    inserted.assign(n->text, static_cast<size_t>(n->length));
                                }
                                else
                                {
                                    inserted.resize(static_cast<size_t>(n->length) + 1);
                                    Sci_TextRangeFull tr{{n->position, n->position + n->length}, inserted.data()};
                                    Sci(d.editor, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
                                    inserted.resize(static_cast<size_t>(n->length));
                                }
                                if (d.pendingChanges.size() >= MaxPendingChanges ||
                                    inserted.size() > MaxPendingChangeBytes - d.pendingChangeBytes)
                                {
                                    d.pendingFullSync = true;
                                    d.pendingChanges.clear();
                                    d.pendingChangeBytes = 0;
                                }
                                else
                                {
                                    d.pendingChangeBytes += inserted.size();
                                    d.pendingChanges.push_back({before->start, before->start, std::move(inserted)});
                                }
                            }
                        }
                        else
                        {
                            if (!before || !before->isDelete || before->position != n->position ||
                                before->length != n->length || d.pendingChanges.size() >= MaxPendingChanges)
                            {
                                d.pendingFullSync = true;
                                d.pendingChanges.clear();
                                d.pendingChangeBytes = 0;
                            }
                            else
                            {
                                d.pendingChanges.push_back({before->start, before->end, {}});
                            }
                        }
                    }
                }
                ScheduleSyncTimer();
            }
            break;
        case SCN_CHARADDED:
            ++inputSequence;
            if (d.id != Active() || n->listType || n->characterSource == SC_CHARACTERSOURCE_TENTATIVE_INPUT ||
                (Host(MPM_GETCOMPLETIONSTATE, d.id) & MPC_COMPOSING))
            {
                break;
            }
            if (d.session->ready && !d.session->failed && !Sci(Editor(d.id), SCI_GETREADONLY))
            {
                if (options[OnTyping] && d.session->Supports("documentOnTypeFormattingProvider") && n->ch > 0 &&
                    n->ch < 128)
                {
                    const auto& provider = d.session->capabilities.at("documentOnTypeFormattingProvider");
                    std::string ch(1, static_cast<char>(n->ch));
                    auto more = provider.value("moreTriggerCharacter", std::vector<std::string>{});
                    if (provider.value("firstTriggerCharacter", "") == ch ||
                        std::find(more.begin(), more.end(), ch) != more.end())
                    {
                        PostMessageW(timerWindow, FormatAfterInput, inputSequence, n->ch);
                    }
                }
                if (options[AutoSignature] && (n->ch == '(' || n->ch == ','))
                {
                    scheduledMethod = SignatureMethod;
                }
                else if (n->ch == '.' || n->ch == '_' || (n->ch >= 'a' && n->ch <= 'z') ||
                         (n->ch >= 'A' && n->ch <= 'Z') || (n->ch >= '0' && n->ch <= '9'))
                {
                    if (d.session->CanComplete())
                    {
                        scheduledMethod = CompleteMethod;
                    }
                    else
                    {
                        scheduledMethod.clear();
                    }
                }
                else
                {
                    scheduledMethod.clear();
                }
                scheduledAt = GetTickCount64() + CharActionDelayMs;
                ScheduleScheduledTimer();
            }
            break;
        case SCN_FOCUSOUT:
            ++inputSequence;
            ++epoch;
            scheduledMethod.clear();
            ScheduleScheduledTimer();
            ClearCompletion();
            signatureBuffer = 0;
            break;
        case SCN_AUTOCSELECTIONCHANGE:
            if (options[Documentation] && completion.buffer == d.id && n->text)
            {
                auto item = completion.items.find(n->text);
                if (item != completion.items.end())
                {
                    auto docs = Content(item->second.value("documentation", Json()));
                    StatusText(docs.empty() ? item->second.value("detail", "") : docs);
                }
            }
            break;
        case SCN_AUTOCSELECTION:
            if (completion.buffer == d.id)
            {
                InsertCompletion(*n);
                return TRUE;
            }
            break;
        case SCN_AUTOCCHARDELETED:
            if (completion.buffer == d.id)
            {
                ClearCompletion();
                return TRUE;
            }
            break;
        case SCN_AUTOCCANCELLED:
            if (completion.buffer == d.id)
            {
                ClearCompletion(false);
            }
            break;
        case SCN_CALLTIPCLICK:
            if (signatureBuffer == d.id && !signatures.empty())
            {
                signatureIndex = (signatureIndex + (n->position == 1 ? signatures.size() - 1 : 1)) % signatures.size();
                Signature();
                return TRUE;
            }
            break;
        case SCN_DWELLSTART:
            if (options[AutoHover] && d.id == Active() && d.session->ready && n->position >= 0)
            {
                Request(HoverMethod, n->position);
                return TRUE;
            }
            break;
        case SCN_DWELLEND:
            if (d.id == Active())
            {
                ++hoverEpoch;
                Sci(Editor(d.id), SCI_CALLTIPCANCEL);
            }
            break;
        }
    }
    catch (const std::exception& e)
    {
        ClearCompletion();
        Error(e);
        return selecting;
    }
    return FALSE;
}
extern "C" __declspec(dllexport) void beNotified(SCNotification* n)
{
    if (!n)
    {
        return;
    }
    try
    {
        if (n->nmhdr.code == NPPN_SHUTDOWN)
        {
            Stop();
            if (timerWindow)
            {
                DestroyWindow(timerWindow);
            }
            timerWindow = nullptr;
            UnregisterClassW(L"MultiPad4.LSPClient", instance);
            return;
        }
        if (n->nmhdr.code == NPPN_READY)
        {
            if (fs::exists(Config()))
            {
                StartServers(false);
            }
            return;
        }
        if (n->nmhdr.code == NPPN_FILEBEFORECLOSE)
        {
            resultTabs.erase(n->nmhdr.idFrom);
            highlightedEditors.erase(Editor(n->nmhdr.idFrom));
        }
        if (!enabled)
        {
            return;
        }
        if (n->nmhdr.code == NPPN_FILEBEFORESAVE && options[OnSave])
        {
            auto doc = documents.find(n->nmhdr.idFrom);
            if (doc != documents.end())
            {
                FormatBeforeSave(doc->second);
            }
        }
        if (n->nmhdr.code == NPPN_BUFFERACTIVATED || n->nmhdr.code == NPPN_FILEOPENED)
        {
            ++inputSequence;
            ++epoch;
            scheduledMethod.clear();
            ScheduleScheduledTimer();
            ClearCompletion();
            signatureBuffer = 0;
            Attach();
        }
        if (n->nmhdr.code == NPPN_FILESAVED)
        {
            Attach();
            auto it = documents.find(n->nmhdr.idFrom);
            if (it != documents.end())
            {
                Sync(it->second);
                auto& s = *it->second.session;
                auto sync = s.capabilities.value("textDocumentSync", Json());
                if (it->second.opened && sync.is_object() && sync.contains("save") && sync["save"] != false)
                {
                    Json params{{"textDocument", {{"uri", it->second.uri}}}};
                    if (sync["save"].is_object() && sync["save"].value("includeText", false))
                    {
                        if (auto h = Editor(it->first))
                        {
                            params["text"] = Text(h);
                        }
                    }
                    s.Send("textDocument/didSave", std::move(params));
                }
            }
        }
        if (n->nmhdr.code == NPPN_FILEBEFORECLOSE)
        {
            auto it = documents.find(n->nmhdr.idFrom);
            if (it != documents.end())
            {
                if (completion.buffer == it->first)
                {
                    ClearCompletion();
                }
                ClearDiagnostics(it->second);
                Host(MPM_SETEXTERNALCOMPLETION, it->first, FALSE);
                if (it->second.opened && !it->second.session->failed)
                {
                    it->second.session->Send("textDocument/didClose", {{"textDocument", {{"uri", it->second.uri}}}});
                }
                documents.erase(it);
                ++epoch;
                ScheduleSyncTimer();
            }
        }
    }
    catch (const std::exception& e)
    {
        Error(e);
    }
}
