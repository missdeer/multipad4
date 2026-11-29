// Scintilla source code edit control
/** @file CallTip.cxx
 ** Code for displaying call tips.
 **/
// Copyright 1998-2001 by Neil Hodgson <neilh@scintilla.org>
// The License.txt file describes the conditions under which this software may be distributed.

#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cmath>

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <algorithm>
#include <memory>

#include "ScintillaTypes.h"

#include "Debugging.h"
#include "Geometry.h"
#include "Platform.h"

#include "Position.h"
#include "CallTip.h"
#include "PopupText.h"

using namespace Scintilla;
using namespace Scintilla::Internal;

size_t Chunk::Length() const noexcept {
	return end - start;
}

namespace {

// Grey on white
constexpr ColourRGBA colourTextAndArrow(0x80, 0x80, 0x80);
constexpr ColourRGBA colourBackground(white);

constexpr ColourRGBA silver(0xc0, 0xc0, 0xc0);

}

CallTip::CallTip() noexcept {
	wCallTip = {};
	inCallTipMode = false;
	posStartCallTip = 0;
	rectUp = PRectangle(0, 0, 0, 0);
	rectDown = PRectangle(0, 0, 0, 0);
	lineHeight = 1;
	offsetMain = 0;
	offsetText = 0;
	tabSize = 0;
	above = false;
	useStyleCallTip = false;    // for backwards compatibility

	insetX = 5;
	widthArrow = 14;
	borderHeight = 2; // Extra line for border and an empty line at top and bottom.
	verticalOffset = 1;
	innerMarginX = 12;
	innerMarginY = 10;

	colourBG = colourBackground;
	colourUnSel = colourTextAndArrow;

	colourSel = ColourRGBA(0, 0, 0x80);
	colourShade = black;
	colourLight = silver;
	clickPlace = 0;
}

CallTip::~CallTip() {
	wCallTip.Destroy();
}

// We ignore tabs unless a tab width has been set.
bool CallTip::IsTabCharacter(char ch) const noexcept {
	return (tabSize > 0) && (ch == '\t');
}

int CallTip::NextTabPos(int x) const noexcept {
	if (tabSize > 0) {              // paranoia... not called unless this is true
		x -= offsetText;                // position relative to text
		x = (x + tabSize) / tabSize;  // tab "number"
		return tabSize * x + offsetText;  // position of next tab
	}
	return x + 1;                 // arbitrary
}

namespace {

// Although this test includes 0, we should never see a \0 character.
constexpr bool IsArrowCharacter(char ch) noexcept {
	return (ch == 0) || (ch == '\001') || (ch == '\002');
}

void DrawArrow(Surface *surface, const PRectangle &rc, bool upArrow, ColourRGBA colourBG, ColourRGBA colourUnSel) {
	surface->FillRectangle(rc, colourBG);
	const PRectangle rcClientInner = Clamp(rc.Inset(1), Edge::right, rc.right - 2);
	surface->FillRectangle(rcClientInner, colourUnSel);

	const XYPOSITION width = std::floor(rcClientInner.Width());
	const XYPOSITION halfWidth = std::floor(width / 2) - 1;
	const XYPOSITION quarterWidth = std::floor(halfWidth / 2);
	const XYPOSITION centreX = rcClientInner.left + width / 2;
	const XYPOSITION centreY = std::floor((rcClientInner.top + rcClientInner.bottom) / 2);

	constexpr XYPOSITION pixelMove = 0.0f;
	if (upArrow) {      // Up arrow
		const Point pts[] = {
			Point(centreX - halfWidth + pixelMove, centreY + quarterWidth + 0.5f),
			Point(centreX + halfWidth + pixelMove, centreY + quarterWidth + 0.5f),
			Point(centreX + pixelMove, centreY - halfWidth + quarterWidth + 0.5f),
		};
		surface->Polygon(pts, std::size(pts), FillStroke(colourBG));
	} else {            // Down arrow
		const Point pts[] = {
			Point(centreX - halfWidth + pixelMove, centreY - quarterWidth + 0.5f),
			Point(centreX + halfWidth + pixelMove, centreY - quarterWidth + 0.5f),
			Point(centreX + pixelMove, centreY + halfWidth - quarterWidth + 0.5f),
		};
		surface->Polygon(pts, std::size(pts), FillStroke(colourBG));
	}
}

}

