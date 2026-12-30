#import "Bridge.h"
#include "RegionSearch.h"

#include <unistd.h>
#include <cstdio>
#include <algorithm>
using Doc = large::Document;
// Fixed-size native offsets allow direct page reads and binary search without
// retaining one AppKit object per match. tmpfile unlinks on close.
class HitPages
{
    static constexpr size_t batch = 4096;
    std::vector<large::Span> pending;
    std::unique_ptr<FILE, decltype(&fclose)> file{nullptr, fclose};
    size_t written = 0;

    void flush()
    {
        if (!file)
        {
            file.reset(std::tmpfile());
        }
        if (!file || fwrite(pending.data(), sizeof(large::Span), pending.size(), file.get()) != pending.size() ||
            fflush(file.get()))
        {
            throw std::runtime_error("hit archive");
        }
        written += pending.size();
        pending.clear();
    }

  public:
    void append(large::Span span)
    {
        if (pending.size() == batch)
        {
            flush();
        }
        pending.push_back(span);
    }
    size_t size() const
    {
        return written + pending.size();
    }
    std::vector<large::Span> page(size_t start, size_t count) const
    {
        if (start >= size())
        {
            return {};
        }
        count = std::min(count, size() - start);
        std::vector<large::Span> result(count);
        size_t fromFile = start < written ? std::min(written - start, count) : 0;
        if (fromFile)
        {
            const auto bytes = fromFile * sizeof(large::Span);
            if (pread(fileno(file.get()), result.data(), bytes, start * sizeof(large::Span)) !=
                static_cast<ssize_t>(bytes))
            {
                throw std::runtime_error("hit archive");
            }
        }
        if (count != fromFile)
        {
            std::copy_n(pending.begin() + (start + fromFile - written), count - fromFile, result.begin() + fromFile);
        }
        return result;
    }
    size_t firstEndingAfter(uint64_t offset) const
    {
        size_t lo = 0, hi = size();
        while (lo < hi)
        {
            auto mid = lo + (hi - lo) / 2;
            auto hit = page(mid, 1)[0];
            if (hit.start + hit.size <= offset)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        return lo;
    }
};

static void Failed(NSError** error)
{
    if (error)
    {
        *error = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileReadUnknownError userInfo:nil];
    }
}

