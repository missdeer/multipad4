#pragma once
#include "../../3rdparty/nlohmann-json/json.hpp"
#include "../../src/SimdText.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <concepts>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lsp
{
using Json = nlohmann::json;
constexpr size_t MaxMessage = 32 * 1024 * 1024;
enum class PositionEncoding
{
    Utf8,
    Utf16,
    Utf32
};
// LSP defaults to UTF-16 code units, with optional UTF-8 or UTF-32 negotiation.
inline size_t Units(std::string_view text, PositionEncoding encoding = PositionEncoding::Utf16)
{
    if (encoding == PositionEncoding::Utf8)
    {
        return text.size();
    }
    size_t result = 0;
    if (encoding == PositionEncoding::Utf32)
    {
        for (unsigned char c : text)
        {
            if ((c & 0xc0) != 0x80)
            {
                ++result;
            }
        }
        return result;
    }
    for (unsigned char c : text)
    {
        if ((c & 0xc0) != 0x80)
        {
            result += c >= 0xf0 ? 2 : 1;
        }
    }
    return result;
}
inline Json Position(std::string_view text, size_t byte, PositionEncoding encoding = PositionEncoding::Utf16)
{
    byte = (std::min)(byte, text.size());
    size_t line = 0, start = 0;
    for (size_t i = 0; i < byte; ++i)
    {
        if (text[i] == '\r')
        {
            ++line;
            if (i + 1 < byte && text[i + 1] == '\n')
            {
                ++i;
            }
            start = i + 1;
        }
        else if (text[i] == '\n')
        {
            ++line;
            start = i + 1;
        }
    }
    return {{"line", line}, {"character", Units(text.substr(start, byte - start), encoding)}};
}
inline size_t Offset(std::string_view text, const Json& position, PositionEncoding encoding = PositionEncoding::Utf16)
{
    if (!position.at("line").is_number_integer() || !position.at("character").is_number_integer())
    {
        throw std::runtime_error("Non-integer LSP position");
    }
    const auto line = position.at("line").get<int64_t>(), column = position.at("character").get<int64_t>();
    if (line < 0 || column < 0 || line > INT_MAX || column > INT_MAX)
    {
        throw std::runtime_error("Negative LSP position");
    }
    size_t byte = 0;
    for (int i = 0; i < line; ++i)
    {
        while (byte < text.size() && text[byte] != '\n' && text[byte] != '\r')
        {
            ++byte;
        }
        if (byte == text.size())
        {
            throw std::runtime_error("LSP line out of range");
        }
        if (text[byte++] == '\r' && byte < text.size() && text[byte] == '\n')
        {
            ++byte;
        }
    }
    if (encoding == PositionEncoding::Utf8)
    {
        size_t lineEnd = byte;
        while (lineEnd < text.size() && text[lineEnd] != '\r' && text[lineEnd] != '\n')
        {
            ++lineEnd;
        }
        if (static_cast<size_t>(column) > lineEnd - byte)
        {
            throw std::runtime_error("LSP column out of range");
        }
        byte += static_cast<size_t>(column);
        if (byte < lineEnd && (static_cast<unsigned char>(text[byte]) & 0xc0) == 0x80)
        {
            throw std::runtime_error("LSP column out of range");
        }
        return byte;
    }
    int units = 0;
    while (units < column && byte < text.size() && text[byte] != '\r' && text[byte] != '\n')
    {
        const auto c = static_cast<unsigned char>(text[byte]);
        units += encoding == PositionEncoding::Utf32 ? 1 : (c >= 0xf0 ? 2 : 1);
        ++byte;
        while (byte < text.size() && (static_cast<unsigned char>(text[byte]) & 0xc0) == 0x80)
        {
            ++byte;
        }
    }
    if (units != column)
    {
        throw std::runtime_error("LSP column out of range");
    }
    return byte;
}
inline Json Change(std::string_view before, std::string_view after, PositionEncoding encoding = PositionEncoding::Utf16)
{
    size_t start = 0, oldEnd = before.size(), newEnd = after.size();
    while (start < oldEnd && start < newEnd && before[start] == after[start])
    {
        ++start;
    }
    // Keep UTF-8 characters and CRLF pairs whole at both ends of the edit.
    auto inside = [](std::string_view text, size_t byte)
    {
        return byte < text.size() && ((static_cast<unsigned char>(text[byte]) & 0xc0) == 0x80 ||
                                      (byte && text[byte] == '\n' && text[byte - 1] == '\r'));
    };
    while (start && (inside(before, start) || inside(after, start)))
    {
        --start;
    }
    while (oldEnd > start && newEnd > start && before[oldEnd - 1] == after[newEnd - 1])
    {
        --oldEnd;
        --newEnd;
    }
    while (inside(before, oldEnd) || inside(after, newEnd))
    {
        ++oldEnd;
        ++newEnd;
    }
    return {{"range", {{"start", Position(before, start, encoding)}, {"end", Position(before, oldEnd, encoding)}}},
            {"text", after.substr(start, newEnd - start)}};
}
struct InvalidMessage : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

// Match dump()'s compact UTF-8 strings without constructing the body on the UI thread.
inline size_t JsonStringBytes(std::string_view text)
{
    if (text.size() > MaxMessage)
    {
        throw InvalidMessage("LSP message too large");
    }
    size_t bytes = text.size() + 2;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 0x80)
        {
            simd::DecodedUtf8Char decoded;
            if (!simd::DecodeUtf8Char(text.substr(i), decoded))
            {
                throw InvalidMessage("Invalid UTF-8 in LSP message");
            }
            i += decoded.byteCount - 1;
        }
        else if (c == '"' || c == '\\')
        {
            ++bytes;
        }
        else if (c < 0x20)
        {
            bytes += c == '\b' || c == '\t' || c == '\n' || c == '\f' || c == '\r' ? 1 : 5;
        }
    }
    return bytes;
}

