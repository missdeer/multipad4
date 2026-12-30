// GPU composition for the Cocoa Scintilla surface.
#import <Cocoa/Cocoa.h>
#import <simd/simd.h>
#import "MetalLayer.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <vector>

#include "ScintillaTypes.h"
#include "ScintillaMessages.h"
#include "ScintillaStructures.h"
#include "Debugging.h"
#include "Geometry.h"
#include "Platform.h"
#import "ScintillaView.h"
#include "ScintillaCocoa.h"
#include "PlatCocoa.h"

using namespace Scintilla;
using namespace Scintilla::Internal;

namespace {
using Point = Scintilla::Internal::Point;

// Coordinates in the quad list are physical pixels, with the origin at top left.
// A negative source x denotes a solid fill. All samples are premultiplied.
struct Quad {
	simd_float4 bounds;
	simd_int2 source;
	uint32_t colour;
	uint32_t padding = 0;
};

static_assert(sizeof(Quad) == 32);

constexpr auto shaders = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Quad { float4 bounds; int2 source; uchar4 colour; uint padding; };
struct Vertex {
	float4 position [[position]];
	int2 offset [[flat]];
	half4 colour [[flat]];
	uint solid [[flat]];
};
vertex Vertex vertexMain(uint corner [[vertex_id]], uint instance [[instance_id]],
                         const device Quad *quads [[buffer(0)]], constant float2 &size [[buffer(1)]]) {
	Quad q = quads[instance];
	float2 p = select(q.bounds.xy, q.bounds.zw, bool2(corner & 1, corner & 2));
	half4 colour = half4(q.colour) / 255.0h;
	colour.rgb *= colour.a;
	return {float4(p / size * float2(2, -2) + float2(-1, 1), 0, 1),
	        q.source - int2(q.bounds.xy), colour, uint(q.source.x < 0)};
}
fragment half4 fragmentMain(Vertex v [[stage_in]], texture2d<half, access::read> atlas [[texture(0)]]) {
	if (v.solid) return v.colour;
	return atlas.read(uint2(int2(v.position.xy) + v.offset));
}
)metal";

struct Pipeline {
	id<MTLDevice> device = MTLCreateSystemDefaultDevice();
	id<MTLCommandQueue> queue = [device newCommandQueue];
	id<MTLRenderPipelineState> state = nil;

	Pipeline() {
		if (!queue)
			return;
		NSError *error = nil;
		id<MTLLibrary> library = [device newLibraryWithSource:@(shaders) options:nil error:&error];
		if (library) {
			auto descriptor = [MTLRenderPipelineDescriptor new];
			descriptor.vertexFunction = [library newFunctionWithName:@"vertexMain"];
			descriptor.fragmentFunction = [library newFunctionWithName:@"fragmentMain"];
			auto colour = descriptor.colorAttachments[0];
			colour.pixelFormat = MTLPixelFormatBGRA8Unorm;
			colour.blendingEnabled = YES;
			colour.sourceRGBBlendFactor = colour.sourceAlphaBlendFactor = MTLBlendFactorOne;
			colour.destinationRGBBlendFactor = colour.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
			state = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
		}
		if (!state)
			NSLog(@"Scintilla Metal: %@", error);
	}
};

const Pipeline &SharedPipeline() {
	static const Pipeline pipeline;
	return pipeline;
}

// Pack Core Text runs and Quartz paths into rows of a scratch bitmap. Metal
// composites them with solid rectangles in Scintilla's original drawing order.
class MetalSurface final : public SurfaceImpl {
	CGContextRef atlas;
	id<MTLRenderCommandEncoder> encoder;
	const CGFloat scale;
	const CGRect visible;
	const size_t width;
	const size_t height;
	size_t x = 0, y = 0, right = 0, bottom = 0;
	std::vector<CGRect> clips;
	std::vector<Quad> quads;
	bool valid = true;

	CGRect Pixels(CGRect bounds) const {
		const CGRect clipped = CGRectIntersection(bounds, clips.back());
		if (CGRectIsEmpty(clipped))
			return CGRectZero;
		return CGRectIntegral(CGRectApplyAffineTransform(CGRectOffset(clipped, -visible.origin.x, -visible.origin.y),
			CGAffineTransformMakeScale(scale, scale)));
	}

