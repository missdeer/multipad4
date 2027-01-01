#import "ScintillaView.h"
#include "SciLexer.h"
enum
{
    MPJavaScriptOffset = SCE_STYLE_OFFSET_JS,
    MPCSSOffset = SCE_STYLE_OFFSET_CSS
};
#include "../../plugins/LexerMetadata.h"
NSData* _Nonnull MPBytes(ScintillaView* _Nonnull view, NSInteger start, NSInteger end);

NS_ASSUME_NONNULL_BEGIN
FOUNDATION_EXPORT NSArray<NSString*>* _Nullable MPRecentFilesAfterOpen(NSArray<NSString*>* paths, NSString* path,
                                                                       BOOL fromRecent, NSError* _Nullable error);
FOUNDATION_EXPORT int MPAnalyzeEOL(const uint8_t* _Nullable bytes, size_t length, size_t* lines);
FOUNDATION_EXPORT int MPZeroByteBalance(const void* bytes, size_t length);
NSData* _Nullable MPConvert(NSData* bytes, NSString* from, NSString* to);
FOUNDATION_EXPORT NSData* _Nullable MPFormat(ScintillaView* view, struct MultiPadLexerMetadata styles, NSRange range,
                                             BOOL pretty);
uint32_t MPLaTeX(const char* sequence, size_t length);
@interface MPStore : NSObject
- (nullable instancetype)initWithURL:(NSURL*)url
                           signature:(NSData*)signature
                                unit:(NSInteger)unit
                              little:(BOOL)little
                               error:(NSError**)error;
@property(readonly) NSInteger length;
@property(readonly) BOOL modified;
- (MPStore*)branch;
- (void)recordHits;
- (NSArray<NSValue*>*)page:(NSInteger)start count:(NSInteger)count;
- (NSInteger)firstHitAfter:(NSInteger)position;
- (BOOL)matchesSnapshot:(MPStore*)branch;
- (void)cancel;
- (BOOL)commit:(MPStore*)branch;
- (nullable NSData*)read:(NSRange)range error:(NSError**)error;
- (BOOL)replace:(NSRange)range data:(NSData*)data error:(NSError**)error;
- (BOOL)save:(NSURL*)url copy:(BOOL)copy error:(NSError**)error;
- (NSInteger)moveHistory:(BOOL)back;
- (NSInteger)find:(NSData*)data from:(NSInteger)start back:(BOOL)back;
- (nullable NSNumber*)scan:(NSData*)needle
               replacement:(nullable NSData*)replacement
                      hits:(nullable NSMutableArray<NSNumber*>*)hits
                     error:(NSError**)error;
- (nullable NSNumber*)search:(NSString*)pattern
                 replacement:(nullable NSString*)replacement
                   sensitive:(BOOL)sensitive
                   direction:(NSInteger)direction
                        from:(NSInteger)start
                       limit:(NSInteger)limit
                      ranges:(NSMutableArray<NSValue*>*)ranges
                       error:(NSError**)error;
- (NSInteger)lineStart:(NSInteger)line;
@end
NS_ASSUME_NONNULL_END
