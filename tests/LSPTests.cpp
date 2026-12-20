#include "../plugins/LSPClient/Transport.h"
#include <iostream>
#include <chrono>
#include <source_location>
#include <io.h>
#include <fcntl.h>
#include <fstream>
#include "../3rdparty/notepad4-scintilla/scintilla/src/Geometry.h"
#include "../3rdparty/notepad4-scintilla/scintilla/src/PopupText.h"
using namespace lsp;
void Require(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("LSP test failed at line " + std::to_string(where.line()));
}
int main(int argc, char** argv) {
    try {
        if (argc > 1) {
            const std::string_view mode(argv[1]);
            if (mode == "--idle-server") {
                Sleep(INFINITE);
                return 0;
            }
            if (mode == "--exit-test") {
                std::cerr << "mock server fatal detail" << std::endl;
                return 37;
            }
            _setmode(_fileno(stdout), _O_BINARY);
            if (mode == "--flood-count-server") {
                std::string burst;
                for (int i = 0; i < 1100; ++i)
                    burst += Frame({{"jsonrpc", "2.0"}, {"method", "n"}, {"params", i}});
                std::cout << burst << std::flush;
                Sleep(INFINITE);
                return 0;
            }
            if (mode == "--flood-bytes-server") {
                const auto big =
                    Frame({{"jsonrpc", "2.0"}, {"method", "big"}, {"params", std::string(17 * 1024 * 1024, 'b')}});
                std::cout << big << big << std::flush;
                Sleep(INFINITE);
                return 0;
            }
            if (mode == "--disconnect-server") {
                std::cout << Frame({{"jsonrpc", "2.0"}, {"method", "bye"}, {"params", 1}}) << std::flush;
                return 0;
            }
            if (mode == "--disconnect-partial-server") {
                std::cout << "Content-Length: 100\r\n\r\n{\"jsonrpc\":\"2.0\"" << std::flush;
                return 0;
            }
            if (mode == "--coalesced-server") {
                std::string burst;
                for (int i = 0; i < 300; ++i)
                    burst += Frame({{"jsonrpc", "2.0"}, {"id", i}, {"result", i}});
                std::cout << burst << std::flush;
                Sleep(INFINITE);
                return 0;
            }
            if (mode == "--descendant-server") {
                wchar_t exe[32768]{};
                Require(GetModuleFileNameW(nullptr, exe, 32768) != 0);
                auto command = Quote(exe) + L" --idle-server";
                STARTUPINFOW startup{sizeof(startup)};
                startup.dwFlags = STARTF_USESTDHANDLES;
                startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
                startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
                startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
                PROCESS_INFORMATION child{};
                Require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                       nullptr, &startup, &child) != FALSE);
                CloseHandle(child.hThread);
                CloseHandle(child.hProcess);
                std::cout << Frame({{"jsonrpc", "2.0"}, {"pid", child.dwProcessId}}) << std::flush;
                return 0;
            }
            if (mode == "--slow-server") {
                Decoder slow;
                char byte;
                DWORD got = 0;
                while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &got, nullptr) && got) {
                    slow.Feed({&byte, 1}, [](Json value) {
                        const auto reply =
                            Frame({{"jsonrpc", "2.0"}, {"id", value.at("id")}, {"result", value.at("params")}});
                        for (char c : reply) {
                            DWORD sent = 0;
                            Require(WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &c, 1, &sent, nullptr) && sent == 1);
                            if (c == ':') Sleep(1);
                        }
                    });
                }
                return 0;
            }
            Decoder decoder;
            char bytes[8192];
            DWORD count;
            if (mode == "--bench-lsp") {
                _setmode(_fileno(stdin), _O_BINARY);
                auto fnv = [](std::string_view sv) {
                    uint64_t h = 14695981039346656037ULL;
                    for (unsigned char c : sv) {
                        h ^= c;
                        h *= 1099511628211ULL;
                    }
                    return h;
                };
                auto lineByte = [](const std::string& text, const Json& pos) {
                    const int64_t targetLine = pos.at("line").get<int64_t>();
                    const int64_t col = pos.at("character").get<int64_t>();
                    size_t i = 0;
                    for (int64_t l = 0; l < targetLine && i < text.size(); ++l) {
                        while (i < text.size() && text[i] != '\n' && text[i] != '\r')
                            ++i;
                        if (i < text.size() && text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                            i += 2;
                        else if (i < text.size())
                            ++i;
                    }
                    int64_t units = 0;
                    while (units < col && i < text.size() && text[i] != '\r' && text[i] != '\n') {
                        const auto c = static_cast<unsigned char>(text[i]);
                        units += c >= 0xf0 ? 2 : 1;
                        ++i;
                        while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80)
                            ++i;
                    }
                    return i;
                };
                std::map<std::string, std::string> docs;
                Json fmtReply;
                while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), bytes, sizeof(bytes), &count, nullptr) && count) {
                    decoder.Feed({bytes, count}, [&](Json value) {
                        auto send = [](const Json& response) { std::cout << Frame(response) << std::flush; };
                        const auto method = value.value("method", "");
                        if (method == "initialize") {
                            send({{"jsonrpc", "2.0"},
                                  {"id", value["id"]},
                                  {"result",
                                   {{"capabilities",
                                     {{"textDocumentSync", {{"openClose", true}, {"change", 2}, {"save", true}}},
                                      {"hoverProvider", true},
                                      {"documentFormattingProvider", true}}}}}});
                        } else if (method == "textDocument/didOpen") {
                            const auto& td = value["params"]["textDocument"];
                            docs[td["uri"].get<std::string>()] = td["text"].get<std::string>();
                        } else if (method == "textDocument/didChange") {
                            auto& text = docs.at(value["params"]["textDocument"]["uri"].get<std::string>());
                            for (const auto& change : value["params"]["contentChanges"]) {
                                if (change.contains("range")) {
                                    const size_t start = lineByte(text, change["range"]["start"]);
                                    const size_t end = lineByte(text, change["range"]["end"]);
                                    text.replace(start, end - start, change["text"].get<std::string>());
                                } else {
                                    text = change["text"].get<std::string>();
                                }
                            }
                        } else if (method == "textDocument/hover") {
                            const auto& text = docs.at(value["params"]["textDocument"]["uri"].get<std::string>());
                            char buf[32];
                            snprintf(buf, sizeof(buf), "hash=%016llx", static_cast<unsigned long long>(fnv(text)));
                            send({{"jsonrpc", "2.0"},
                                  {"id", value["id"]},
                                  {"result", {{"contents", {{"kind", "plaintext"}, {"value", buf}}}}}});
                        } else if (method == "textDocument/formatting") {
                            const auto& text = docs.at(value["params"]["textDocument"]["uri"].get<std::string>());
                            const size_t lineEnd = text.find_first_of("\r\n");
                            const size_t len = lineEnd == std::string::npos ? text.size() : lineEnd;
                            const std::string cur = text.substr(0, len);
                            const std::string next = cur == "// fmtA" ? "// fmtB" : "// fmtA";
                            Json edit{{"range",
                                       {{"start", {{"line", 0}, {"character", 0}}},
                                        {"end", {{"line", 0}, {"character", static_cast<int>(len)}}}}},
                                      {"newText", next}};
                            fmtReply = {{"jsonrpc", "2.0"}, {"id", value["id"]}, {"result", Json::array({edit})}};
                            send({{"jsonrpc", "2.0"},
                                  {"id", "fmt-cfg"},
                                  {"method", "workspace/configuration"},
                                  {"params", {{"items", Json::array({Json::object()})}}}});
                        } else if (method.empty() && value.value("id", Json()) == "fmt-cfg") {
                            send(fmtReply);
                        } else if (value.contains("id")) {
                            send({{"jsonrpc", "2.0"}, {"id", value["id"]}, {"result", nullptr}});
                        }
                    });
                }
                return 0;
            }
            const bool mock = mode == "--mock-lsp";
            std::string uri;
            Json formattingReply;
            unsigned completions = 0;
            bool diagnosticsOnly = false;
            PositionEncoding serverEnc = PositionEncoding::Utf16;
            int delayFormatMs = 0;
            int pauseOnOpenMs = 0;
            int pauseOnInitMs = 0;
            bool overflowTestMode = false;
            std::map<std::string, std::string> documents;
            while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), bytes, sizeof(bytes), &count, nullptr) && count) {
                decoder.Feed({bytes, count}, [&](Json value) {
                    auto send = [](Json response) { std::cout << Frame(response) << std::flush; };
                    if (!mock) {
                        send({{"jsonrpc", "2.0"}, {"id", value.at("id")}, {"result", value.at("params")}});
                        return;
                    }
                    const auto method = value.value("method", "");
                    Json result = nullptr;
                    if (method == "initialize") {
                        const auto& options = value["params"]["initializationOptions"];
                        diagnosticsOnly = options.is_object() && options.value("diagnosticsOnly", false);
                        const int syncKind = options.is_object() ? options.value("syncKind", 2) : 2;
                        delayFormatMs = options.is_object() ? options.value("delayFormatMs", 0) : 0;
                        pauseOnOpenMs = options.is_object() ? options.value("pauseOnOpenMs", 0) : 0;
                        pauseOnInitMs = options.is_object() ? options.value("pauseOnInitMs", 0) : 0;
                        overflowTestMode = pauseOnOpenMs > 0;
                        const std::string encName =
                            options.is_object() ? options.value("positionEncoding", std::string{}) : std::string{};
                        if (encName == "utf-8")
                            serverEnc = PositionEncoding::Utf8;
                        else if (encName == "utf-32")
                            serverEnc = PositionEncoding::Utf32;
                        else
                            serverEnc = PositionEncoding::Utf16;
                        Json syncCaps = {{"openClose", true}, {"change", syncKind}, {"save", true}};
                        if (pauseOnOpenMs > 0) syncCaps["save"] = {{"includeText", true}};
                        result = {{"capabilities",
                                   {{"textDocumentSync", std::move(syncCaps)},
                                    {"completionProvider", Json::object()},
                                    {"hoverProvider", true},
                                    {"definitionProvider", true},
                                    {"referencesProvider", true},
                                    {"documentOnTypeFormattingProvider", {{"firstTriggerCharacter", "\n"}}},
                                    {"documentFormattingProvider", true},
                                    {"selectionRangeProvider", true}}}};
                        if (!encName.empty()) result["capabilities"]["positionEncoding"] = encName;
                        if (diagnosticsOnly) result["capabilities"].erase("completionProvider");
                    } else if (method == "textDocument/didOpen") {
                        Require(value["params"]["textDocument"]["version"] == 1);
                        uri = value["params"]["textDocument"]["uri"].get<std::string>();
                        documents[uri] = value["params"]["textDocument"]["text"].get<std::string>();
                        if (pauseOnInitMs > 0) {
                            Sleep(static_cast<DWORD>(pauseOnInitMs));
                            pauseOnInitMs = 0;
                        }
                        auto notification = Json::parse(
                            R"({"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":"","version":1,"diagnostics":[{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":1}},"message":"mock diagnostic","severity":1}]}})");
                        notification["params"]["uri"] = uri;
                        notification["params"]["diagnostics"][0]["range"]["end"]["character"] = 999999;
                        auto malformed = notification["params"]["diagnostics"][0];
                        malformed["range"]["end"]["character"] = "invalid";
                        notification["params"]["diagnostics"].insert(notification["params"]["diagnostics"].begin(),
                                                                     malformed);
                        send(notification);
                    } else if (method == "textDocument/didSave") {
                        if (pauseOnOpenMs > 0) {
                            Sleep(static_cast<DWORD>(pauseOnOpenMs));
                            pauseOnOpenMs = 0;
                        }
                    } else if (method == "textDocument/didChange") {
                        auto& text = documents.at(value["params"]["textDocument"]["uri"].get<std::string>());
                        for (const auto& change : value["params"]["contentChanges"]) {
                            if (change.contains("range")) {
                                auto start = Offset(text, change["range"]["start"], serverEnc),
                                     end = Offset(text, change["range"]["end"], serverEnc);
                                text.replace(start, end - start, change["text"].get<std::string>());
                            } else {
                                text = change["text"].get<std::string>();
                            }
                        }
                        if (text == "exit-server") ExitProcess(37);
                        if (text == "verify-sync:recovered")
                        {
                            Require(value["params"]["textDocument"]["version"] == 2);
                        }
                        if (overflowTestMode && text.starts_with("verify-sync:INC_")) {
                            send({{"jsonrpc", "2.0"},
                                  {"method", "textDocument/publishDiagnostics"},
                                  {"params",
                                   {{"uri", value["params"]["textDocument"]["uri"]},
                                    {"diagnostics", Json::array({{{"range",
                                                                   {{"start", {{"line", 0}, {"character", 0}}},
                                                                    {"end", {{"line", 0}, {"character", 4}}}}},
                                                                  {"message", "inc-overflow-ok"}}})}}}});
                        }
                    } else if (method == "textDocument/completion") {
                        if (diagnosticsOnly) ExitProcess(38);
                        Sleep(100);
                        if (++completions == 1) {
                            send({{"jsonrpc", "2.0"},
                                  {"id", value["id"]},
                                  {"result", {{"isIncomplete", true}, {"items", Json::array()}}}});
                            return;
                        }
                        if (completions == 2) Require(value["params"]["context"]["triggerKind"] == 3);
                        result = Json::parse(
                            R"([{"label":"hello","detail":"completion documentation","textEdit":{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":2}},"newText":"hello"},"additionalTextEdits":[{"range":{"start":{"line":0,"character":2},"end":{"line":0,"character":2}},"newText":";"}]}])");
                        const auto& current = documents.at(value["params"]["textDocument"]["uri"].get<std::string>());
                        if (current == "fb")
                            result = Json::array({{{"label", "fooBar"}}});
                        else if (current == "alias")
                            result = Json::array({{{"label", "Pretty Display"},
                                                   {"filterText", "alias"},
                                                   {"insertText", "resolvedText"}}});
                        result[0]["labelDetails"] = {{"detail", "(int value)"}, {"description", "void"}};
                        if (current == "he2") {
                            result[0]["label"] = "he2Result";
                            result[0]["textEdit"]["range"]["end"]["character"] = 3;
                            result[0]["additionalTextEdits"][0]["range"]["start"]["character"] = 3;
                            result[0]["additionalTextEdits"][0]["range"]["end"]["character"] = 3;
                        }
                        if (current == "he") {
                            for (const auto label :
                                 {"const QChar * constData() const", "QString::const_iterator constEnd() const",
                                  "bool endsWith(const QString &s) const",
                                  "bool startsWith(QLatin1StringView s) const"})
                                result.push_back({{"label", label}, {"sortText", "z"}});
                        }
                    } else if (method == "textDocument/hover") {
                        const auto& curText = documents.at(value["params"]["textDocument"]["uri"].get<std::string>());
                        if (curText.starts_with("verify-sync:")) {
                            result = {{"contents", {{"kind", "plaintext"}, {"value", "SYNC_OK:" + curText}}}};
                        } else {
                            send({{"jsonrpc", "2.0"}, {"method", "window/logMessage"}, {"params", {{"message", 7}}}});
                            result = {
                                {"contents",
                                 {{"kind", "markdown"},
                                  {"value",
                                   "**variable** `kDevToolsPortFirst`\n\n---\nType: `const quint16 (aka const unsigned "
                                   "short)`\n\nValue = `9222 (0x2406)`\n\nChromium's DevTools listener captures the "
                                   "verification overlay screenshot. A run that was force-killed can leave that "
                                   "listening socket behind; the next launch chooses a free port instead. Unicode: "
                                   "中文 / café / 😀.\n\n```cpp\nconstexpr quint16 kDevToolsPortFirst = 9222;\n```"}}}};
                        }
                        Require(value.at("params").contains("position"));
                    } else if (method == "textDocument/signatureHelp") {
                        const auto& curText = documents.at(value["params"]["textDocument"]["uri"].get<std::string>());
                        if (curText.starts_with("verify-sync:")) {
                            result = {
                                {"signatures",
                                 Json::array({{{"label", "fn_\xe4\xb8\xad\xe6\x96\x87\xf0\x9f\x98\x80(int x)"},
                                               {"parameters", Json::array({{{"label", Json::array({8, 13})}}})}}})},
                                {"activeSignature", 0},
                                {"activeParameter", 0}};
                        } else {
                            result = Json::parse(
                                R"json({"signatures":[{"label":"hello(int value)","parameters":[{"label":[6,15]}]},{"label":"hello(double value)","parameters":[{"label":[6,18]}]}],"activeSignature":null,"activeParameter":null})json");
                        }
                    } else if (method == "textDocument/onTypeFormatting") {
                        const auto& params = value.at("params");
                        Require(params.at("ch") == "\n" && params.at("position").at("character") == 4);
                        result = Json::parse(
                            R"([{"range":{"start":{"line":1,"character":0},"end":{"line":1,"character":4}},"newText":"  "}])");
                    } else if (method == "textDocument/formatting") {
                        if (delayFormatMs > 0) {
                            Sleep(static_cast<DWORD>(delayFormatMs));
                            send({{"jsonrpc", "2.0"}, {"id", value.at("id")}, {"result", Json::array()}});
                            return;
                        }
                        const auto& text =
                            documents.at(value.at("params").at("textDocument").at("uri").get<std::string>());
                        const std::string formattedText = text.starts_with("verify-sync:")
                                                              ? ("VERIFIED:" + text)
                                                              : (text == "he" ? "formatted" : "  first   middle  last");
                        Json edit{{"range",
                                   {{"start", Position(text, 0, serverEnc)},
                                    {"end", Position(text, text.size(), serverEnc)}}},
                                  {"newText", formattedText}};
                        formattingReply = {{"jsonrpc", "2.0"}, {"id", value.at("id")}, {"result", Json::array({edit})}};
                        send({{"jsonrpc", "2.0"},
                              {"id", "format-settings"},
                              {"method", "workspace/configuration"},
                              {"params", {{"items", Json::array({Json::object()})}}}});
                        return;
                    } else if (method.empty() && value.at("id") == "format-settings") {
                        Require(value.at("result").size() == 1);
                        send(formattingReply);
                        return;
                    } else if (method == "textDocument/selectionRange")
                        result = Json::parse(
                            R"([{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":2}}}])");
                    else if (method == "textDocument/definition" || method == "textDocument/references") {
                        result = Json::parse(
                            R"([{"uri":"","range":{"start":{"line":0,"character":0},"end":{"line":0,"character":1}}}])");
                        result[0]["uri"] = uri;
                    }
                    if (value.contains("id")) send({{"jsonrpc", "2.0"}, {"id", value["id"]}, {"result", result}});
                });
            }
            return 0;
        }
        namespace popup = Scintilla::Internal::PopupText;
        Require(popup::Next("signed value").kind == popup::Kind::Keyword);
        Require(popup::Next("unsignedValue").kind == popup::Kind::Type);
        Require(popup::Next("method (int)").kind == popup::Kind::Function);
        Require(popup::Next("\"a\\\"b\" next").length == 6);
        Require(popup::Next("中文😀").length == std::string_view("中文😀").size());
        const std::string text = "a\xf0\x9f\x98\x80\xe4\xb8\xad\r\nnext\rlast\n";
        Require(Position(text, 5) == Json({{"line", 0}, {"character", 3}}));
        Require(Position(text, 5, PositionEncoding::Utf8) == Json({{"line", 0}, {"character", 5}}));
        Require(Position(text, 5, PositionEncoding::Utf32) == Json({{"line", 0}, {"character", 2}}));
        Require(Offset(text, {{"line", 0}, {"character", 4}}) == 8);
        Require(Offset(text, {{"line", 0}, {"character", 8}}, PositionEncoding::Utf8) == 8);
        Require(Offset(text, {{"line", 0}, {"character", 3}}, PositionEncoding::Utf32) == 8);
        Require(Offset(text, {{"line", 1}, {"character", 2}}) == 12);
        Require(Offset(text, {{"line", 2}, {"character", 0}}) == 15);
        bool rejected = false;
        try {
            Offset(text, {{"line", 0}, {"character", 2}});
        } catch (...) {
            rejected = true;
        }
        Require(rejected);
        rejected = false;
        try {
            Offset(text, {{"line", 0}, {"character", 2}}, PositionEncoding::Utf8);
        } catch (...) {
            rejected = true;
        }
        Require(rejected);
        rejected = false;
        try {
            Offset(text, {{"line", 0}, {"character", 4}}, PositionEncoding::Utf32);
        } catch (...) {
            rejected = true;
        }
        Require(rejected);
        for (const auto enc : {PositionEncoding::Utf8, PositionEncoding::Utf16, PositionEncoding::Utf32}) {
            for (const auto& pair :
                 std::vector<std::pair<std::string, std::string>>{{"abc", "abXc"},
                                                                  {text, text + "!"},
                                                                  {"a\r\nb", "a\nb"},
                                                                  {"a\xf0\x9f\x98\x80", "a\xf0\x9f\x98\x81"},
                                                                  {"abc", ""},
                                                                  {"", "abc"}}) {
                auto change = Change(pair.first, pair.second, enc);
                auto begin = Offset(pair.first, change["range"]["start"], enc),
                     end = Offset(pair.first, change["range"]["end"], enc);
                auto applied = pair.first;
                applied.replace(begin, end - begin, change["text"].get<std::string>());
                Require(applied == pair.second);
            }
        }
        Json value{{"jsonrpc", "2.0"}, {"id", 1}, {"params", {{"text", text}}}};
        const Json escaped{{"\"\\\n", Json::array({text, "\b\t\n\f\r\x01", true, false, nullptr, -1, UINT64_MAX, 0.125,
                                                   Json::object(), Json::array()})}};
        Require(EstimateJsonBytes(escaped) == escaped.dump().size());
        auto frame = Frame(value);
        Decoder decoder;
        int count = 0;
        for (char c : frame)
            decoder.Feed({&c, 1}, [&](Json message) {
                Require(message == value);
                ++count;
            });
        decoder.Feed(frame + frame, [&](Json message) {
            Require(message == value);
            ++count;
        });
        Require(count == 3);
        // Verify 2-arg callback delivers exact wire body length (not dump().size()) and handles split boundaries.
        {
            const std::string prettyBody = "{\n  \"jsonrpc\" : \"2.0\",\n  \"id\" : 42,\n  \"params\" : \"ok\"\n}";
            const std::string customHeader =
                "Content-Type: application/vscode-jsonrpc; charset=utf-8\r\ncontent-length:    " +
                std::to_string(prettyBody.size()) + "\r\n\r\n";
            const std::string customFrame = customHeader + prettyBody;
            // Split right inside "\r\n\r\n" (empty buffer -> buffered partial header -> body).
            {
                Decoder splitHdr;
                size_t seen = 0, seenLen = 0;
                const auto splitAt = customHeader.size() - 2;
                splitHdr.Feed(std::string_view(customFrame).substr(0, splitAt), [&](Json, size_t) { ++seen; });
                Require(seen == 0);
                splitHdr.Feed(std::string_view(customFrame).substr(splitAt), [&](Json msg, size_t len) {
                    ++seen;
                    seenLen = len;
                    Require(msg.at("id") == 42);
                });
                Require(seen == 1 && seenLen == prettyBody.size());
            }
            // Split right after "\r\n\r\n" (tests cached header on empty buffer, zero-copy body, and partial body).
            {
                Decoder afterHdr;
                size_t seen = 0, seenLen = 0;
                afterHdr.Feed(customHeader, [&](Json, size_t) { ++seen; });
                Require(seen == 0);
                afterHdr.Feed(prettyBody, [&](Json msg, size_t len) {
                    ++seen;
                    seenLen = len;
                    Require(msg.at("id") == 42);
                });
                Require(seen == 1 && seenLen == prettyBody.size());
            }
            // Partial body after header, followed by second message coalesced in next feed.
            {
                Decoder mixed;
                size_t seen = 0;
                const std::string two = customFrame + frame;
                mixed.Feed(std::string_view(two).substr(0, customHeader.size() + 5), [&](Json, size_t) { ++seen; });
                Require(seen == 0);
                mixed.Feed(std::string_view(two).substr(customHeader.size() + 5), [&](Json, size_t len) {
                    Require((seen == 0 && len == prettyBody.size()) ||
                            (seen == 1 && len == frame.size() - frame.find('{')));
                    ++seen;
                });
                Require(seen == 2);
            }
        }
        // Coalesced stream + odd-sized chunking to exercise cursor advancement and buffer compaction.
        {
            std::string stream;
            for (int i = 0; i < 1200; ++i)
                stream +=
                    Frame({{"jsonrpc", "2.0"}, {"id", i}, {"params", {{"seq", i}, {"pad", std::string(64, 'p')}}}});
            Decoder coalesced;
            int nextId = 0;
            for (size_t off = 0; off < stream.size(); off += 777) {
                const size_t len = (std::min)(size_t{777}, stream.size() - off);
                coalesced.Feed(std::string_view(stream).substr(off, len), [&](Json msg, size_t bodyLen) {
                    Require(msg.at("id") == nextId++);
                    Require(bodyLen > 0 && bodyLen <= MaxMessage);
                });
            }
            Require(nextId == 1200);
        }
        // Large message (> MaxRetainedBuffer = 2 MiB) fed in 4 KiB chunks followed by a small message.
        {
            const Json bigMsg{{"jsonrpc", "2.0"}, {"id", 99}, {"result", std::string(3 * 1024 * 1024, 'z')}};
            const auto bigFrame = Frame(bigMsg);
            Decoder largeDec;
            int got = 0;
            for (size_t off = 0; off < bigFrame.size(); off += 4096) {
                const size_t len = (std::min)(size_t{4096}, bigFrame.size() - off);
                largeDec.Feed(std::string_view(bigFrame).substr(off, len), [&](Json msg, size_t bodyLen) {
                    Require(msg.at("id") == 99 && bodyLen == bigMsg.dump().size());
                    ++got;
                });
            }
            largeDec.Feed(frame, [&](Json msg, size_t) {
                Require(msg == value);
                ++got;
            });
            Require(got == 2);
        }
        // Oversized message rejected by Frame and Decoder.
        {
            bool frameThrew = false;
            try {
                Frame({{"jsonrpc", "2.0"}, {"method", "big"}, {"params", std::string(MaxMessage + 1, 'a')}});
            } catch (...) {
                frameThrew = true;
            }
            Require(frameThrew);
        }
        for (std::string invalid :
             {std::string("Content-Length: 0\r\n\r\n"), std::string("Content-Length: -1\r\n\r\n"),
              std::string("Content-Length: 12abc\r\n\r\n"), std::string("Content-Length: \r\n\r\n"),
              std::string("Content-Length: 33554433\r\n\r\n"), std::string("Content-Length: 999999999\r\n\r\n"),
              std::string("Content-Length: 2\r\nContent-Length: 2\r\n\r\n{}"),
              std::string("Content-Length: 2\r\ncontent-length: 2\r\n\r\n{}"),
              std::string("MalformedHeaderNoColon\r\nContent-Length: 2\r\n\r\n{}"), std::string("Other: 2\r\n\r\n{}"),
              std::string("Content-Length: 2\r\n\r\n{}"), std::string("Content-Length: 2\r\n\r\n[]"),
              std::string("X-Pad: ") + std::string(8200, 'x') + "\r\n\r\n",
              std::string("X-Pad: ") + std::string(8200, 'x')}) {
            bool threw = false;
            try {
                Decoder bad;
                bad.Feed(invalid, [](Json) {});
            } catch (...) {
                threw = true;
            }
            Require(threw);
        }
        // Split oversized header across two Feed calls must also throw.
        {
            bool threw = false;
            try {
                Decoder badSplit;
                badSplit.Feed("X-Pad: " + std::string(5000, 'x'), [](Json) {});
                badSplit.Feed(std::string(4000, 'y') + "\r\n\r\n", [](Json) {});
            } catch (...) {
                threw = true;
            }
            Require(threw);
        }
        Require(Quote(L"a b\\") == L"\"a b\\\\\"");
        wchar_t executable[32768];
        GetModuleFileNameW(nullptr, executable, _countof(executable));
        {
            Transport transport(Quote(executable) + L" --server", std::filesystem::path(executable).parent_path());
            auto reject = [&](Json message)
            {
                try
                {
                    transport.Send(std::move(message));
                }
                catch (const InvalidMessage&)
                {
                    Require(transport.Error().empty());
                    return;
                }
                Require(false);
            };
            reject({{"params", Json::array({"\xed\xa0\x80"})}});
            reject({{"params", {{"\xc2", 1}}}});
            reject({{"params", std::string(MaxMessage / 6, '\x01')}});
            transport.Send(value);
            bool returned = false;
            for (int i = 0; i < 200 && !returned; ++i) {
                for (const auto& response : transport.Poll()) {
                    Require(response.at("result") == value.at("params"));
                    returned = true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(returned);
        }
        // Failed process creation exercises pipe/job/callback rollback.
        {
            bool failed = false;
            try {
                Transport invalid(L"Z:/missing-multipad4-server.exe", std::filesystem::path(executable).parent_path());
            } catch (const std::runtime_error&) {
                failed = true;
            }
            Require(failed);
        }
        // Slow bytewise output splits headers and payloads while sends remain FIFO.
        {
            Transport transport(Quote(executable) + L" --slow-server", std::filesystem::path(executable).parent_path());
            for (int i = 0; i < 3; ++i)
                transport.Send({{"jsonrpc", "2.0"}, {"id", i}, {"params", i}});
            int got = 0;
            const auto deadline = GetTickCount64() + 5000;
            while (got < 3 && GetTickCount64() < deadline) {
                Require(WaitForSingleObject(transport.EventHandle(), 1000) == WAIT_OBJECT_0);
                for (const auto& reply : transport.Poll()) {
                    Require(reply.at("id") == got && reply.at("result") == got);
                    ++got;
                }
            }
            Require(got == 3 && transport.Error().empty());
        }
        // A grandchild holding both pipes cannot keep destruction blocked.
        {
            HANDLE descendant = nullptr;
            {
                Transport transport(Quote(executable) + L" --descendant-server",
                                    std::filesystem::path(executable).parent_path());
                Require(WaitForSingleObject(transport.EventHandle(), 5000) == WAIT_OBJECT_0);
                const auto replies = transport.Poll();
                Require(replies.size() == 1);
                descendant = OpenProcess(SYNCHRONIZE, FALSE, replies.front().at("pid").get<DWORD>());
                Require(descendant != nullptr);
            }
            const DWORD ended = WaitForSingleObject(descendant, 5000);
            CloseHandle(descendant);
            Require(ended == WAIT_OBJECT_0);
        }
        // Destruction must cancel a reader blocked on an idle server.
        {
            Transport transport(Quote(executable) + L" --server", std::filesystem::path(executable).parent_path());
        }
        {
            Transport transport(Quote(executable) + L" --idle-server", std::filesystem::path(executable).parent_path());
            transport.Send({{"jsonrpc", "2.0"}, {"method", "test"}, {"params", std::string(1024 * 1024, 'x')}});
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const auto log = std::filesystem::temp_directory_path() /
                         (L"MultiPad4-LSP-exit-" + std::to_wstring(GetCurrentProcessId()) + L".log");
        {
            Transport transport(Quote(executable) + L" --exit-test", std::filesystem::path(executable).parent_path(),
                                log);
            bool exited = false;
            for (int i = 0; i < 200 && !exited; ++i) {
                exited = transport.Error().find("0x00000025") != std::string::npos;
                if (!exited) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(exited);
        }
        {
            std::ifstream input(log);
            std::string detail((std::istreambuf_iterator<char>(input)), {});
            Require(detail.find("mock server fatal detail") != std::string::npos);
        }
        std::filesystem::remove(log);
        // End-to-end coalesced burst over Transport.
        {
            Transport transport(Quote(executable) + L" --coalesced-server",
                                std::filesystem::path(executable).parent_path());
            int total = 0;
            for (int i = 0; i < 200 && total < 300; ++i) {
                for (const auto& msg : transport.Poll()) {
                    Require(msg.at("id") == total);
                    ++total;
                }
                if (total < 300) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(total == 300);
        }
        // End-to-end large message + Poll() receive-byte counter reset across > MaxMessage cumulative traffic.
        {
            Transport transport(Quote(executable) + L" --server", std::filesystem::path(executable).parent_path());
            const std::string bigParam(20 * 1024 * 1024, 'k');
            for (int round = 0; round < 2; ++round) {
                transport.Send({{"jsonrpc", "2.0"}, {"id", round}, {"method", "big"}, {"params", bigParam}});
                bool got = false;
                for (int i = 0; i < 300 && !got; ++i) {
                    for (const auto& response : transport.Poll()) {
                        Require(response.at("id") == round &&
                                response.at("result").get<std::string>().size() == bigParam.size());
                        got = true;
                    }
                    if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                Require(got);
            }
        }
        // Receive queue message-count overflow (>= 1024).
        {
            Transport transport(Quote(executable) + L" --flood-count-server",
                                std::filesystem::path(executable).parent_path());
            bool overflowed = false;
            for (int i = 0; i < 300 && !overflowed; ++i) {
                overflowed = transport.Error().find("LSP receive queue overflow") != std::string::npos;
                if (!overflowed) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(overflowed);
        }
        // Receive queue byte-limit overflow (> MaxMessage across 2 messages).
        {
            Transport transport(Quote(executable) + L" --flood-bytes-server",
                                std::filesystem::path(executable).parent_path());
            bool overflowed = false;
            for (int i = 0; i < 300 && !overflowed; ++i) {
                overflowed = transport.Error().find("LSP receive queue overflow") != std::string::npos;
                if (!overflowed) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(overflowed);
        }
        // Send queue overflow (> MaxMessage).
        {
            Transport transport(Quote(executable) + L" --idle-server", std::filesystem::path(executable).parent_path());
            const std::string chunk(12 * 1024 * 1024, 's');
            bool threwOverflow = false;
            try {
                for (int i = 0; i < 4; ++i)
                    transport.Send({{"jsonrpc", "2.0"}, {"method", "s"}, {"params", chunk}});
            } catch (const std::runtime_error& e) {
                threwOverflow = std::string_view(e.what()).find("LSP send queue overflow") != std::string::npos;
            }
            Require(threwOverflow);
        }
        // Server clean disconnect after delivering one message and mid-frame disconnect.
        {
            Transport transport(Quote(executable) + L" --disconnect-server",
                                std::filesystem::path(executable).parent_path());
            bool disconnected = false;
            int got = 0;
            for (int i = 0; i < 200 && !disconnected; ++i) {
                got += static_cast<int>(transport.Poll().size());
                disconnected = transport.Error().find("Language server disconnected") != std::string::npos;
                if (!disconnected) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            got += static_cast<int>(transport.Poll().size());
            Require(disconnected && got == 1);
        }
        {
            Transport transport(Quote(executable) + L" --disconnect-partial-server",
                                std::filesystem::path(executable).parent_path());
            bool disconnected = false;
            for (int i = 0; i < 200 && !disconnected; ++i) {
                disconnected = transport.Error().find("Language server disconnected") != std::string::npos;
                if (!disconnected) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Require(disconnected && transport.Poll().empty());
        }
        // Strict FIFO message ordering, EventHandle wakeup/reset, and coalesced wake callback on writer thread.
        {
            std::atomic<int> wakes{0};
            Transport transport(Quote(executable) + L" --server", std::filesystem::path(executable).parent_path(), {},
                                [&] { ++wakes; });
            Require(transport.EventHandle() != nullptr);
            Require(WaitForSingleObject(transport.EventHandle(), 0) == WAIT_TIMEOUT);
            for (int seq = 0; seq < 250; ++seq)
                transport.Send({{"jsonrpc", "2.0"}, {"id", seq}, {"method", "echo"}, {"params", seq}});
            int receivedSeq = 0;
            const auto deadline = GetTickCount64() + 5000;
            while (receivedSeq < 250 && GetTickCount64() < deadline) {
                Require(WaitForSingleObject(transport.EventHandle(), 500) == WAIT_OBJECT_0);
                for (const auto& msg : transport.Poll()) {
                    Require(msg.at("id") == receivedSeq && msg.at("result") == receivedSeq);
                    ++receivedSeq;
                }
            }
            Require(receivedSeq == 250 && wakes.load() > 0);
            Require(WaitForSingleObject(transport.EventHandle(), 0) == WAIT_TIMEOUT);
        }
        // Native retirement returns ownership immediately; pending I/O and final payload
        // destruction complete on a worker while the transport's module stays retained.
        {
            wchar_t backend[16]{};
            const DWORD length = GetEnvironmentVariableW(L"MULTIPAD4_LSP_IO", backend, 16);
            if ((length == 8 && std::wstring_view(backend) == L"callback") ||
                (length == 9 && std::wstring_view(backend) == L"coroutine")) {
                HANDLE destroyed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                Require(destroyed != nullptr);
                const DWORD caller = GetCurrentThreadId();
                auto lifetime = std::shared_ptr<int>(new int(0), [destroyed, caller](int* value) {
                    delete value;
                    Require(GetCurrentThreadId() != caller);
                    SetEvent(destroyed);
                });
                auto transport = std::make_unique<Transport>(Quote(executable) + L" --idle-server",
                                                             std::filesystem::path(executable).parent_path(),
                                                             std::filesystem::path{}, [lifetime] {});
                lifetime.reset();
                Transport::Retire(std::move(transport));
                Require(WaitForSingleObject(destroyed, 10000) == WAIT_OBJECT_0);
                CloseHandle(destroyed);
            }
        }
        // Stress exit wakeup on writer/reader destruction (20 rapid cycles).
        for (int cycle = 0; cycle < 20; ++cycle) {
            Transport transport(Quote(executable) + L" --idle-server", std::filesystem::path(executable).parent_path());
            if (cycle % 2 == 0) transport.Send({{"jsonrpc", "2.0"}, {"method", "ping"}, {"params", cycle}});
        }
        std::cout << "LSP framing, UTF-16, quoting, process I/O and cancellation passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