@implementation MPStore
{
    std::shared_ptr<Doc> model;
    Doc::Snapshot base;
    std::atomic<bool> cancelled;
    std::unique_ptr<HitPages> pages;
    size_t width;
    bool littleEndian;
}
- (instancetype)initWithURL:(NSURL*)url
                  signature:(NSData*)signature
                       unit:(NSInteger)unit
                     little:(BOOL)little
                      error:(NSError**)error
{
    if ((self = [super init]))
    {
        try
        {
            auto file = std::make_shared<files::MappedFile>(url.fileSystemRepresentation);
            width = unit;
            littleEndian = little;
            auto encoding = unit == 1 ? files::Encoding::Utf8
                            : little  ? files::Encoding::Utf16LE
                                      : files::Encoding::Utf16BE;
            const std::string prefix(signature.length ? static_cast<const char*>(signature.bytes) : "",
                                     signature.length);
            if (file->Read(0, prefix.size()) != prefix)
            {
                throw std::runtime_error("signature");
            }
            model = std::make_unique<Doc>(file, encoding, prefix);
        }
        catch (...)
        {
            Failed(error);
            return nil;
        }
    }
    return self;
}
- (MPStore*)branch
{
    MPStore* work = [[MPStore alloc] init];
    work->width = width;
    work->littleEndian = littleEndian;
    work->base = model->Capture();
    work->model = model->Branch(work->base);
    return work;
}
- (void)recordHits
{
    pages = std::make_unique<HitPages>();
}
- (BOOL)matchesSnapshot:(MPStore*)work
{
    return work->base.root == model->Capture().root;
}
- (NSArray<NSValue*>*)page:(NSInteger)start count:(NSInteger)count
{
    NSMutableArray* result = [NSMutableArray array];
    try
    {
        if (pages)
        {
            for (auto hit : pages->page(start, count))
            {
                [result addObject:[NSValue valueWithRange:NSMakeRange(hit.start, hit.size)]];
            }
        }
    }
    catch (...)
    {
        return @[];
    }
    return result;
}
- (NSInteger)firstHitAfter:(NSInteger)position
{
    try
    {
        return pages ? pages->firstEndingAfter(position) : 0;
    }
    catch (...)
    {
        return -1;
    }
}
- (void)cancel
{
    cancelled.store(true);
}
- (BOOL)commit:(MPStore*)work
{
    if (work->cancelled.load() || work->base.root != model->Capture().root)
    {
        return NO;
    }
    try
    {
        if (work.modified)
        {
            model->Commit(work->base, work->model->Capture(), {0, 0}, {0, 0});
        }
        return YES;
    }
    catch (...)
    {
        return NO;
    }
}
- (NSInteger)length
{
    return model->Size();
}
- (BOOL)modified
{
    return model->Modified();
}
- (NSData*)read:(NSRange)range error:(NSError**)error
{
    try
    {
        auto text = model->Read(range.location, range.length);
        return [NSData dataWithBytes:text.data() length:text.size()];
    }
    catch (...)
    {
        Failed(error);
        return nil;
    }
}
- (BOOL)replace:(NSRange)range data:(NSData*)data error:(NSError**)error
{
    try
    {
        model->Replace(range.location, range.length, {static_cast<const char*>(data.bytes), data.length});
        return YES;
    }
    catch (...)
    {
        Failed(error);
        return NO;
    }
}
- (BOOL)save:(NSURL*)url copy:(BOOL)copy error:(NSError**)error
{
    try
    {
        model->Save(url.fileSystemRepresentation, copy);
        return YES;
    }
    catch (...)
    {
        if (error)
        {
            *error = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileWriteUnknownError userInfo:nil];
        }
        return NO;
    }
}
- (NSInteger)moveHistory:(BOOL)back
{
    try
    {
        auto sel = back ? model->Undo() : model->Redo();
        return sel ? static_cast<NSInteger>(sel->caret) : -1;
    }
    catch (...)
    {
        return -1;
    }
}
- (NSInteger)find:(NSData*)data from:(NSInteger)start back:(BOOL)back
{
    try
    {
        auto result = Doc::Find(model->Capture(), {static_cast<const char*>(data.bytes), data.length}, start,
                                back ? 0 : model->Size(), back, &cancelled);
        return result ? static_cast<NSInteger>(result->position) : -1;
    }
    catch (...)
    {
        return -1;
    }
}
// Iterate a stable snapshot in chunks. A hit crossing the boundary belongs
// to the chunk that contains its first byte. Keep replacements in one undo unit.
- (NSNumber*)scan:(NSData*)needle
      replacement:(NSData*)replacement
             hits:(NSMutableArray<NSNumber*>*)hits
            error:(NSError**)error
{
    const std::string_view query(static_cast<const char*>(needle.bytes), needle.length);
    if (query.empty())
    {
        return @0;
    }
    const auto snapshot = model->Capture();
    const auto length = Doc::Size(snapshot);
    bool editing = false;
    try
    {
        Doc::ReadSession reader(snapshot);
        constexpr size_t chunk = 1024 * 1024;
        NSInteger count = 0;
        int64_t shift = 0;
        uint64_t offset = 0;
        while (offset < length)
        {
            if (cancelled.load())
            {
                throw std::runtime_error("cancelled");
            }
            const auto end = std::min(length, offset + chunk);
            const auto data = reader.Read(offset, std::min<uint64_t>(length - offset, chunk + query.size() - 1));
            size_t cursor = 0;
            while (cursor < end - offset)
            {
                if (cancelled.load())
                {
                    throw std::runtime_error("cancelled");
                }
                const auto index = data.find(query, cursor);
                if (index == std::string::npos || index >= end - offset)
                {
                    break;
                }
                const auto pos = offset + index;
                if (pos % width)
                {
                    cursor = index + 1;
                    continue;
                }
                if (pages)
                {
                    pages->append({pos, query.size()});
                }
                if (hits && hits.count < 64)
                {
                    [hits addObject:@(pos)];
                }
                if (replacement)
                {
                    if (!editing)
                    {
                        model->Begin({pos, pos});
                        editing = true;
                    }
                    model->Replace(pos + shift, query.size(),
                                   {static_cast<const char*>(replacement.bytes), replacement.length});
                    shift += int64_t(replacement.length) - int64_t(query.size());
                }
                ++count;
                cursor = index + query.size();
            }
            offset = std::max(end, offset + cursor);
        }
        if (editing)
        {
            model->End({0, 0});
        }
        return @(count);
    }
    catch (...)
    {
        if (editing)
        {
            model->Abort();
        }
        Failed(error);
        return nil;
    }
}
- (NSNumber*)search:(NSString*)pattern
        replacement:(NSString*)replacement
          sensitive:(BOOL)sensitive
          direction:(NSInteger)direction
               from:(NSInteger)start
              limit:(NSInteger)limit
             ranges:(NSMutableArray<NSValue*>*)ranges
              error:(NSError**)error
{
    try
    {
        auto wide = [](NSString* text)
        {
            NSData* data = [text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
            if (!data)
            {
                throw std::runtime_error("pattern encoding");
            }
            std::wstring value(data.length / sizeof(wchar_t), L'\0');
            if (data.length)
            {
                [data getBytes:value.data() length:data.length];
            }
            return value;
        };
        const auto output = replacement ? wide(replacement) : std::wstring{};
        auto result = large::ScanRegions(*model, width, littleEndian, wide(pattern), replacement ? &output : nullptr,
                                         sensitive, direction, start, limit, cancelled,
                                         [&](large::Span hit)
                                         {
                                             if (pages)
                                             {
                                                 pages->append(hit);
                                             }
                                         });
        for (const auto& hit : result.hits)
        {
            [ranges addObject:[NSValue valueWithRange:NSMakeRange(hit.start, hit.size)]];
        }
        return @(result.count);
    }
    catch (...)
    {
        Failed(error);
        return nil;
    }
}
- (NSInteger)lineStart:(NSInteger)line
{
    try
    {
        return Doc::PositionFromLine(model->Capture(), line);
    }
    catch (...)
    {
        return -1;
    }
}
@end