// Draw a section of the call tip that does not include \n in one colour.
// The text may include tabs or arrow characters.
int CallTip::DrawChunk(Surface *surface, int x, std::string_view sv,
	int ytext, PRectangle rcClient, bool asHighlight, bool draw) {

	if (sv.empty()) {
		return x;
	}

	// Divide the text into sections that are all text, or that are
	// single arrows or single tab characters (if tabSize > 0).
	// Start with single element 0 to simplify append checks.
	std::vector<size_t> ends(1);
	for (size_t i = 0; i < sv.length(); i++) {
		if (IsArrowCharacter(sv[i]) || IsTabCharacter(sv[i])) {
			if (ends.back() != i) {
				ends.push_back(i);
			}
			ends.push_back(i + 1);
		}
	}
	if (ends.back() != sv.length()) {
		ends.push_back(sv.length());
	}
	ends.erase(ends.begin());	// Remove initial 0.

	size_t startSeg = 0;
	for (const size_t endSeg : ends) {
		assert(endSeg > 0);
		int xEnd;
		if (IsArrowCharacter(sv[startSeg])) {
			xEnd = x + widthArrow;
			const bool upArrow = sv[startSeg] == '\001';
			rcClient.left = static_cast<XYPOSITION>(x);
			rcClient.right = static_cast<XYPOSITION>(xEnd);
			if (draw) {
				DrawArrow(surface, rcClient, upArrow, colourBG, colourUnSel);
			}
			offsetMain = xEnd;
			if (upArrow) {
				rectUp = rcClient;
			} else {
				rectDown = rcClient;
			}
		} else if (IsTabCharacter(sv[startSeg])) {
			xEnd = NextTabPos(x);
		} else {
			const std::string_view segText = sv.substr(startSeg, endSeg - startSeg);
			xEnd = x + static_cast<int>(std::lround(surface->WidthText(font.get(), segText)));
			if (draw) {
				rcClient.left = static_cast<XYPOSITION>(x);
				rcClient.right = static_cast<XYPOSITION>(xEnd);
				surface->DrawTextTransparent(rcClient, font.get(), static_cast<XYPOSITION>(ytext),
					segText, asHighlight ? colourSel : colourUnSel);
			}
		}
		x = xEnd;
		startSeg = endSeg;
	}
	return x;
}

int CallTip::PaintContents(Surface *surfaceWindow, bool draw) {
	const PRectangle rcClientPos = wCallTip.GetClientPosition();
	const PRectangle rcClientSize(0.0f, 0.0f, rcClientPos.right - rcClientPos.left,
		rcClientPos.bottom - rcClientPos.top);
	PRectangle rcClient = rcClientSize.Deflate(1 + innerMarginX, 1 + innerMarginY);

	const FontMetrics metrics = surfaceWindow->Metrics(font.get());
	// To make a nice small call tip window, it is only sized to fit most normal characters without accents
	const int ascent = static_cast<int>(std::lround(metrics.ascent - metrics.internalLeading));

	// For each line...
	// Draw the definition in three parts: before highlight, highlighted, after highlight
	int ytext = static_cast<int>(rcClient.top) + ascent + 1;
	rcClient.bottom = ytext + metrics.descent + 1;
	std::string_view remaining(val);
	int maxWidth = 0;

	size_t lineStart = 0, richIndex = 0;
	bool inlineCode = false, strong = false;
	while (richText ? richIndex < richLines.size() : !remaining.empty()) {
		const auto chunkVal = richText ? std::string_view(val).substr(richLines[richIndex].start, richLines[richIndex].length)
			: remaining.substr(0, remaining.find_first_of('\n'));
		if (richText) lineStart = richLines[richIndex].start;
		if (!richText) {
			remaining.remove_prefix(chunkVal.length());
			if (!remaining.empty()) {
				remaining.remove_prefix(1);	// Skip \n
			}
		}

		const Chunk chunkLine(lineStart, lineStart + chunkVal.length());
		Chunk chunkHighlight(
			std::clamp(highlight.start, chunkLine.start, chunkLine.end),
			std::clamp(highlight.end, chunkLine.start, chunkLine.end)
		);
		chunkHighlight.start -= lineStart;
		chunkHighlight.end -= lineStart;

		const int top = ytext - ascent - 1;
		rcClient.top = top;

		int x = offsetText;     // start each line at this inset
		if (richText) {
			const auto &line = richLines[richIndex];
			if (draw && line.rule) {
				surfaceWindow->FillRectangle(PRectangle(x, top + lineHeight / 2, rcClientSize.right - insetX - innerMarginX, top + lineHeight / 2 + 1), colourUnSel.MixedWith(colourBG).MixedWith(colourBG));
			} else if (!line.rule) {
				if (richIndex == 0 || richLines[richIndex - 1].start + richLines[richIndex - 1].length != line.start)
					inlineCode = strong = false;
				for (size_t at = 0; at < chunkVal.size();) {
					if (!line.code && chunkVal[at] == '`') { inlineCode = !inlineCode; ++at; continue; }
					if (!line.code && chunkVal.substr(at).starts_with("**")) { strong = !strong; at += 2; continue; }
					const auto token = PopupText::Next(chunkVal.substr(at));
					const auto text = chunkVal.substr(at, token.length);
					const auto saved = colourUnSel;
					const bool selected = lineStart + at < highlight.end && lineStart + at + token.length > highlight.start;
					if (richColours && (line.code || inlineCode)) colourUnSel = PopupText::Ink(token.kind, saved, colourBG);
					const auto regular = font;
					if (strong && boldFont) font = boldFont;
					const int right = x + static_cast<int>(std::lround(surfaceWindow->WidthText(font.get(), text)));
					if (draw && (inlineCode || selected)) surfaceWindow->FillRectangle(PRectangle(x, top, right, top + lineHeight), saved.MixedWith(colourBG).MixedWith(colourBG).MixedWith(colourBG));
					x = DrawChunk(surfaceWindow, x, text, ytext, rcClient, false, draw);
					font = regular;
					colourUnSel = saved;
					at += token.length;
				}
			}
		} else {

		x = DrawChunk(surfaceWindow, x,
			chunkVal.substr(0, chunkHighlight.start),
			ytext, rcClient, false, draw);
		x = DrawChunk(surfaceWindow, x,
			chunkVal.substr(chunkHighlight.start, chunkHighlight.Length()),
			ytext, rcClient, true, draw);
		x = DrawChunk(surfaceWindow, x,
			chunkVal.substr(chunkHighlight.end),
			ytext, rcClient, false, draw);
		}

		ytext += lineHeight;
		rcClient.bottom += lineHeight;
		maxWidth = std::max(maxWidth, x);
		lineStart += chunkVal.length() + 1;
		++richIndex;
	}
	return maxWidth;
}

