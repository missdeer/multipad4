#import "Bridge.h"
#include "RecentFiles.h"

NSArray<NSString*>* MPRecentFilesAfterOpen(NSArray<NSString*>* paths, NSString* path, BOOL fromRecent, NSError* error)
{
    auto result = recent::OpenResult::Opened;
    if (error)
    {
        const bool missing = ([error.domain isEqualToString:NSCocoaErrorDomain] &&
                              (error.code == NSFileReadNoSuchFileError || error.code == NSFileNoSuchFileError)) ||
                             ([error.domain isEqualToString:NSPOSIXErrorDomain] && error.code == ENOENT);
        result = missing ? recent::OpenResult::Missing : recent::OpenResult::Failed;
    }
    const auto change = recent::AfterOpen(fromRecent, result);
    if (change == recent::Change::Keep)
    {
        return nil;
    }
    std::vector<NSString*> entries;
    entries.reserve(paths.count);
    for (NSString* entry in paths)
    {
        entries.push_back(entry);
    }
    const auto next = recent::Updated(entries, path, change, 30,
                                      [](NSString* a, NSString* b)
                                      {
                                          return [a compare:b] == NSOrderedSame;
                                      });
    return [NSArray arrayWithObjects:next.data() count:next.size()];
}
