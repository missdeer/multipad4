#pragma once
#include <windows.h>
#include <map>
#include <string>
#include "UiTextIds.h"
extern "C" IMAGE_DOS_HEADER __ImageBase;

inline const wchar_t* UiText(UINT id)
{
    // Keep pointers stable for window creation and menu arrays, including language changes.
    static thread_local std::map<std::pair<LANGID, UINT>, std::wstring> strings;
    const auto key = std::pair{GetThreadUILanguage(), id};
    if (const auto found = strings.find(key); found != strings.end())
    {
        return found->second.c_str();
    }
    const wchar_t* text = nullptr;
    const int length = LoadStringW(reinterpret_cast<HINSTANCE>(&__ImageBase), id, reinterpret_cast<LPWSTR>(&text), 0);
    return strings.emplace(key, length ? std::wstring(text, length) : std::wstring()).first->second.c_str();
}