	void Append(CGRect rect, simd_int2 source, uint32_t colour = 0) {
		quads.push_back({{float(rect.origin.x), float(rect.origin.y), float(CGRectGetMaxX(rect)),
			float(CGRectGetMaxY(rect))}, source, colour});
	}

	template<class Draw>
	void Raster(CGRect bounds, Draw draw) {
		const CGRect rect = Pixels(bounds);
		if (!valid || CGRectIsEmpty(rect))
			return;
		const size_t w = rect.size.width, h = rect.size.height;
		if (w > width || h > height) {
			valid = false;
			return;
		}
		if (x + w > width) {
			x = 0;
			y = bottom;
		}
		if (y + h > height && !Flush())
			return;
		CGContextSaveGState(atlas);
		CGContextTranslateCTM(atlas, (x - rect.origin.x) / scale - visible.origin.x,
			(y - rect.origin.y) / scale - visible.origin.y);
		const CGRect tile = CGRectMake(visible.origin.x + rect.origin.x / scale, visible.origin.y + rect.origin.y / scale,
			w / scale, h / scale);
		CGContextClipToRect(atlas, tile);
		CGContextClearRect(atlas, tile);
		CGContextClipToRect(atlas, clips.back());
		draw();
		CGContextRestoreGState(atlas);
		Append(rect, {int(x), int(y)});
		x += w;
		right = std::max(right, x);
		bottom = std::max(bottom, y + h);
	}

	template<class Draw>
	void Path(PRectangle rc, Draw draw, CGFloat extra = 1) {
		Raster(CGRectInset(PRectangleToNSRect(rc), -extra, -extra), draw);
	}

	void DrawLayout(QuartzTextLayout &layout, CGFloat left, CGFloat baseline) override {
		if (CTLineRef line = layout.getCTLine()) {
			// Use actual ink bounds rather than the text advance so italic
			// overhangs and combining marks are not clipped to a style run.
			const CGRect ink = CTLineGetImageBounds(line, nullptr);
			if (!CGRectIsEmpty(ink)) {
				const CGRect rect = CGRectMake(left + ink.origin.x, baseline - CGRectGetMaxY(ink),
					ink.size.width, ink.size.height);
				Raster(CGRectInset(rect, -1, -1), [&] { layout.draw(atlas, left, baseline); });
			}
		}
	}

public:
	MetalSurface(CGContextRef context, id<MTLRenderCommandEncoder> commands, CGFloat scale_, CGRect visible_) :
		atlas(context), encoder(commands), scale(scale_), visible(visible_),
		width(CGBitmapContextGetWidth(atlas)), height(CGBitmapContextGetHeight(atlas)), clips{visible} {
		[encoder setRenderPipelineState:SharedPipeline().state];
		const simd_float2 size = {float(width), float(height)};
		[encoder setVertexBytes:&size length:sizeof(size) atIndex:1];
	}

