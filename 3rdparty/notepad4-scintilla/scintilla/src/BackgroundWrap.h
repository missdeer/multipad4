// Scintilla source code edit control
// Copyright 2026. See License.txt for distribution terms.
#pragma once
#include <thread>
#include <objbase.h>

namespace Scintilla::Internal {

struct BackgroundWrapModel final : EditModel {
	Sci::Line TopLineOfMain() const noexcept override { return 0; }
	Point GetVisibleOriginInMain() const noexcept override { return Point(0, 0); }
	Sci::Line LinesOnScreen() const noexcept override { return 0; }
	void OnLineWrapped(Sci::Line, int, int) override {}
};

struct BackgroundWrap final {
	Document *const identity;
	const uint64_t generation;
	const int styleClock;
	const int width;
	const int dpi;
	const Sci::Line first;
	const Sci::Line end;
	BackgroundWrapModel model;
	ViewStyle styles;
	EditView view;
	std::vector<int> heights;
	std::atomic<bool> cancel{false};
	std::atomic<bool> done{false};
	bool success = false;
	std::thread thread;

	BackgroundWrap(const Editor &editor, const ViewStyle &vs, const EditView &sourceView,
		uint64_t version, Sci::Line first_, Sci::Line end_, int width_, int dpi_) :
		identity(editor.pdoc), generation(version), styleClock(editor.pdoc->GetStyleClock()),
		width(width_), dpi(dpi_), first(first_), end(end_), styles(vs), heights(end - first) {
		model.hardwareConcurrency = 1;
		model.pdoc->SetUndoCollection(false);
		model.pdoc->SetDBCSCodePage(editor.pdoc->dbcsCodePage);
		model.pdoc->SetLineEndTypesAllowed(editor.pdoc->GetLineEndTypesActive());
		model.pdoc->cb.SetLineEndTypes(editor.pdoc->GetLineEndTypesActive());
		model.pdoc->tabInChars = editor.pdoc->tabInChars;
		model.pdoc->actualIndentInChars = editor.pdoc->IndentSize();
		model.bidirectional = editor.bidirectional;
		*model.reprs = *editor.reprs;
		const Sci::Position start = editor.pdoc->LineStart(first);
		const Sci::Position length = editor.pdoc->LineStart(end) - start;
		std::string text(length, '\0');
		std::vector<unsigned char> styleBytes(length);
		editor.pdoc->GetCharRange(text.data(), start, length);
		editor.pdoc->GetStyleRange(styleBytes.data(), start, length);
		model.pdoc->InsertString(0, text);
		model.pdoc->cb.EnsureStyleBuffer(true);
		model.pdoc->StartStyling(0);
		model.pdoc->SetStyles(length, styleBytes.data());
		styles.technology = vs.technology;
		view.tabWidthMinimumPixels = sourceView.tabWidthMinimumPixels;
		for (Sci::Line line = first; line < end; line++) {
			heights[line - first] = vs.annotationVisible != Scintilla::AnnotationVisible::Hidden ? editor.pdoc->AnnotationLines(line) : 0;
			if (sourceView.ldTabstops) {
				if (!view.ldTabstops) view.ldTabstops = std::make_unique<LineTabstops>();
				for (int stop = sourceView.ldTabstops->GetNextTabstop(line, 0); stop > 0; stop = sourceView.ldTabstops->GetNextTabstop(line, stop)) {
					view.ldTabstops->AddTabstop(line - first, stop);
				}
			}
		}
	}

	void Start(HWND source) {
		RECT location{};
		GetWindowRect(source, &location);
		const DPI_AWARENESS_CONTEXT awareness = GetThreadDpiAwarenessContext();
		thread = std::thread([this, location, awareness] {
			SetThreadDpiAwarenessContext(awareness);
			const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, location.left, location.top, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			try {
				if (window) {
					ViewStyle workerStyles(styles);
					workerStyles.technology = styles.technology;
					auto surface = Surface::Allocate(styles.technology);
					surface->Init(window);
					surface->SetMode(model.CurrentSurfaceMode());
					if (surface->LogPixelsY() == dpi) {
						workerStyles.Refresh(*surface, model.pdoc->tabInChars);
						LineLayout layout(-1, -1);
						for (Sci::Line line = 0; line < end - first && !cancel.load(std::memory_order_relaxed); line++) {
							const int length = static_cast<int>(model.pdoc->LineStart(line + 1) - model.pdoc->LineStart(line));
							layout.Reset(line, length);
							view.LayoutLine(model, surface.get(), workerStyles, &layout, width, LayoutLineOption::DisablePartialLayout);
							heights[line] += layout.lines;
						}
						success = !cancel.load(std::memory_order_relaxed);
					}
				}
			} catch (...) {
				// A failed snapshot never changes the live line heights; the UI falls back.
			}
			if (window) DestroyWindow(window);
			if (SUCCEEDED(apartment)) CoUninitialize();
			done.store(true, std::memory_order_release);
		});
	}

	~BackgroundWrap() {
		cancel.store(true, std::memory_order_relaxed);
		if (thread.joinable()) thread.join();
	}
};

}