void CallTip::PaintCT(Surface *surfaceWindow) {
	if (val.empty())
		return;
	const PRectangle rcClientPos = wCallTip.GetClientPosition();
	const PRectangle rcClientSize(0.0f, 0.0f, rcClientPos.right - rcClientPos.left,
		rcClientPos.bottom - rcClientPos.top);
	const PRectangle rcClient(1.0f, 1.0f, rcClientSize.right - 1, rcClientSize.bottom - 1);

	surfaceWindow->FillRectangle(rcClient, colourBG);

	offsetMain = insetX;    // initial alignment assuming no arrows
	offsetText = insetX + innerMarginX;
	PaintContents(surfaceWindow, true);

#if !defined(__APPLE__) && !PLAT_CURSES
	// OSX doesn't put borders on "help tags"
	// Draw a raised border around the edges of the window
	constexpr XYPOSITION border = 1.0f;
	if (richText) {
		const auto edge = colourUnSel.MixedWith(colourBG).MixedWith(colourBG).MixedWith(colourBG);
		for (const auto side : {Edge::left, Edge::right, Edge::top, Edge::bottom})
			surfaceWindow->FillRectangle(Side(rcClientSize, side, border), edge);
		return;
	}
	surfaceWindow->FillRectangle(Side(rcClientSize, Edge::left, border), colourLight);
	surfaceWindow->FillRectangle(Side(rcClientSize, Edge::right, border), colourShade);
	surfaceWindow->FillRectangle(Side(rcClientSize, Edge::bottom, border), colourShade);
	surfaceWindow->FillRectangle(Side(rcClientSize, Edge::top, border), colourLight);
#endif
}

void CallTip::MouseClick(Point pt) noexcept {
	clickPlace = 0;
	if (rectUp.Contains(pt))
		clickPlace = 1;
	if (rectDown.Contains(pt))
		clickPlace = 2;
}

