// Integer conversion from notepad4 Edit.cpp; see THIRD_PARTY.md.
#include "EditNumbers.h"
#include <cctype>
#include <charconv>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
namespace
{
int HexDigit(char character) noexcept
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F')
    {
        return character - 'A' + 10;
    }
    return -1;
}
void AppendNumRadix(std::string& out, uint64_t num, int radix)
{
    char buf[80];
    switch (radix)
    {
    case 16:
    {
        out.append("0x");
        const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), num, 16);
        (void)ec;
        out.append(buf, static_cast<size_t>(ptr - buf));
        break;
    }
    case 10:
    {
        const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), num, 10);
        (void)ec;
        out.append(buf, static_cast<size_t>(ptr - buf));
        break;
    }
    case 8:
    {
        unsigned index = static_cast<unsigned>(sizeof(buf));
        unsigned length = 0;
        while (num)
        {
            const int bit = static_cast<int>(num & 7);
            num >>= 3;
            buf[--index] = static_cast<char>('0' + bit);
            ++length;
        }
        if (length == 0)
        {
            buf[--index] = '0';
            ++length;
        }
        buf[--index] = 'O';
        buf[--index] = '0';
        length += 2;
        out.append(buf + index, length);
        break;
    }
    case 2:
    {
        unsigned index = static_cast<unsigned>(sizeof(buf));
        unsigned length = 0;
        unsigned bitCount = 0;
        while (num)
        {
            const int bit = static_cast<int>(num & 1);
            num >>= 1;
            buf[--index] = static_cast<char>('0' + bit);
            ++bitCount;
            ++length;
            if (num && (bitCount & 7) == 0)
            {
                buf[--index] = '_';
                ++length;
            }
        }
        if (length == 0)
        {
            buf[--index] = '0';
            ++length;
        }
        buf[--index] = 'b';
        buf[--index] = '0';
        length += 2;
        out.append(buf + index, length);
        break;
    }
    }
}

} // namespace
std::string ConvertNumbers(const std::string& input, int radix)
{
    std::string out;
    out.reserve(input.size() * 2 + 32);
    const char* p = input.data();
    const char* end = p + input.size();
    uint64_t value = 0;
    while (p != end)
    {
        if (*p == '0')
        {
            value = 0;
            p++;
            const char prefix = p < end ? static_cast<char>(tolower(static_cast<unsigned char>(*p))) : '\0';
            if (prefix == 'x' && radix != 16)
            {
                p++;
                while (p != end)
                {
                    if (*p == '_')
                    {
                        p++;
                    }
                    else
                    {
                        const int hex = HexDigit(*p);
                        if (hex < 0)
                        {
                            break;
                        }
                        value = (value << 4) | hex;
                        p++;
                    }
                }
                AppendNumRadix(out, value, radix);
            }
            else if (prefix == 'o' && radix != 8)
            {
                p++;
                while (p != end)
                {
                    if (*p >= '0' && *p <= '7')
                    {
                        value <<= 3;
                        value += (*p++ - '0');
                    }
                    else if (*p == '_')
                    {
                        p++;
                    }
                    else
                    {
                        break;
                    }
                }
                AppendNumRadix(out, value, radix);
            }
            else if (prefix == 'b' && radix != 2)
            {
                p++;
                while (p != end)
                {
                    if (*p == '0')
                    {
                        value <<= 1;
                        p++;
                    }
                    else if (*p == '1')
                    {
                        value <<= 1;
                        value |= 1;
                        p++;
                    }
                    else if (*p == '_')
                    {
                        p++;
                    }
                    else
                    {
                        break;
                    }
                }
                AppendNumRadix(out, value, radix);
            }
            else if (p < end && (*p >= '0' && *p <= '9') && radix != 10)
            {
                value = *p++ - '0';
                while (p != end)
                {
                    if (*p >= '0' && *p <= '9')
                    {
                        value *= 10;
                        value += (*p++ - '0');
                    }
                    else if (*p == '_')
                    {
                        p++;
                    }
                    else
                    {
                        break;
                    }
                }
                AppendNumRadix(out, value, radix);
            }
            else
            {
                out.push_back('0');
            }
        }
        else if ((*p >= '1' && *p <= '9') && radix != 10)
        {
            value = *p++ - '0';
            while (p != end)
            {
                if (*p >= '0' && *p <= '9')
                {
                    value *= 10;
                    value += (*p++ - '0');
                }
                else if (*p == '_')
                {
                    p++;
                }
                else
                {
                    break;
                }
            }
            AppendNumRadix(out, value, radix);
        }
        else if (isalnum(static_cast<unsigned char>(*p)) || *p == '_')
        {
            // radix and number prefix matches, no conversion
            out.push_back(*p++);
            while (p != end && (isalnum(static_cast<unsigned char>(*p)) || *p == '_'))
            {
                out.push_back(*p++);
            }
        }
        else
        {
            out.push_back(*p++);
        }
    }
    return out;
}
std::string ModifyNumber(const std::string& input, bool increase)
{
    if (input.empty() || input.size() >= 32)
    {
        return input;
    }
    const char* prefix = strpbrk(input.c_str(), "xX");
    int radix = prefix ? 16 : 10;
    char* end = nullptr;
    unsigned number = static_cast<unsigned>(strtoul(input.c_str(), &end, radix));
    if (end == input.c_str())
    {
        return input;
    }
    if (increase && number < UINT_MAX)
    {
        ++number;
    }
    else if (!increase && number)
    {
        --number;
    }
    const size_t width = input.size() - (prefix ? 2 : 0);
    char digits[16];
    const auto [ptr, ec] = std::to_chars(digits, digits + sizeof(digits), number, radix);
    (void)ec;
    const size_t digitLen = static_cast<size_t>(ptr - digits);
    std::string result;
    if (prefix)
    {
        if (number != 0)
        {
            result.push_back('0');
            result.push_back(*prefix);
            if (*prefix == 'X')
            {
                for (size_t i = 0; i < digitLen; ++i)
                {
                    if (digits[i] >= 'a' && digits[i] <= 'f')
                    {
                        digits[i] = static_cast<char>(digits[i] - 'a' + 'A');
                    }
                }
            }
            const size_t total = 2 + digitLen;
            if (width > total)
            {
                result.append(width - total, '0');
            }
        }
        else if (width > digitLen)
        {
            result.append(width - digitLen, '0');
        }
    }
    else if (width > digitLen)
    {
        result.append(width - digitLen, '0');
    }
    result.append(digits, digitLen);
    return result;
}