inline size_t EstimateJsonBytes(const Json& value)
{
    size_t total = 0;
    std::vector<const Json*> stack;
    stack.push_back(&value);
    while (!stack.empty())
    {
        const Json* node = stack.back();
        stack.pop_back();
        if (node->is_string())
        {
            total += JsonStringBytes(node->get_ref<const std::string&>());
        }
        else if (node->is_object())
        {
            // Count one separator per item, omitting the final comma for nonempty containers.
            total += node->empty() ? 2 : 1;
            for (auto it = node->begin(); it != node->end(); ++it)
            {
                total += JsonStringBytes(it.key()) + 2;
                stack.push_back(&it.value());
            }
        }
        else if (node->is_array())
        {
            total += node->empty() ? 2 : 1;
            for (const auto& item : *node)
            {
                total += 1;
                stack.push_back(&item);
            }
        }
        else if (node->is_binary() || node->is_discarded())
        {
            throw InvalidMessage("Invalid JSON value in LSP message");
        }
        else if (node->is_number_integer())
        {
            char digits[21];
            const auto result =
                node->is_number_unsigned()
                    ? std::to_chars(digits, digits + sizeof(digits), node->get<Json::number_unsigned_t>())
                    : std::to_chars(digits, digits + sizeof(digits), node->get<Json::number_integer_t>());
            total += static_cast<size_t>(result.ptr - digits);
        }
        else if (node->is_number_float())
        {
            total += node->dump().size();
        }
        else
        {
            total += *node == false ? 5 : 4;
        }
        if (total > MaxMessage)
        {
            throw InvalidMessage("LSP message too large");
        }
    }
    return total;
}
inline std::wstring Quote(std::wstring_view arg)
{
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(slashes * (c == L'"' ? 2 : 1), L'\\');
        if (c == L'"')
        {
            result += L'\\';
        }
        slashes = 0;
        result += c;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
inline std::string Frame(const Json& value)
{
    const auto body = value.dump();
    if (body.size() > MaxMessage)
    {
        throw std::runtime_error("LSP message too large");
    }
    char header[48] = "Content-Length: ";
    constexpr size_t prefixLen = 16;
    auto [ptr, ec] = std::to_chars(header + prefixLen, header + sizeof(header) - 4, body.size());
    if (ec != std::errc{})
    {
        throw std::runtime_error("Cannot format LSP length");
    }
    ptr[0] = '\r';
    ptr[1] = '\n';
    ptr[2] = '\r';
    ptr[3] = '\n';
    const auto headerLen = static_cast<size_t>((ptr + 4) - header);
    std::string framed;
    framed.reserve(headerLen + body.size());
    framed.append(header, headerLen);
    framed.append(body);
    return framed;
}
class Decoder
{
    static constexpr size_t MaxHeader = 8192;
    static constexpr size_t CompactThreshold = 65536;
    static constexpr size_t MaxRetainedBuffer = 2 * 1024 * 1024;

    std::string buffer;
    size_t cursor = 0;
    size_t headerScanned = 0;
    size_t bodyLength = 0;
    bool hasHeader = false;

    static bool IsContentLengthName(std::string_view name) noexcept
    {
        constexpr std::string_view target = "content-length";
        if (name.size() != target.size())
        {
            return false;
        }
        for (size_t i = 0; i < target.size(); ++i)
        {
            auto c = static_cast<unsigned char>(name[i]);
            if (c >= 'A' && c <= 'Z')
            {
                c += 'a' - 'A';
            }
            if (c != static_cast<unsigned char>(target[i]))
            {
                return false;
            }
        }
        return true;
    }

    static size_t ParseContentLength(std::string_view headerBlock)
    {
        size_t length = 0;
        bool found = false;
        for (size_t start = 0; start < headerBlock.size();)
        {
            const auto next = headerBlock.find("\r\n", start);
            const auto lineEnd = next == std::string_view::npos ? headerBlock.size() : next;
            const auto header = headerBlock.substr(start, lineEnd - start);
            const auto colon = header.find(':');
            if (colon == std::string_view::npos)
            {
                throw std::runtime_error("Malformed LSP header");
            }
            if (IsContentLengthName(header.substr(0, colon)))
            {
                if (found)
                {
                    throw std::runtime_error("Duplicate LSP length");
                }
                auto value = header.substr(colon + 1);
                while (!value.empty() && value.front() == ' ')
                {
                    value.remove_prefix(1);
                }
                auto [ptr, error] = std::from_chars(value.data(), value.data() + value.size(), length);
                if (error != std::errc{} || ptr != value.data() + value.size() || length > MaxMessage || !length)
                {
                    throw std::runtime_error("Invalid LSP length");
                }
                found = true;
            }
            if (next == std::string_view::npos)
            {
                break;
            }
            start = next + 2;
        }
        if (!found)
        {
            throw std::runtime_error("Missing LSP length");
        }
        return length;
    }

    void CompactBuffer()
    {
        if (cursor == 0)
        {
            return;
        }
        if (cursor >= buffer.size())
        {
            buffer.clear();
            cursor = 0;
            headerScanned = 0;
            return;
        }
        buffer.erase(0, cursor);
        headerScanned = headerScanned > cursor ? headerScanned - cursor : 0;
        cursor = 0;
    }

    void MaybeShrinkBuffer() noexcept
    {
        if (buffer.empty() && !hasHeader && buffer.capacity() > MaxRetainedBuffer)
        {
            std::string{}.swap(buffer);
        }
    }

    template <class Receive> void Consume(std::string_view source, size_t& pos, size_t& scanned, Receive& receive)
    {
        for (;;)
        {
            if (!hasHeader)
            {
                const auto searchFrom = (std::max)(pos, scanned);
                const auto end = source.find("\r\n\r\n", searchFrom);
                if (end == std::string_view::npos)
                {
                    if (source.size() - pos > MaxHeader)
                    {
                        throw std::runtime_error("LSP header too large");
                    }
                    scanned = source.size() - pos >= 3 ? source.size() - 3 : pos;
                    return;
                }
                if (end - pos > MaxHeader)
                {
                    throw std::runtime_error("LSP header too large");
                }
                bodyLength = ParseContentLength(source.substr(pos, end - pos));
                hasHeader = true;
                pos = end + 4;
            }
            if (source.size() - pos < bodyLength)
            {
                return;
            }
            const auto body = source.substr(pos, bodyLength);
            auto value = Json::parse(body.begin(), body.end());
            if (!value.is_object() || value.value("jsonrpc", "") != "2.0")
            {
                throw std::runtime_error("Invalid JSON-RPC message");
            }
            if constexpr (std::invocable<Receive&, Json, size_t>)
            {
                receive(std::move(value), bodyLength);
            }
            else
            {
                receive(std::move(value));
            }
            pos += bodyLength;
            hasHeader = false;
            bodyLength = 0;
            scanned = pos;
        }
    }

  public:
    static constexpr bool HasKnownLengthCallback = true;

    template <class Receive> void Feed(std::string_view bytes, Receive receive)
    {
        if (bytes.empty())
        {
            return;
        }
        if (buffer.empty())
        {
            size_t pos = 0;
            size_t scanned = 0;
            Consume(bytes, pos, scanned, receive);
            if (pos < bytes.size())
            {
                const auto tail = bytes.substr(pos);
                if (hasHeader)
                {
                    buffer.reserve((std::max)(bodyLength, tail.size()));
                }
                buffer.assign(tail);
                cursor = 0;
                headerScanned = hasHeader ? 0 : (buffer.size() >= 3 ? buffer.size() - 3 : 0);
            }
            else
            {
                MaybeShrinkBuffer();
            }
            return;
        }
        if (cursor > 0 && (buffer.size() + bytes.size() > buffer.capacity() ||
                           (hasHeader && buffer.capacity() < cursor + bodyLength) ||
                           (cursor >= CompactThreshold && cursor * 2 >= buffer.size())))
        {
            CompactBuffer();
        }
        if (hasHeader && buffer.capacity() < cursor + bodyLength)
        {
            buffer.reserve(cursor + bodyLength);
        }
        buffer.append(bytes);
        Consume(buffer, cursor, headerScanned, receive);
        if (cursor == buffer.size())
        {
            buffer.clear();
            cursor = 0;
            headerScanned = 0;
            MaybeShrinkBuffer();
        }
        else if (hasHeader && buffer.capacity() < cursor + bodyLength)
        {
            CompactBuffer();
            buffer.reserve(bodyLength);
        }
    }
};
} // namespace lsp