PRectangle CallTip::CallTipStart(Sci::Position pos, Point pt, int textHeight, const char *defn,
	Surface *surfaceMeasure, const std::shared_ptr<Font> &font_) {
	clickPlace = 0;
	val = defn;
	highlight = Chunk();
	inCallTipMode = true;
	posStartCallTip = pos;
	font = font_;
	const FontMetrics metrics = surfaceMeasure->Metrics(font.get());
	// Look for multiple lines in the text
	// Only support \n here - simply means container must avoid \r!
	int numLines = 1 + static_cast<int>(std::count(val.begin(), val.end(), '\n'));
	rectUp = PRectangle(0, 0, 0, 0);
	rectDown = PRectangle(0, 0, 0, 0);
	offsetMain = insetX;            // changed to right edge of any arrows
	offsetText = insetX + innerMarginX;
	lineHeight = static_cast<int>(std::lround(metrics.height));
	richLines.clear();
	if (richText) {
		lineHeight += std::max(2, lineHeight / 6);
		const auto maxWidth = std::min(wrapWidth, static_cast<int>(surfaceMeasure->WidthText(font.get(), "M") * 88));
		bool code = false;
		for (size_t start = 0; start < val.size();) {
			const auto end = val.find('\n', start);
			const auto length = (end == std::string::npos ? val.size() : end) - start;
			auto text = std::string_view(val).substr(start, length);
			// shortcut: fenced code, inline code, emphasis and rules; add other Markdown constructs when needed.
			if (text.starts_with("```")) {
				code = !code;
				if (!richLines.empty() && start + length + 1 < val.size()) richLines.push_back({start, 0, false, true});
			}
			else if (text == "---" || text == "***") richLines.push_back({start, 0, false, true});
			else {
				if (text.empty()) richLines.push_back({start, 0, code, false});
				std::vector<XYPOSITION> positions(text.size());
				if (!text.empty()) surfaceMeasure->MeasureWidths(font.get(), text, positions.data());
				while (!text.empty()) {
					const auto offset = length - text.size();
					const auto limit = maxWidth + (offset ? positions[offset - 1] : 0);
					size_t count = static_cast<size_t>(std::upper_bound(positions.begin() + offset, positions.end(), limit) - positions.begin()) - offset;
					if (count < text.size()) {
						while (count > 0 && count < text.size() && (static_cast<unsigned char>(text[count]) & 0xc0) == 0x80) --count;
						if (!count) { count = 1; while (count < text.size() && (static_cast<unsigned char>(text[count]) & 0xc0) == 0x80) ++count; }
						const auto space = text.rfind(' ', count - 1);
						if (space != std::string_view::npos) count = space + 1;
						if (count > 1 && count < text.size() && text[count - 1] == '*' && text[count] == '*') --count;
					}
					richLines.push_back({static_cast<size_t>(text.data() - val.data()), count, code, false});
					text.remove_prefix(count);
				}
			}
			start += length + 1;
		}
		numLines = static_cast<int>(richLines.size());
	}
#if !PLAT_CURSES
	widthArrow = lineHeight * 9 / 10;
#endif
	const int width = PaintContents(surfaceMeasure, false) + insetX + innerMarginX;

	// The returned
	// rectangle is aligned to the right edge of the last arrow encountered in
	// the tip text, else to the tip text left edge.
	const int height = lineHeight * numLines - static_cast<int>(metrics.internalLeading) + borderHeight * 2 + innerMarginY*2;
	if (above) {
		return PRectangle(pt.x - offsetMain, pt.y - verticalOffset - height, pt.x + width - offsetMain, pt.y - verticalOffset);
	} else {
		return PRectangle(pt.x - offsetMain, pt.y + verticalOffset + textHeight, pt.x + width - offsetMain, pt.y + verticalOffset + textHeight + height);
	}
}

void CallTip::CallTipCancel() noexcept {
	inCallTipMode = false;
	if (wCallTip.Created()) {
		wCallTip.Destroy();
	}
}

void CallTip::SetHighlight(size_t start, size_t end) noexcept {
	// Avoid flashing by checking something has really changed
	if ((start != highlight.start) || (end != highlight.end)) {
		highlight.start = start;
		highlight.end = (end > start) ? end : start;
		if (wCallTip.Created()) {
			wCallTip.InvalidateAll();
		}
	}
}

// Set the tab size (sizes > 0 enable the use of tabs). This also enables the
// use of the StyleCallTip.
void CallTip::SetTabSize(int tabSz) noexcept {
	tabSize = tabSz;
	useStyleCallTip = true;
}

// Set the calltip position, below the text by default or if above is false
// else above the text.
void CallTip::SetPosition(bool aboveText) noexcept {
	above = aboveText;
}

// It might be better to have two access functions for this and to use
// them for all settings of colours.
void CallTip::SetForeBack(ColourRGBA fore, ColourRGBA back) noexcept {
	colourBG = back;
	colourUnSel = fore;
}
