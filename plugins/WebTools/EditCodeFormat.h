#pragma once
#include "../LexerMetadata.h"
#include <string>
#include <cstddef>

// Input layout is N style bytes, NUL, N source bytes, NUL.
std::string FormatStyledCode(const MultiPadLexerMetadata& styles, const char* styled, size_t length,
                             bool pretty, unsigned eol, bool useTabs, unsigned tabWidth);
#ifdef _WIN32
#include "../PluginApi.h"
void FormatDocumentCode(HWND editor, const MultiPadLexerMetadata& styles, bool pretty);
#endif