	bool Flush() {
		if (quads.empty() || !valid)
			return valid;
		// replaceRegion copies the used atlas rows before we reuse the bitmap.
		const size_t columns = std::max<size_t>(1, right);
		const size_t rows = std::max<size_t>(1, bottom);
		auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
			width:columns height:rows mipmapped:NO];
		auto texture = [encoder.device newTextureWithDescriptor:descriptor];
		const size_t bytes = quads.size() * sizeof(Quad);
		if (!texture) {
			valid = false;
			return false;
		}
		if (bytes < 4096) {
			[encoder setVertexBytes:quads.data() length:bytes atIndex:0];
		} else {
			auto instances = [encoder.device newBufferWithBytes:quads.data() length:bytes options:MTLResourceStorageModeShared];
			if (!instances) {
				valid = false;
				return false;
			}
			[encoder setVertexBuffer:instances offset:0 atIndex:0];
		}
		if (bottom) {
			CGContextFlush(atlas);
			[texture replaceRegion:MTLRegionMake2D(0, 0, right, bottom) mipmapLevel:0
				withBytes:CGBitmapContextGetData(atlas) bytesPerRow:CGBitmapContextGetBytesPerRow(atlas)];
		}
		[encoder setFragmentTexture:texture atIndex:0];
		[encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:quads.size()];
		quads.clear();
		x = y = right = bottom = 0;
		return true;
	}

	void SetClip(PRectangle rc) noexcept override {
		clips.push_back(CGRectIntersection(clips.back(), PRectangleToNSRect(rc)));
	}
	void PopClip() noexcept override { clips.pop_back(); }

	void FillRectangle(PRectangle rc, Fill fill) override {
		if (rc.Empty())
			return;
		const CGRect bounds = PRectangleToNSRect(rc);
		const CGRect rect = Pixels(bounds);
		if (CGRectIsEmpty(rect))
			return;
		// Keep Quartz edge coverage for fractional geometry.
		const CGRect clipped = CGRectIntersection(bounds, clips.back());
		if (rect.size.width != clipped.size.width * scale || rect.size.height != clipped.size.height * scale)
			return Raster(bounds, [&] { SurfaceImpl::FillRectangle(rc, fill); });
		Append(rect, {-1, 0}, fill.colour.AsInteger());
	}

	void FillRectangle(PRectangle rc, Surface &pattern) override {
		Path(rc, [&] { SurfaceImpl::FillRectangle(rc, pattern); });
	}
	void LineDraw(Point a, Point b, Stroke stroke) override {
		const Point points[] = {a, b};
		PolyLine(points, 2, stroke);
	}
	void PolyLine(const Point *pts, size_t count, Stroke stroke) override {
		if (count < 2)
			return;
		Raster(PointBounds(pts, count, stroke.width), [&] { SurfaceImpl::PolyLine(pts, count, stroke); });
	}
	static CGRect PointBounds(const Point *pts, size_t count, CGFloat stroke) {
		CGRect bounds = CGRectNull;
		for (size_t i = 0; i < count; i++)
			bounds = CGRectUnion(bounds, CGRectMake(pts[i].x, pts[i].y, 0, 0));
		return CGRectInset(bounds, -stroke * 5, -stroke * 5);
	}
	void Polygon(const Point *pts, size_t count, FillStroke fs) override {
		if (count)
			Raster(PointBounds(pts, count, fs.stroke.width), [&] { SurfaceImpl::Polygon(pts, count, fs); });
	}
	void RectangleDraw(PRectangle rc, FillStroke fs) override {
		Path(rc, [&] { SurfaceImpl::RectangleDraw(rc, fs); });
	}
	void RectangleFrame(PRectangle rc, Stroke stroke) override {
		Path(rc, [&] { SurfaceImpl::RectangleFrame(rc, stroke); });
	}
	void RoundedRectangle(PRectangle rc, FillStroke fs) override {
		Path(rc, [&] { SurfaceImpl::RoundedRectangle(rc, fs); }, fs.stroke.width);
	}
	void AlphaRectangle(PRectangle rc, XYPOSITION corner, FillStroke fs) override {
		Path(rc, [&] { SurfaceImpl::AlphaRectangle(rc, corner, fs); }, fs.stroke.width);
	}
	void GradientRectangle(PRectangle rc, const std::vector<ColourStop> &stops, GradientOptions options) override {
		Path(rc, [&] { SurfaceImpl::GradientRectangle(rc, stops, options); });
	}
	void DrawRGBAImage(PRectangle rc, int w, int h, const unsigned char *pixels) override {
		Path(rc, [&] { SurfaceImpl::DrawRGBAImage(rc, w, h, pixels); });
	}
	void Ellipse(PRectangle rc, FillStroke fs) override {
		Path(rc, [&] { SurfaceImpl::Ellipse(rc, fs); }, fs.stroke.width);
	}
	void Stadium(PRectangle rc, FillStroke fs, Ends ends) override {
		Path(rc, [&] { SurfaceImpl::Stadium(rc, fs, ends); }, fs.stroke.width);
	}
	void Copy(PRectangle rc, Point from, Surface &source) override {
		Path(rc, [&] { SurfaceImpl::Copy(rc, from, source); });
	}
};

} // namespace

@implementation SCIMetalLayer {
	CGContextRef atlas;
	NSRect lastVisible;
	BOOL failed;
}

+ (BOOL)supported {
	return SharedPipeline().state != nil;
}

