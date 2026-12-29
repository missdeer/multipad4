#import "Bridge.h"
#include "../plugins/WebTools/EditCodeFormat.h"
#include <vector>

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
        // Upstream Cocoa returns interleaved text/style pairs. The shared
        // notepad4 formatter expects two separately terminated arrays.
        std::vector<char> packed(size * 2 + 2);
        Sci_TextRangeFull input{
            {static_cast<Sci_Position>(range.location), static_cast<Sci_Position>(NSMaxRange(range))}, packed.data()};
        if ([view message:SCI_GETSTYLEDTEXTFULL wParam:0 lParam:reinterpret_cast<sptr_t>(&input)] != size * 2)
        {
            return nil;
        }
        std::vector<char> split(size * 2 + 2);
        for (size_t i = 0; i < size; ++i)
        {
            split[i] = packed[2 * i + 1];
            split[size + 1 + i] = packed[2 * i];
        }
        auto output = FormatStyledCode(styles, split.data(), size, pretty, [view message:SCI_GETEOLMODE],
                                       [view message:SCI_GETUSETABS] != 0, [view message:SCI_GETTABWIDTH]);
        return [NSData dataWithBytes:output.data() length:output.size()];
    }
    catch (...)
    {
        return nil;
    }
}
