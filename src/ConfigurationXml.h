#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <stdexcept>
struct ParsedStyle
{
    enum class FontRef : uint8_t
    {
        None,
        Literal,
        Inherit,
        Code,
        Text
    };
    std::optional<uint32_t> foreground, background;
    std::optional<std::wstring> font;
    std::optional<double> size;
    std::optional<bool> bold, italic, underline;
    std::optional<int> charset, textCase, weight;
    std::optional<unsigned> alpha, outline;
    FontRef fontRef = FontRef::None;
    bool clearForeground = false, clearBackground = false;
    bool sizeRelative = false, sizeZero = false;
    bool strikeout = false, overline = false, eolfilled = false;
    bool empty = true;

    void MergeFrom(const ParsedStyle& overlay)
    {
        if (overlay.empty)
        {
            return;
        }
        empty = false;
        if (overlay.foreground)
        {
            foreground = *overlay.foreground;
            clearForeground = false;
        }
        else if (overlay.clearForeground)
        {
            foreground.reset();
            clearForeground = true;
        }
        if (overlay.background)
        {
            background = *overlay.background;
            clearBackground = false;
        }
        else if (overlay.clearBackground)
        {
            background.reset();
            clearBackground = true;
        }
        if (overlay.fontRef != FontRef::None)
        {
            fontRef = overlay.fontRef;
            if (fontRef == FontRef::Literal)
            {
                font = overlay.font;
            }
            else
            {
                font.reset();
            }
        }
        if (overlay.size)
        {
            size = *overlay.size;
            sizeRelative = overlay.sizeRelative;
            sizeZero = overlay.sizeZero;
        }
        if (overlay.bold)
        {
            bold = *overlay.bold;
            weight.reset();
        }
        if (overlay.italic)
        {
            italic = *overlay.italic;
        }
        if (overlay.underline)
        {
            underline = *overlay.underline;
        }
        if (overlay.strikeout)
        {
            strikeout = true;
        }
        if (overlay.overline)
        {
            overline = true;
        }
        if (overlay.eolfilled)
        {
            eolfilled = true;
        }
        if (overlay.charset)
        {
            charset = *overlay.charset;
        }
        if (overlay.textCase)
        {
            textCase = *overlay.textCase;
        }
        if (overlay.weight)
        {
            weight = *overlay.weight;
            bold.reset();
        }
        if (overlay.alpha)
        {
            alpha = *overlay.alpha;
        }
        if (overlay.outline)
        {
            outline = *overlay.outline;
        }
    }
};
struct ConfigurationValidationError : std::runtime_error
{
    unsigned line, column;
    ConfigurationValidationError(unsigned row, unsigned col, const std::string& reason)
        : std::runtime_error(reason), line(row), column(col)
    {
    }
};
struct ConfigurationXmlNode
{
    std::wstring name, text;
    std::map<std::wstring, std::wstring, std::less<>> attributes;
    std::vector<ConfigurationXmlNode> children;
    unsigned line = 0, column = 0;
    std::wstring Attribute(const wchar_t* key, const std::wstring& fallback = {}) const;
    const ConfigurationXmlNode& Child(const wchar_t* key) const;
};
ConfigurationXmlNode ParseConfigurationXml(const std::string& bytes, const std::filesystem::path& source);
ConfigurationXmlNode ReadConfigurationXml(const std::filesystem::path& source);
// Root metadata only; callers must fully validate before publishing configuration.
ConfigurationXmlNode ReadConfigurationXmlRoot(const std::filesystem::path& source);
std::string ReadConfigurationBytes(const std::filesystem::path& source);
std::string EmbeddedConfiguration(unsigned resource);
std::string_view EmbeddedConfigurationView(unsigned resource);
std::string ConfigurationUtf8(const std::wstring& value);
std::wstring ConfigurationWide(const std::string& value);
uint64_t ConfigurationInteger(std::wstring_view value, uint64_t maximum = UINT64_MAX);
void ValidateLegacyStyle(std::wstring_view value);
ParsedStyle ParseLegacyStyle(std::wstring_view value);
