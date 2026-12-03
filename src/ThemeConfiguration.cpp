#include "LanguageConfiguration.h"
#include "ConfigurationXml.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#ifdef MULTIPAD4_THEME_ENUM_TEST
#include "../tests/ThemeEnumerationHooks.h"
#endif
namespace {
const std::wstring* FindAttribute(const ConfigurationXmlNode& node, std::wstring_view key) noexcept {
    const auto found = node.attributes.find(key);
    return found == node.attributes.end() ? nullptr : &found->second;
}
uint32_t Color(std::wstring_view value) {
    if (value.size() != 6) throw std::runtime_error("Color must contain six RGB hex digits");
    unsigned result = 0;
    for (wchar_t ch : value) {
        unsigned digit = ch >= L'0' && ch <= L'9'   ? ch - L'0'
                         : ch >= L'A' && ch <= L'F' ? ch - L'A' + 10
                         : ch >= L'a' && ch <= L'f' ? ch - L'a' + 10
                                                    : 99;
        if (digit > 15) throw std::runtime_error("Invalid RGB color");
        result = (result << 4) | digit;
    }
    return result;
}
void AppendHex(std::wstring& out, uint32_t value) {
    static constexpr wchar_t kHexDigits[] = L"0123456789ABCDEF";
    if (value <= 0xFFFFFFu) {
        const size_t offset = out.size();
        out.resize(offset + 6);
        for (int i = 5; i >= 0; --i) {
            out[offset + static_cast<size_t>(i)] = kHexDigits[value & 0xFu];
            value >>= 4;
        }
        return;
    }
    wchar_t buffer[16]{};
    int pos = 16;
    while (value) {
        buffer[--pos] = kHexDigits[value & 0xFu];
        value >>= 4;
    }
    out.append(buffer + pos, buffer + 16);
}
std::wstring Hex(uint32_t value) {
    std::wstring result;
    AppendHex(result, value);
    return result;
}
void AppendInt(std::wstring& out, int value) {
    char buffer[16];
    const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    (void)ec;
    for (const char* it = buffer; it != ptr; ++it)
        out.push_back(static_cast<wchar_t>(*it));
}
StylePatch ParsePatch(const ConfigurationXmlNode& node) {
    StylePatch result;
    static constexpr std::array<std::wstring_view, 9> kAttributes = {
        L"id", L"fg", L"bg", L"font", L"size", L"decorations", L"clear", L"legacy", L"inherit",
    };
    for (const auto& [key, value] : node.attributes)
        if (std::find(kAttributes.begin(), kAttributes.end(), std::wstring_view(key)) == kAttributes.end() &&
            !key.starts_with(L"x-"))
            throw std::runtime_error("Unknown native theme style field: " + ConfigurationUtf8(key));
    if (const auto* foreground = FindAttribute(node, L"fg"); foreground && !foreground->empty())
        result.foreground = Color(*foreground);
    if (const auto* background = FindAttribute(node, L"bg"); background && !background->empty())
        result.background = Color(*background);
    if (const auto* font = FindAttribute(node, L"font")) {
        if (font->size() > 128 || font->find_first_of(L";\r\n") != std::wstring::npos)
            throw std::runtime_error("Invalid font name");
        result.font = *font;
    }
    if (const auto* size = FindAttribute(node, L"size"); size && !size->empty()) {
        int number = static_cast<int>(ConfigurationInteger(*size, 512));
        if (number < 2) throw std::runtime_error("Invalid font size");
        result.size = number;
    }
    if (const auto* flags = FindAttribute(node, L"decorations"); flags && !flags->empty())
        result.decorations = static_cast<unsigned>(ConfigurationInteger(*flags, 7));
    if (const auto* clear = FindAttribute(node, L"clear")) {
        std::wstring_view rest(*clear);
        while (!rest.empty()) {
            const auto comma = rest.find(L',');
            const auto field = comma == std::wstring_view::npos ? rest : rest.substr(0, comma);
            rest = comma == std::wstring_view::npos ? std::wstring_view{} : rest.substr(comma + 1);
            if (field == L"fg") {
                result.foreground.reset();
                result.clearForeground = true;
            } else if (field == L"bg") {
                result.background.reset();
                result.clearBackground = true;
            } else if (field == L"font")
                result.font = L"";
            else if (field == L"size")
                result.size = 0;
            else if (field == L"decorations")
                result.decorations = 0;
            else
                throw std::runtime_error("Unknown theme clear field");
        }
    }
    return result;
}
StylePatch Patch(const ConfigurationXmlNode& node) {
    try {
        return ParsePatch(node);
    } catch (const std::exception& error) {
        throw ConfigurationValidationError(node.line, node.column, error.what());
    }
}
struct KnownStyleIndex {
    std::vector<std::string> ids;
    bool Contains(std::string_view id) const noexcept {
        const auto it = std::lower_bound(ids.begin(), ids.end(), id, std::less<>{});
        return it != ids.end() && *it == id;
    }
};
struct KnownStyleCache {
    std::mutex mutex;
    uint64_t version = 0;
    uint64_t rebuildCount = 0;
    std::shared_ptr<const KnownStyleIndex> index;
};
KnownStyleCache& StyleCache() {
    static KnownStyleCache cache;
    return cache;
}
std::shared_ptr<const KnownStyleIndex> KnownStylesFor(const ConfigurationSnapshot& configuration) {
    auto& cache = StyleCache();
    std::lock_guard lock(cache.mutex);
    if (cache.index && cache.version == configuration.version) return cache.index;
    auto built = std::make_shared<KnownStyleIndex>();
    size_t capacity = 6;
    for (const auto* language : configuration.catalog)
        capacity += language->Styles.size() + language->categories.size();
    built->ids.reserve(capacity);
    for (const char* builtin : {"editor.default", "editor.selection", "editor.selection.additional", "editor.caret",
                                "editor.caret.additional", "editor.fold.margin"})
        built->ids.emplace_back(builtin);
    for (const auto* language : configuration.catalog) {
        for (const auto& style : language->Styles)
            built->ids.push_back(ConfigurationUtf8(style.id));
        for (const auto& category : language->categories)
            built->ids.push_back(category.id);
    }
    std::sort(built->ids.begin(), built->ids.end());
    built->ids.erase(std::unique(built->ids.begin(), built->ids.end()), built->ids.end());
    cache.version = configuration.version;
    ++cache.rebuildCount;
    cache.index = built;
    return built;
}
void Report(ThemeDefinition& theme, const std::filesystem::path& file, const ConfigurationXmlNode& node,
            const std::string& status, const std::wstring& message) {
    theme.diagnostics.push_back({file.wstring(), message, node.line, node.column, status});
}
void AppendThemeStyleValue(const ThemeDefinition& theme, const std::string& id, std::wstring& result) {
    result.clear();
    auto legacy = theme.legacy.find(id);
    if (legacy != theme.legacy.end()) result = legacy->second;
    auto found = theme.styles.find(id);
    if (found == theme.styles.end()) {
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 11> kFallbacks = {{
            {"escapesequence", "string"},
            {"formatspecifier", "string"},
            {"macro", "preprocessor"},
            {"taskmarker", "comment"},
            {"formattedstring", "string"},
            {"triplequotedfstring", "triplequotedstring"},
            {"rawstring", "string"},
            {"bytes", "string"},
            {"triplequotedbytes", "triplequotedstring"},
            {"templateliteral", "string"},
            {"functiondefinition", "function"},
        }};
        auto dot = id.find('.');
        if (dot != std::string::npos) {
            const std::string_view suffix(id.data() + dot + 1, id.size() - dot - 1);
            for (const auto& [from, to] : kFallbacks) {
                if (from == suffix) {
                    std::string fallbackId;
                    fallbackId.reserve(dot + 1 + to.size());
                    fallbackId.append(id, 0, dot + 1);
                    fallbackId.append(to);
                    found = theme.styles.find(fallbackId);
                    break;
                }
            }
        }
    }
    if (found == theme.styles.end()) return;
    const auto& patch = found->second;
    if (patch.foreground) {
        result += L"; fore:#";
        AppendHex(result, *patch.foreground);
    } else if (patch.clearForeground)
        result += L"; fore:inherit";
    if (patch.background) {
        result += L"; back:#";
        AppendHex(result, *patch.background);
    } else if (patch.clearBackground)
        result += L"; back:inherit";
    if (patch.font) {
        result += L"; font:";
        result += *patch.font;
    }
    if (patch.size) {
        result += L"; size:";
        AppendInt(result, *patch.size);
    }
    if (patch.decorations) {
        unsigned flags = *patch.decorations;
        result += L"; bold:";
        result += (flags & 1) ? L"1" : L"0";
        result += L"; italic:";
        result += (flags & 2) ? L"1" : L"0";
        result += L"; underline:";
        result += (flags & 4) ? L"1" : L"0";
    }
}
void HashBytes(uint64_t& hash, std::string_view bytes) noexcept {
    for (unsigned char ch : bytes) {
        hash ^= ch;
        hash *= 1099511628211ULL;
    }
}
std::shared_ptr<ThemeDefinition> DecodeTheme(const ConfigurationXmlNode& root, const std::filesystem::path& source) {
    auto result = std::make_shared<ThemeDefinition>();
    result->name = root.Attribute(L"name", source.stem().wstring());
    const auto known = KnownStylesFor(*CurrentConfiguration());
    if (root.name == L"theme") {
        if (const auto* version = FindAttribute(root, L"version"); !version || *version != L"1")
            throw std::runtime_error("Unsupported theme schema version");
        std::unordered_set<std::string> ids;
        ids.reserve(root.children.size());
        for (const auto& node : root.children) {
            if (node.name == L"style") {
                const auto* idAttr = FindAttribute(node, L"id");
                auto id = idAttr ? ConfigurationUtf8(*idAttr) : std::string{};
                if (!ids.insert(id).second) throw std::runtime_error("Duplicate theme style");
                if (!known->Contains(id)) {
                    Report(*result, source, node, "unsupported", L"Unknown semantic style: " + ConfigurationWide(id));
                    continue;
                }
                if (const auto* inherit = FindAttribute(node, L"inherit"); inherit && *inherit == L"true") continue;
                for (const auto& [key, value] : node.attributes)
                    if (key.starts_with(L"x-"))
                        Report(*result, source, node, "unsupported", L"Ignored optional style attribute: " + key);
                result->styles[id] = Patch(node);
                if (const auto* legacy = FindAttribute(node, L"legacy")) {
                    ValidateLegacyStyle(*legacy);
                    result->legacy[id] = *legacy;
                }
                Report(*result, source, node, "exact", ConfigurationWide(id));
            } else if (node.name == L"keywords") {
                const auto* langAttr = FindAttribute(node, L"language");
                auto id = langAttr ? ConfigurationUtf8(*langAttr) : std::string{};
                const auto& language = Language(id);
                const auto* slotAttr = FindAttribute(node, L"slot");
                unsigned slot = static_cast<unsigned>(
                    ConfigurationInteger(slotAttr ? std::wstring_view(*slotAttr) : std::wstring_view{}, 15));
                if (slot >= language.keywordCount || ((language.keywordAttr >> (4 * slot)) & KeywordAttr_NoLexer))
                    throw std::runtime_error("Unsupported keyword slot");
                auto key = std::make_pair(id, slot);
                if (result->keywords.contains(key)) throw std::runtime_error("Duplicate keyword override");
                const auto* modeAttr = FindAttribute(node, L"mode");
                const std::wstring_view mode = modeAttr ? std::wstring_view(*modeAttr) : std::wstring_view(L"append");
                if (mode != L"append" && mode != L"replace" && mode != L"inherit")
                    throw std::runtime_error("Invalid keyword merge mode");
                if (mode != L"inherit")
                    result->keywords[key] =
                        (mode == L"replace" ? "replace:" : "append:") + ConfigurationUtf8(node.text);
            } else if (node.name == L"extensions") {
                const auto* langAttr = FindAttribute(node, L"language");
                auto id = langAttr ? ConfigurationUtf8(*langAttr) : std::string{};
                if (Language(id).id == "global" || result->extensions.contains(id))
                    throw std::runtime_error("Duplicate/invalid extension language");
                if (node.text.size() > 2048 || node.text.find_first_of(L"<>|/\\:\r\n") != std::wstring::npos)
                    throw std::runtime_error("Invalid filename extensions");
                result->extensions[id] = node.text;
            } else if (node.name == L"diagnostic") {
                const auto* statusAttr = FindAttribute(node, L"status");
                auto status = statusAttr ? ConfigurationUtf8(*statusAttr) : std::string{};
                if (status != "approximate" && status != "fallback" && status != "unsupported")
                    throw std::runtime_error("Invalid persisted diagnostic status");
                const auto* lineAttr = FindAttribute(node, L"line");
                const auto* columnAttr = FindAttribute(node, L"column");
                result->diagnostics.push_back({node.Attribute(L"source"), node.text,
                                               static_cast<unsigned>(ConfigurationInteger(
                                                   lineAttr ? std::wstring_view(*lineAttr) : L"0", UINT32_MAX)),
                                               static_cast<unsigned>(ConfigurationInteger(
                                                   columnAttr ? std::wstring_view(*columnAttr) : L"0", UINT32_MAX)),
                                               status});
            } else if (node.name.starts_with(L"x-"))
                Report(*result, source, node, "unsupported", L"Ignored optional extension: " + node.name);
            else
                throw std::runtime_error("Unknown required theme element");
        }
    } else
        throw std::runtime_error("Expected a MultiPad4 theme document");
    result->version = 14695981039346656037ULL;
    std::wstring styledValue;
    std::string utf8Buffer;
    for (const auto& [id, patch] : result->styles) {
        (void)patch;
        HashBytes(result->version, id);
        AppendThemeStyleValue(*result, id, styledValue);
        if (!styledValue.empty()) {
            utf8Buffer = ConfigurationUtf8(styledValue);
            HashBytes(result->version, utf8Buffer);
        }
    }
    for (const auto& [key, value] : result->keywords) {
        HashBytes(result->version, key.first);
        char slotBuf[16];
        const auto [ptr, ec] = std::to_chars(slotBuf, slotBuf + sizeof(slotBuf), key.second);
        (void)ec;
        HashBytes(result->version, std::string_view(slotBuf, static_cast<size_t>(ptr - slotBuf)));
        HashBytes(result->version, value);
    }
    for (const auto& [id, value] : result->extensions) {
        HashBytes(result->version, id);
        if (!value.empty()) {
            utf8Buffer = ConfigurationUtf8(value);
            HashBytes(result->version, utf8Buffer);
        }
    }
    return result;
}
std::string Escape(const std::wstring& value) {
    auto text = ConfigurationUtf8(value);
    std::string result;
    for (char ch : text)
        switch (ch) {
        case '&':
            result += "&amp;";
            break;
        case '<':
            result += "&lt;";
            break;
        case '>':
            result += "&gt;";
            break;
        case '"':
            result += "&quot;";
            break;
        case '\r':
            result += "&#13;";
            break;
        case '\n':
            result += "&#10;";
            break;
        default:
            result += ch;
        }
    return result;
}
} // namespace
std::shared_ptr<const ThemeDefinition> LoadTheme(const std::filesystem::path& file) {
    auto xml = ReadConfigurationXml(file);
    try {
        return DecodeTheme(xml, file);
    } catch (const ConfigurationValidationError& error) {
        throw std::runtime_error(ConfigurationUtf8(file.wstring()) + ":" + std::to_string(error.line) + ":" +
                                 std::to_string(error.column) + ": " + error.what());
    } catch (const std::exception& error) {
        throw std::runtime_error(ConfigurationUtf8(file.wstring()) + ":" + std::to_string(xml.line) + ":" +
                                 std::to_string(xml.column) + ": " + error.what());
    }
}
std::shared_ptr<const ThemeDefinition> DefaultTheme(bool dark) {
    static std::shared_ptr<const ThemeDefinition> light, darkTheme;
    auto& cached = dark ? darkTheme : light;
    if (cached) return cached;
    auto source = ConfigurationDirectory() / L"themes" / (dark ? L"dark.xml" : L"light.xml");
    try {
        cached = LoadTheme(source);
    } catch (const std::exception& error) {
        RecordConfigurationDiagnostic(source, error);
        cached = DecodeTheme(ParseConfigurationXml(EmbeddedConfiguration(dark ? 5522 : 5521), L"embedded:theme"),
                             L"embedded:theme");
    }
    return cached;
}
void InvalidateThemeKnownStyles() {
    auto& cache = StyleCache();
    std::lock_guard lock(cache.mutex);
    cache.index.reset();
    cache.version = 0;
}
#ifdef MULTIPAD4_TESTING
ThemeKnownStyleCacheState CurrentThemeKnownStyleCacheState() {
    auto& cache = StyleCache();
    std::lock_guard lock(cache.mutex);
    return {cache.version, cache.rebuildCount, cache.index ? cache.index->ids.size() : 0, bool(cache.index)};
}
#endif
std::wstring ThemeStyleValue(const ThemeDefinition& theme, const std::string& id) {
    std::wstring result;
    AppendThemeStyleValue(theme, id, result);
    return result;
}
std::shared_ptr<const ConfigurationSnapshot>
ConfigurationWithTheme(const std::shared_ptr<const ConfigurationSnapshot>& base, const ThemeDefinition& theme) {
    auto result = std::make_shared<ConfigurationSnapshot>(*base);
    result->themeVersion = theme.version;
    for (auto& [command, words] : result->dialectWords) {
        auto& pointers = result->dialectPointers[command];
        for (size_t i = 0; i < 4; ++i) {
            const auto& value = words[i];
            pointers[i] = value ? value->c_str() : nullptr;
        }
    }
    for (size_t i = 0; i < 90; ++i) {
        auto original = base->languages[i];
        std::shared_ptr<LanguageDefinition> changed;
        auto first = theme.keywords.lower_bound({original->id, 0});
#ifdef MULTIPAD4_THEME_ENUM_TEST
#include "../tests/hooks/ThemeConfiguration.cpp.01.inc"
#endif
        for (auto it = first; it != theme.keywords.end(); ++it) {
#ifdef MULTIPAD4_THEME_ENUM_TEST
#include "../tests/hooks/ThemeConfiguration.cpp.02.inc"
#else
            if (it->first.first != original->id) break;
#endif
            const auto& [key, words] = *it;
            if (key.first != original->id) continue;
            if (!changed) changed = std::make_shared<LanguageDefinition>(*original);
            auto slot = key.second;
            auto body = words.substr(words.find(':') + 1);
            if (words.starts_with("replace:"))
                changed->keywords[slot] = body;
            else
                changed->keywords[slot] = changed->keywords[slot].value_or("") + " " + body;
            // Modified keyword order must never retain the upstream PreSorted flag.
            changed->keywordAttr &= ~(uint64_t(KeywordAttr_PreSorted) << (4 * slot));
            for (unsigned char ch : std::to_string(slot) + ":" + std::to_string(words.size()) + ":" + words) {
                changed->rulesVersion ^= ch;
                changed->rulesVersion *= 1099511628211ULL;
            }
        }
        if (changed) {
            changed->Seal();
            result->languages[i] = changed;
            result->catalog[i] = changed.get();
            result->rulesVersion ^= changed->rulesVersion;
        }
    }
    return result;
}
void SaveNativeTheme(const ThemeDefinition& theme, const std::filesystem::path& file) {
    std::ostringstream out;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<theme version=\"1\" name=\"" << Escape(theme.name) << "\">\n";
    std::set<std::string> ids;
    for (const auto& [id, patch] : theme.styles)
        ids.insert(id);
    for (const auto& [id, value] : theme.legacy)
        ids.insert(id);
    for (const auto& id : ids) {
        out << "  <style id=\"" << id << "\"";
        auto legacy = theme.legacy.find(id);
        if (legacy != theme.legacy.end()) out << " legacy=\"" << Escape(legacy->second) << '"';
        auto found = theme.styles.find(id);
        if (found != theme.styles.end()) {
            const auto& p = found->second;
            if (p.foreground) out << " fg=\"" << ConfigurationUtf8(Hex(*p.foreground)) << '"';
            if (p.background) out << " bg=\"" << ConfigurationUtf8(Hex(*p.background)) << '"';
            if (p.font) out << " font=\"" << Escape(*p.font) << '"';
            if (p.size && *p.size) out << " size=\"" << *p.size << '"';
            if (p.decorations) out << " decorations=\"" << *p.decorations << '"';
            std::string clear;
            if (p.clearForeground) clear = "fg";
            if (p.clearBackground) clear += (clear.empty() ? "" : ",") + std::string("bg");
            if (p.size && !*p.size) clear += (clear.empty() ? "" : ",") + std::string("size");
            if (!clear.empty()) out << " clear=\"" << clear << '"';
        }
        out << "/>\n";
    }
    for (const auto& [id, value] : theme.extensions)
        out << "  <extensions language=\"" << id << "\">" << Escape(value) << "</extensions>\n";
    for (const auto& [key, words] : theme.keywords)
        out << "  <keywords language=\"" << key.first << "\" slot=\"" << key.second << "\" mode=\""
            << (words.starts_with("replace:") ? "replace" : "append") << "\">"
            << Escape(ConfigurationWide(words.substr(words.find(':') + 1))) << "</keywords>\n";
    for (const auto& diagnostic : theme.diagnostics)
        if (diagnostic.status != "exact")
            out << "  <diagnostic status=\"" << diagnostic.status << "\" source=\""
                << Escape(std::filesystem::path(diagnostic.source).filename().wstring()) << "\" line=\""
                << diagnostic.line << "\" column=\"" << diagnostic.column << "\">" << Escape(diagnostic.message)
                << "</diagnostic>\n";
    out << "</theme>\n";
    auto data = out.str();
    if (data.size() > 8 * 1024 * 1024) throw std::runtime_error("Saved theme exceeds the 8 MiB configuration limit");
    if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path());
    auto temporary = file;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId());
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.write(data.data(), static_cast<std::streamsize>(data.size()));
        output.close();
        if (!output) throw std::runtime_error("Cannot save theme");
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace saved theme");
}
