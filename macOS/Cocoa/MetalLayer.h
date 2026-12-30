#pragma once

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

namespace Scintilla::Internal {
class ScintillaCocoa;
}

// One retained viewport per editor. Only the immutable pipeline and queue are shared.
@interface SCIMetalLayer : CAMetalLayer
+ (BOOL)supported;
@property(nonatomic, readonly) id<MTLCommandQueue> commandQueue;
@property(nonatomic, readonly) id<MTLTexture> viewport;
- (BOOL)paint:(Scintilla::Internal::ScintillaCocoa *)editor
       inView:(NSView *)view dirty:(NSRect)dirty;
@end
