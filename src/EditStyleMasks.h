#pragma once
#include <cstdint>
#include "LanguageConfiguration.h"
struct EditStyleMasks
{
    uint32_t CharacterPrefixMask[8]{}, RawStringStyleMask[8]{}, GenericTypeStyleMask[8]{}, CommentStyleMask[8]{};
    std::shared_ptr<const LanguageDefinition> owner;
    void Initialize(const LanguageDefinition*) noexcept;
    bool Test(const uint32_t (&mask)[8], unsigned value) const
    {
        return value < 256 && (mask[value >> 5] & (1u << (value & 31)));
    }
};
const EditStyleMasks& GetEditStyleMasks(const LanguageDefinition&);
