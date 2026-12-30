#include "ConfigurationXml.h"
#include <windows.h>
#include <objbase.h>
#include <xmllite.h>
#include <shlwapi.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <cmath>
namespace
{
template <class T> struct Release
{
    void operator()(T* value) const
    {
        if (value)
        {
            value->Release();
        }
    }
};
constexpr std::wstring_view TrimLegacyView(std::wstring_view text) noexcept
{
    const auto begin = text.find_first_not_of(L" \t\r\n");
    if (begin == std::wstring_view::npos)
    {
        return {};
    }
    return text.substr(begin, text.find_last_not_of(L" \t\r\n") - begin + 1);
}
constexpr bool IsHexDigit(wchar_t ch) noexcept
{
    return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F');
}
constexpr uint32_t HexValue(wchar_t ch) noexcept
{
    if (ch >= L'0' && ch <= L'9')
    {
        return static_cast<uint32_t>(ch - L'0');
    }
    if (ch >= L'a' && ch <= L'f')
    {
        return static_cast<uint32_t>(ch - L'a' + 10);
    }
    return static_cast<uint32_t>(ch - L'A' + 10);
}
void ParseLegacyStyleImpl(std::wstring_view value, ParsedStyle* out)
{
    if (value.size() > 8192)
    {
        throw std::runtime_error("Style definition too large");
    }
    static constexpr std::array<std::wstring_view, 9> kFlags = {
        L"bold", L"italic", L"underline", L"strike", L"strikeout", L"overline", L"eolfilled", L"notbold", L"notitalic",
    };
    std::wstring_view rest = value;
    while (!rest.empty())
    {
        const auto semi = rest.find(L';');
        const auto item = TrimLegacyView(semi == std::wstring_view::npos ? rest : rest.substr(0, semi));
        rest = semi == std::wstring_view::npos ? std::wstring_view{} : rest.substr(semi + 1);
        if (item.empty() || item.front() == L'#')
        {
            continue;
        }
        const auto colon = item.find(L':');
        const auto key = TrimLegacyView(item.substr(0, colon));
        const auto text =
            colon == std::wstring_view::npos ? std::wstring_view{} : TrimLegacyView(item.substr(colon + 1));
        if (key == L"fore" || key == L"back")
        {
            const bool isFore = (key == L"fore");
            if (text == L"inherit")
            {
                if (out)
                {
                    out->empty = false;
                    if (isFore)
                    {
                        out->foreground.reset();
                        out->clearForeground = true;
                    }
                    else
                    {
                        out->background.reset();
                        out->clearBackground = true;
                    }
                }
                continue;
            }
            if (text.size() != 7 || text.front() != L'#' || !std::all_of(text.begin() + 1, text.end(), IsHexDigit))
            {
                throw std::runtime_error("Invalid legacy style color");
            }
            if (out)
            {
                uint32_t color = 0;
                for (size_t i = 1; i < 7; ++i)
                {
                    color = (color << 4) | HexValue(text[i]);
                }
                out->empty = false;
                if (isFore)
                {
                    out->foreground = color;
                    out->clearForeground = false;
                }
                else
                {
                    out->background = color;
                    out->clearBackground = false;
                }
            }
        }
        else if (key == L"size" || key == L"alpha" || key == L"outline" || key == L"weight" || key == L"charset")
        {
            if (text.empty())
            {
                throw std::runtime_error("Invalid legacy style numeric value");
            }
            std::wstring overflowCopy;
            wchar_t stackBuffer[64];
            const wchar_t* numericText = nullptr;
            if (text.size() < std::size(stackBuffer))
            {
                std::copy_n(text.data(), text.size(), stackBuffer);
                stackBuffer[text.size()] = L'\0';
                numericText = stackBuffer;
            }
            else
            {
                overflowCopy.assign(text);
                numericText = overflowCopy.c_str();
            }
            wchar_t* end = nullptr;
            const double number = wcstod(numericText, &end);
            if (*end || !std::isfinite(number) || number < -512 || number > 65535)
            {
                throw std::runtime_error("Invalid legacy style numeric value");
            }
            if (out)
            {
                out->empty = false;
                if (key == L"size")
                {
                    out->size = number;
                    out->sizeRelative = text.front() == L'+' || text.front() == L'-';
                    out->sizeZero = number == 0.0;
                }
                else if (key == L"alpha")
                {
                    out->alpha = static_cast<unsigned>(wcstoul(numericText, nullptr, 10));
                }
                else if (key == L"outline")
                {
                    out->outline = static_cast<unsigned>(wcstoul(numericText, nullptr, 10));
                }
                else if (key == L"weight")
                {
                    out->weight = static_cast<int>(wcstol(numericText, nullptr, 10));
                    out->bold.reset();
                }
                else
                {
                    out->charset = static_cast<int>(wcstol(numericText, nullptr, 10));
                }
            }
        }
        else if (key == L"font")
        {
            if (text.size() > 128)
            {
                throw std::runtime_error("Invalid legacy style font");
            }
            if (out)
            {
                if (text == L"$(Code)")
                {
                    out->fontRef = ParsedStyle::FontRef::Code;
                    out->font.reset();
                    out->empty = false;
                }
                else if (text == L"$(Text)")
                {
                    out->fontRef = ParsedStyle::FontRef::Text;
                    out->font.reset();
                    out->empty = false;
                }
                else if (text.empty())
                {
                    out->fontRef = ParsedStyle::FontRef::Inherit;
                    out->font.reset();
                    out->empty = false;
                }
                else if (text.find(L"$(") == std::wstring_view::npos)
                {
                    out->fontRef = ParsedStyle::FontRef::Literal;
                    out->font.emplace(text);
                    out->empty = false;
                }
            }
        }
        else if (key == L"case")
        {
            if (out)
            {
                out->textCase = text == L"u" ? 1 : text == L"l" ? 2 : 0;
                out->empty = false;
            }
        }
        else if (std::find(kFlags.begin(), kFlags.end(), key) != kFlags.end())
        {
            if (out)
            {
                if (key == L"bold")
                {
                    out->bold = (text != L"0");
                    out->weight.reset();
                    out->empty = false;
                }
                else if (key == L"italic")
                {
                    out->italic = (text != L"0");
                    out->empty = false;
                }
                else if (key == L"underline")
                {
                    out->underline = (text != L"0");
                    out->empty = false;
                }
                else if (key == L"strikeout")
                {
                    out->strikeout = true;
                    out->empty = false;
                }
                else if (key == L"overline")
                {
                    out->overline = true;
                    out->empty = false;
                }
                else if (key == L"eolfilled")
                {
                    out->eolfilled = true;
                    out->empty = false;
                }
            }
        }
        else if (!key.starts_with(L"x-"))
        {
            throw std::runtime_error("Unknown legacy style property");
        }
    }
}
} // namespace
std::string ConfigurationUtf8(const std::wstring& value)
{
    if (value.empty())
    {
        return {};
    }
    int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr,
                                   0, nullptr, nullptr);
    if (!size)
    {
        throw std::runtime_error("Invalid UTF-16");
    }
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(),
                        size, nullptr, nullptr);
    return result;
}
std::wstring ConfigurationWide(const std::string& value)
{
    if (value.empty())
    {
        return {};
    }
    int size =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (!size)
    {
        throw std::runtime_error("Invalid UTF-8");
    }
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(),
                        size);
    return result;
}
uint64_t ConfigurationInteger(std::wstring_view value, uint64_t maximum)
{
    if (!value.empty())
    {
        uint64_t number = 0;
        bool valid = true;
        for (wchar_t ch : value)
        {
            if (ch < L'0' || ch > L'9')
            {
                valid = false;
                break;
            }
            const uint64_t digit = static_cast<uint64_t>(ch - L'0');
            if (digit > maximum || number > (maximum - digit) / 10)
            {
                valid = false;
                break;
            }
            number = number * 10 + digit;
        }
        if (valid)
        {
            return number;
        }
    }
    auto text = ConfigurationUtf8(std::wstring(value));
    throw std::runtime_error("Invalid integer: " + text);
}
void ValidateLegacyStyle(std::wstring_view value)
{
    ParseLegacyStyleImpl(value, nullptr);
}
ParsedStyle ParseLegacyStyle(std::wstring_view value)
{
    ParsedStyle parsed;
    ParseLegacyStyleImpl(value, &parsed);
    return parsed;
}
std::wstring ConfigurationXmlNode::Attribute(const wchar_t* key, const std::wstring& fallback) const
{
    auto found = attributes.find(key);
    return found == attributes.end() ? fallback : found->second;
}
const ConfigurationXmlNode& ConfigurationXmlNode::Child(const wchar_t* key) const
{
    const ConfigurationXmlNode* result = nullptr;
    for (const auto& child : children)
    {
        if (child.name == key)
        {
            if (result)
            {
                throw std::runtime_error("Duplicate element");
            }
            result = &child;
        }
    }
    if (!result)
    {
        throw std::runtime_error("Missing element: " + ConfigurationUtf8(key));
    }
    return *result;
}
static ConfigurationXmlNode ParseConfigurationXmlImpl(const std::string& bytes, const std::filesystem::path& source,
                                                      bool rootOnly)
{
    if (bytes.empty() || bytes.size() > 8 * 1024 * 1024)
    {
        throw std::runtime_error("XML size must be 1..8 MiB");
    }
    std::unique_ptr<IStream, Release<IStream>> stream(
        SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<UINT>(bytes.size())));
    IXmlReader* raw = nullptr;
    if (!stream || FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&raw), nullptr)))
    {
        throw std::runtime_error("Cannot create XmlLite reader");
    }
    std::unique_ptr<IXmlReader, Release<IXmlReader>> reader(raw);
    if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_XmlResolver, 0)) || FAILED(reader->SetInput(stream.get())))
    {
        throw std::runtime_error("Cannot secure XML input");
    }
    ConfigurationXmlNode document;
    std::vector<ConfigurationXmlNode*> stack{&document};
    XmlNodeType type{};
    HRESULT status;
    unsigned nodes = 0;
    try
    {
        while ((status = reader->Read(&type)) == S_OK)
        {
            const wchar_t* value = nullptr;
            UINT length = 0;
            if (type == XmlNodeType_Element)
            {
                if (++nodes > 100000 || stack.size() > 32)
                {
                    throw std::runtime_error("XML structure limit exceeded");
                }
                reader->GetLocalName(&value, &length);
                ConfigurationXmlNode node;
                node.name.assign(value, length);
                reader->GetLineNumber(&node.line);
                reader->GetLinePosition(&node.column);
                if (reader->MoveToFirstAttribute() == S_OK)
                {
                    do
                    {
                        reader->GetLocalName(&value, &length);
                        std::wstring key(value, length);
                        reader->GetValue(&value, &length);
                        if (node.attributes.size() >= 64 ||
                            !node.attributes.try_emplace(std::move(key), value, length).second)
                        {
                            throw std::runtime_error("Duplicate or excessive XML attributes");
                        }
                    } while (reader->MoveToNextAttribute() == S_OK);
                }
                reader->MoveToElement();
                if (rootOnly)
                {
                    return node;
                }
                stack.back()->children.push_back(std::move(node));
                if (!reader->IsEmptyElement())
                {
                    stack.push_back(&stack.back()->children.back());
                }
            }
            else if (type == XmlNodeType_EndElement)
            {
                if (stack.size() < 2)
                {
                    throw std::runtime_error("Invalid XML nesting");
                }
                stack.pop_back();
            }
            else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)
            {
                reader->GetValue(&value, &length);
                if (stack.back()->text.size() + length > 2 * 1024 * 1024)
                {
                    throw std::runtime_error("XML text limit exceeded");
                }
                stack.back()->text.append(value, length);
            }
            else if (type == XmlNodeType_DocumentType)
            {
                throw std::runtime_error("DTD and entities are prohibited");
            }
        }
        if (FAILED(status) || stack.size() != 1 || document.children.size() != 1)
        {
            throw std::runtime_error("Malformed XML");
        }
    }
    catch (const std::exception& error)
    {
        UINT line = 0, column = 0;
        reader->GetLineNumber(&line);
        reader->GetLinePosition(&column);
        throw std::runtime_error(ConfigurationUtf8(source.wstring()) + ":" + std::to_string(line) + ":" +
                                 std::to_string(column) + ": " + error.what());
    }
    return std::move(document.children.front());
}
ConfigurationXmlNode ParseConfigurationXml(const std::string& bytes, const std::filesystem::path& source)
{
    return ParseConfigurationXmlImpl(bytes, source, false);
}
std::string ReadConfigurationBytes(const std::filesystem::path& source)
{
    std::ifstream input(source, std::ios::binary | std::ios::ate);
    if (!input)
    {
        throw std::runtime_error("Cannot read " + ConfigurationUtf8(source.wstring()));
    }
    auto length = input.tellg();
    if (length <= 0 || length > 8 * 1024 * 1024)
    {
        throw std::runtime_error("Invalid XML file size");
    }
    std::string data(static_cast<size_t>(length), '\0');
    input.seekg(0);
    if (!input.read(data.data(), length))
    {
        throw std::runtime_error("Cannot read XML file");
    }
    return data;
}
static ConfigurationXmlNode ReadConfigurationXmlImpl(const std::filesystem::path& source, bool rootOnly)
{
    return ParseConfigurationXmlImpl(ReadConfigurationBytes(source), source, rootOnly);
}
ConfigurationXmlNode ReadConfigurationXml(const std::filesystem::path& source)
{
    return ReadConfigurationXmlImpl(source, false);
}
ConfigurationXmlNode ReadConfigurationXmlRoot(const std::filesystem::path& source)
{
    return ReadConfigurationXmlImpl(source, true);
}
std::string_view EmbeddedConfigurationView(unsigned id)
{
    auto module = GetModuleHandleW(nullptr);
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource)
    {
        throw std::runtime_error("Missing embedded XML resource");
    }
    auto data = LoadResource(module, resource);
    auto bytes = static_cast<const char*>(LockResource(data));
    return std::string_view(bytes, SizeofResource(module, resource));
}
std::string EmbeddedConfiguration(unsigned id)
{
    return std::string(EmbeddedConfigurationView(id));
}
