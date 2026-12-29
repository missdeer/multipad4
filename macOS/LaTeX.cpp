#include <cstddef>
#include <cstdint>
#include "LaTeXInput.h"

extern "C" uint32_t MPLaTeX(const char* sequence, size_t length)
{
    if (!length || length >= MaxLaTeXInputBufferLength || (sequence[0] == ':' && length < 3))
    {
        return 0;
    }
    return GetLaTeXInputUnicodeCharacter(sequence, length);
}
