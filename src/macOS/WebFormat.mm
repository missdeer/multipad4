#import "Bridge.h"
#include "../../plugins/WebTools/EditCodeFormat.h"
#include <memory>

NSData* MPFormat(ScintillaView* view, MultiPadLexerMetadata styles, NSRange range, BOOL pretty)
{
    try
    {
        const auto size = range.length;
        if (!size || NSMaxRange(range) > static_cast<size_t>([view message:SCI_GETLENGTH]))
        {
            return nil;
        }
        [view message:SCI_COLOURISE wParam:0 lParam:NSMaxRange(range)];
        // The shared core supplies N style bytes + NUL, then N text bytes + NUL.
        auto styled = std::make_unique_for_overwrite<char[]>(size * 2 + 2);
        Sci_TextRangeFull input{
            {static_cast<Sci_Position>(range.location), static_cast<Sci_Position>(NSMaxRange(range))}, styled.get()};
        if ([view message:SCI_GETSTYLEDTEXTFULL wParam:0 lParam:reinterpret_cast<sptr_t>(&input)] != size)
        {
            return nil;
        }
        auto output = FormatStyledCode(styles, styled.get(), size, pretty, [view message:SCI_GETEOLMODE],
                                       [view message:SCI_GETUSETABS] != 0, [view message:SCI_GETTABWIDTH]);
        return [NSData dataWithBytes:output.data() length:output.size()];
    }
    catch (...)
    {
        return nil;
    }
}
