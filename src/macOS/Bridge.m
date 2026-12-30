#import "Bridge.h"

// Copy both sides of the gap without moving it. Explicit lengths preserve NULs.
NSData* MPBytes(ScintillaView* view, NSInteger start, NSInteger end)
{
    NSMutableData* data = [NSMutableData dataWithLength:end - start + 1];
    struct Sci_TextRangeFull range = {{start, end}, data.mutableBytes};
    [view message:SCI_GETTEXTRANGEFULL wParam:0 lParam:(sptr_t)&range];
    data.length = end - start;
    return data;
}

#include <iconv.h>
#include <errno.h>

// Keep shift state local to each conversion, even on concurrent searches.
NSData* MPConvert(NSData* bytes, NSString* from, NSString* to)
{
    iconv_t cd = iconv_open(to.UTF8String, from.UTF8String);
    if (cd == (iconv_t)-1)
    {
        return nil;
    }
    NSMutableData* result = [NSMutableData data];
    char* cursor = (char*)bytes.bytes;
    size_t left = bytes.length;
    for (;;)
    {
        char buffer[16384];
        char* out = buffer;
        size_t available = sizeof(buffer);
        const BOOL flush = left == 0;
        const size_t converted = iconv(cd, flush ? NULL : &cursor, flush ? NULL : &left, &out, &available);
        const int error = errno;
        if (converted != 0 && !(converted == (size_t)-1 && error == E2BIG && available != sizeof(buffer)))
        {
            iconv_close(cd);
            return nil;
        }
        [result appendBytes:buffer length:sizeof(buffer) - available];
        if (flush && converted == 0)
        {
            break;
        }
    }
    iconv_close(cd);
    return result;
}
