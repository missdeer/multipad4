#import <Cocoa/Cocoa.h>
#import "ScintillaView.h"
#include "SciLexer.h"
#import "MetalLayer.h"

#include <cstring>
#include <vector>

static void Check(bool success, const char *message) {
	if (!success) {
		fprintf(stderr, "%s\n", message);
		exit(1);
	}
}

static void Display(NSWindow *window) {
	[window displayIfNeeded];
	[NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
}

static SCIMetalLayer *FindMetal(NSView *view) {
	for (CALayer *layer in view.layer.sublayers)
		if ([layer isKindOfClass:SCIMetalLayer.class])
			return (SCIMetalLayer *)layer;
	return nil;
}

static void Save(CGContextRef context, NSString *name) {
	NSString *path = NSProcessInfo.processInfo.environment[@"MULTIPAD4_SCREENSHOT"];
	if (path) {
		CGImageRef image = CGBitmapContextCreateImage(context);
		NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:image];
		CGImageRelease(image);
		Check([[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
			writeToFile:[path stringByAppendingString:name] atomically:YES], "save image");
	}
}

static void Compare(NSView *view, NSString *name, CGFloat lineHeight = 0) {
	SCIMetalLayer *layer = FindMetal(view);
	Check(layer != nil, "Missing Metal layer");
	id<MTLTexture> texture = layer.viewport;
	const size_t w = texture.width, h = texture.height;
	const CGFloat scale = view.window.backingScaleFactor;
	const NSRect rect = view.visibleRect;
	Check(NSEqualRects(layer.frame, [view convertRectToLayer:rect]), "Wrong viewport origin");
	Check(w == rect.size.width * scale && h == rect.size.height * scale, "Wrong viewport size");
	auto buffer = [layer.commandQueue commandBuffer];
	auto output = [layer.device newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared];
	auto blit = [buffer blitCommandEncoder];
	[blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
		sourceSize:MTLSizeMake(w, h, 1) toBuffer:output destinationOffset:0 destinationBytesPerRow:w * 4
		destinationBytesPerImage:w * h * 4];
	[blit endEncoding];
	[buffer commit];
	[buffer waitUntilCompleted];
	Check(buffer.status == MTLCommandBufferStatusCompleted, "GPU readback failed");
	auto bitmap = [&](void *data) {
		return CGBitmapContextCreate(data, w, h, 8, w * 4, layer.colorspace,
			CGBitmapInfo(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
	};
	auto actual = bitmap(output.contents);
	Save(actual, [name stringByAppendingString:@"-metal.png"]);
	CGContextRelease(actual);
	std::vector<uint8_t> expected(w * h * 4);
	auto reference = bitmap(expected.data());
	CGContextTranslateCTM(reference, 0, h);
	CGContextScaleCTM(reference, scale, -scale);
	CGContextTranslateCTM(reference, -rect.origin.x, -rect.origin.y);
	[NSGraphicsContext saveGraphicsState];
	NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:reference flipped:YES];
	[view displayRectIgnoringOpacity:rect inContext:NSGraphicsContext.currentContext];
	[NSGraphicsContext restoreGraphicsState];
	Save(reference, [name stringByAppendingString:@"-quartz.png"]);
	CGContextRelease(reference);
	// Allow small antialiasing and premultiplied alpha rounding differences.
	const auto pixels = static_cast<const uint8_t *>(output.contents);
	if (lineHeight > 0 && NSMinY(rect) < 0) {
		// Both backends share the clipping code. Verify independently that the
		// overscroll strip is opaque and line zero still has visible text.
		const size_t rowBytes = w * 4;
		const size_t first = static_cast<size_t>(-NSMinY(rect) * scale) * rowBytes;
		Check(first + rowBytes <= expected.size() && pixels[3] == 255, "Invalid overscroll strip");
		for (size_t i = 4; i < first; i += 4)
			Check(memcmp(pixels + i, pixels, 4) == 0, "Text above document");
		const size_t lineBytes = static_cast<size_t>(lineHeight * scale) * rowBytes;
		Check(first >= lineBytes && first + lineBytes <= expected.size() &&
			memcmp(pixels, pixels + first, lineBytes) != 0,
			"Missing first line after overscroll");
	}
	size_t differences = 0;
	for (size_t i = 0; i < expected.size(); i++)
		differences += abs(pixels[i] - expected[i]) > 5;
	fprintf(stderr, "%s %zux%zu differences %zu / %zu\n", name.UTF8String, w, h, differences, expected.size());
	Check(differences < expected.size() / 1000, "Metal and Quartz diverged");
}

int main() {
	@autoreleasepool {
		if (!MTLCreateSystemDefaultDevice())
			return 77;
		[NSApplication sharedApplication];
		const NSRect frame = NSMakeRect(0, 0, 640, 320);
		auto window = [[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled
			backing:NSBackingStoreBuffered defer:NO];
		window.releasedWhenClosed = NO;
		auto editor = [[ScintillaView alloc] initWithFrame:frame];
		editor.content.metalEnabled = YES;
		window.contentView = editor;
		[editor message:SCI_SETCODEPAGE wParam:SC_CP_UTF8];
		[editor message:SCI_STYLESETSIZE wParam:STYLE_DEFAULT lParam:16];
		[editor message:SCI_STYLESETFONT wParam:STYLE_DEFAULT lParam:(sptr_t)"Menlo"];
		[editor message:SCI_STYLESETFORE wParam:STYLE_DEFAULT lParam:0x493627];
		[editor message:SCI_STYLESETBACK wParam:STYLE_DEFAULT lParam:0xfffaf7];
		[editor message:SCI_STYLECLEARALL wParam:0];
		[editor message:SCI_STYLESETITALIC wParam:1 lParam:1];
		[editor message:SCI_STYLESETFORE wParam:1 lParam:0x9a3682];
		[editor message:SCI_SETSELECTIONLAYER wParam:SC_LAYER_OVER_TEXT];
		[editor message:SCI_SETELEMENTCOLOUR wParam:SC_ELEMENT_SELECTION_INACTIVE_BACK lParam:0x8056b4fa];
		NSMutableString *text = [NSMutableString stringWithString:@"let greeting = \"你好，MultiPad4 👋\"\n"];
		for (int i = 0; i < 80; i++)
			[text appendFormat:@"let value%d = \"中文 😀 café e\u0301\"\n", i];
		[editor setString:text];
		[editor message:SCI_STARTSTYLING wParam:0];
		[editor message:SCI_SETSTYLING wParam:3 lParam:1];
		[editor message:SCI_SETSEL wParam:4 lParam:12];
		[window center];
		[window orderFront:nil];
		Display(window);
		Compare(editor.content, @"-initial");
		// Simulate the document coordinates AppKit exposes during elastic
		// scrolling. Exactly one line above the document used to hit line -1.
		const CGFloat lineHeight = [editor message:SCI_TEXTHEIGHT wParam:0];
		NSClipView *clip = editor.scrollView.contentView;
		clip.contentInsets = NSEdgeInsetsMake(3 * lineHeight, 0, 0, 0);
		for (int lines : {1, 3}) {
			const CGFloat distance = lines * lineHeight;
			[clip scrollToPoint:NSMakePoint(0, -distance)];
			Display(window);
			Check(NSMinY(clip.bounds) == -distance, "Negative scroll origin");
			Compare(editor.content, [NSString stringWithFormat:@"-overscroll-%d", lines], lineHeight);
		}
		clip.contentInsets = NSEdgeInsetsMake(0, 0, 0, 0);
		[clip scrollToPoint:NSZeroPoint];
		Display(window);
		Check(NSMinY(editor.content.visibleRect) == 0, "Return to document origin");
		Compare(editor.content, @"-bounce");
		[editor message:SCI_SETSEL wParam:0 lParam:3];
		Display(window);
		Compare(editor.content, @"-selection");
		[editor message:SCI_INDICSETSTYLE wParam:8 lParam:INDIC_ROUNDBOX];
		[editor message:SCI_INDICSETFORE wParam:8 lParam:0xff8020];
		[editor message:SCI_SETINDICATORCURRENT wParam:8];
		[editor message:SCI_INDICATORFILLRANGE wParam:4 lParam:8];
		[editor.content setMarkedText:@"测试" selectedRange:NSMakeRange(2, 0)
			replacementRange:NSMakeRange(NSNotFound, 0)];
		Check(editor.content.hasMarkedText, "IME composition");
		Display(window);
		Compare(editor.content, @"-marked");
		editor.content.metalEnabled = NO;
		Display(window);
		Check(!FindMetal(editor.content) && editor.content.hasMarkedText, "Quartz switch lost composition or kept Metal");
		editor.content.metalEnabled = YES;
		Display(window);
		Check(editor.content.hasMarkedText, "Metal switch lost composition");
		Compare(editor.content, @"-switched");
		[editor.content unmarkText];
		Check(!editor.content.hasMarkedText, "IME commit");
		auto mouse = [&](NSEventType type, CGFloat x) {
			const NSPoint pt = [editor.content convertPoint:NSMakePoint(x, 30) toView:nil];
			return [NSEvent mouseEventWithType:type location:pt modifierFlags:0
				timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
				context:nil eventNumber:1 clickCount:1 pressure:1];
		};
		[editor.content mouseDown:mouse(NSEventTypeLeftMouseDown, 10)];
		[editor.content mouseDragged:mouse(NSEventTypeLeftMouseDragged, 115)];
		[editor.content mouseUp:mouse(NSEventTypeLeftMouseUp, 115)];
		Check(editor.selectedRange.length > 0, "Drag selection");
		Display(window);
		Compare(editor.content, @"-drag");
		[editor message:SCI_SETFIRSTVISIBLELINE wParam:30];
		Display(window);
		Check(NSMinY(editor.content.visibleRect) > 0, "scroll");
		Compare(editor.content, @"-scrolled");
		NSBitmapImageRep *snap = [editor bitmapImageRepForCachingDisplayInRect:editor.bounds];
		[editor cacheDisplayInRect:editor.bounds toBitmapImageRep:snap];
		Check([snap colorAtX:snap.pixelsWide/2 y:snap.pixelsHigh/2].alphaComponent == 1, "Empty bitmap snapshot");
		[window setContentSize:NSMakeSize(500, 270)];
		Display(window);
		Compare(editor.content, @"-resized");
		[editor message:SCI_SETXOFFSET wParam:80];
		Display(window);
		Check(NSMinX(editor.content.visibleRect) > 0, "Horizontal scroll");
		Compare(editor.content, @"-horizontal");
		[editor message:SCI_SETZOOM wParam:130];
		Display(window);
		Compare(editor.content, @"-zoom");
		auto other = [[ScintillaView alloc] initWithFrame:editor.frame];
		other.content.metalEnabled = YES;
		window.contentView = other;
		[other setString:@"独立文档"];
		Display(window);
		Check(!FindMetal(editor.content), "Detached editor kept Metal resources");
		Compare(other.content, @"-other");
		window.contentView = editor;
		Display(window);
		Check([editor.string containsString:@"MultiPad4"] && [other.string isEqualToString:@"独立文档"], "Editor isolation");
		Compare(editor.content, @"-restored");
		// A style boundary after a long monospaced run must agree with Core Text's
		// width for the whole run, even when each glyph advances a fractional point.
		window.contentView = other;
		[other message:SCI_SETCODEPAGE wParam:SC_CP_UTF8];
		[other message:SCI_STYLESETFONT wParam:STYLE_DEFAULT lParam:(sptr_t)"Menlo"];
		[other message:SCI_STYLESETSIZE wParam:STYLE_DEFAULT lParam:14];
		[other message:SCI_STYLECLEARALL wParam:0];
		[other message:SCI_STYLESETFORE wParam:SCE_CMAKE_COMMANDS lParam:0x0080ff];
		[other message:SCI_STYLESETFORE wParam:SCE_CMAKE_OPERATOR lParam:0xb000b0];
		[other message:SCI_SETLEXER wParam:SCLEX_CMAKE];
		[other message:SCI_SETKEYWORDS wParam:1 lParam:(sptr_t)
			"target_include_directories( target_compile_definitions( target_compile_options( target_link_libraries("];
		[other setString:@"target_include_directories(multipad4 PRIVATE src)\n"
			@"target_compile_definitions(multipad4 PRIVATE TEST)\n"
			@"target_compile_options(multipad4 PRIVATE -Wall)\n"
			@"target_link_libraries(multipad4 PRIVATE editor)\n"];
		[other message:SCI_COLOURISE wParam:0 lParam:-1];
		constexpr char command[] = "target_include_directories";
		constexpr size_t paren = sizeof(command) - 1;
		Check([other message:SCI_GETSTYLEINDEXAT wParam:paren-1] == SCE_CMAKE_COMMANDS &&
			[other message:SCI_GETSTYLEINDEXAT wParam:paren] == SCE_CMAKE_OPERATOR, "CMake style boundary");
		for (int zoom : {100, 125, 150}) {
			[other message:SCI_SETZOOM wParam:zoom];
			Display(window);
			Compare(other.content, [NSString stringWithFormat:@"-cmake-%d", zoom]);
			const int width = [other message:SCI_TEXTWIDTH wParam:SCE_CMAKE_COMMANDS lParam:(sptr_t)command];
			const int advance = [other message:SCI_POINTXFROMPOSITION wParam:0 lParam:paren] -
				[other message:SCI_POINTXFROMPOSITION wParam:0 lParam:0];
			fprintf(stderr, "CMake %d%%: width %d pt, parenthesis at %d pt\n", zoom, width, advance);
			Check(abs(width - advance) <= 1, "CMake command and parenthesis misaligned");
		}
		[window close];
	}
}
