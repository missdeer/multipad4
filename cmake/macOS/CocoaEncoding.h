#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <memory>
#include <string>

inline std::wstring DecodeLegacyText(int codePage, const char* bytes, size_t length)
{
    const auto encoding = CFStringConvertWindowsCodepageToEncoding(codePage ? codePage : 1252);
    const std::unique_ptr<const __CFString, decltype(&CFRelease)> text(
        CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(bytes), length, encoding, false), CFRelease);
    if (!text)
    {
        return {};
    }
    std::wstring result(CFStringGetLength(text.get()), 0);
    CFIndex size = 0;
    CFStringGetBytes(text.get(), CFRangeMake(0, result.size()), kCFStringEncodingUTF32LE, 0, false,
                     reinterpret_cast<UInt8*>(result.data()), result.size() * sizeof(wchar_t), &size);
    result.resize(size / sizeof(wchar_t));
    return result;
}
inline unsigned DecodeLegacyCharacter(int codePage, const char* bytes, size_t length, wchar_t* output)
{
    const auto text = DecodeLegacyText(codePage, bytes, length);
    text.copy(output, 2);
    return text.size();
}