- (instancetype)init {
	self = [super init];
	if (!self || ![SCIMetalLayer supported])
		return nil;
	self.device = SharedPipeline().device;
	self.pixelFormat = MTLPixelFormatBGRA8Unorm;
	self.framebufferOnly = NO;
	self.presentsWithTransaction = YES;
	self.opaque = YES;
	self.colorspace = NSColorSpace.sRGBColorSpace.CGColorSpace;
	return self;
}

- (id<MTLCommandQueue>)commandQueue {
	return SharedPipeline().queue;
}

- (void)dealloc {
	CGContextRelease(atlas);
}

- (BOOL)paint:(ScintillaCocoa *)editor inView:(NSView *)view dirty:(NSRect)dirty {
	if (failed)
		return NO;
	const CGFloat scale = view.window.backingScaleFactor;
	const NSRect visible = [view backingAlignedRect:view.visibleRect options:NSAlignAllEdgesOutward];
	const CGSize size = CGSizeMake(visible.size.width * scale, visible.size.height * scale);
	if (size.width <= 0 || size.height <= 0 || size.width > 16384 || size.height > 16384)
		return NO;

	const bool resize = !_viewport || !CGSizeEqualToSize(size, self.drawableSize) || self.contentsScale != scale;
	const bool redraw = resize || !NSEqualRects(visible, lastVisible);
	dirty = redraw ? visible : NSIntersectionRect(visible, [view backingAlignedRect:dirty options:NSAlignAllEdgesOutward]);
	if (NSIsEmptyRect(dirty))
		return YES;
	if (resize) {
		self.contentsScale = scale;
		self.drawableSize = size;
		auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:self.pixelFormat
			width:size.width height:size.height mipmapped:NO];
		desc.storageMode = MTLStorageModePrivate;
		desc.usage = MTLTextureUsageRenderTarget;
		_viewport = [self.device newTextureWithDescriptor:desc];
		CGContextRelease(atlas);
		atlas = CGBitmapContextCreate(nullptr, size.width, size.height, 8, 0, self.colorspace,
			CGBitmapInfo(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
		if (!_viewport || !atlas)
			return NO;
		CGContextTranslateCTM(atlas, 0, size.height);
		CGContextScaleCTM(atlas, scale, -scale);
	}
	self.frame = [view convertRectToLayer:visible];
	auto buffer = [self.commandQueue commandBuffer];
	auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
	pass.colorAttachments[0].texture = _viewport;
	pass.colorAttachments[0].loadAction = redraw ? MTLLoadActionClear : MTLLoadActionLoad;
	pass.colorAttachments[0].storeAction = MTLStoreActionStore;
	auto commands = [buffer renderCommandEncoderWithDescriptor:pass];
	if (!commands)
		return NO;
	MetalSurface surface(atlas, commands, scale, visible);
	const bool painted = editor->SyncPaint(surface, atlas, NSRectToPRectangle(dirty));
	const bool valid = painted && surface.Flush();
	[commands endEncoding];
	if (!valid)
		return NO;

	// A drawable is not preserved between frames. Keep the viewport private
	// and copy it after updating only the invalidated area (e.g. the caret).
	auto drawable = [self nextDrawable];
	auto blit = [buffer blitCommandEncoder];
	if (!blit || !drawable || drawable.texture.width != _viewport.width || drawable.texture.height != _viewport.height) {
		[blit endEncoding];
		return NO;
	}
	[blit copyFromTexture:_viewport toTexture:drawable.texture];
	[blit endEncoding];
	__weak NSView *weakView = view;
	__weak SCIMetalLayer *weakLayer = self;
	[buffer addCompletedHandler:^(id<MTLCommandBuffer> completed) {
		if (completed.status == MTLCommandBufferStatusError) {
			dispatch_async(dispatch_get_main_queue(), ^{
				SCIMetalLayer *layer = weakLayer;
				if (layer && layer.superlayer) {
					layer->failed = YES;
					weakView.needsDisplay = YES;
				}
			});
		}
	}];
	[buffer commit];
	[buffer waitUntilScheduled];
	if (buffer.status == MTLCommandBufferStatusError)
		return NO;
	[drawable present];
	lastVisible = visible;
	return YES;
}

@end
