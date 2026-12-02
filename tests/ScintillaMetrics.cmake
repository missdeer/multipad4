# Applied only to the Scintilla test variant.
if(name STREQUAL "Editor.cxx")
  string(PREPEND text "#include \"WrapMetrics.h\"\n")
  string(REPLACE "void DoWork() {" "void DoWork() { wrapMetrics::Worker wrapWorker;" text "${text}")
  string(REPLACE "const LockGuard<NativeMutex> guard(mutexRetrieve);" "wrapMetrics::Lock guard(mutexRetrieve);" text "${text}")
  string(REPLACE "!nextIndex.compare_exchange_weak(first, end, std::memory_order_relaxed)" "(wrapMetrics::Count(wrapMetrics::attempts), !nextIndex.compare_exchange_weak(first, end, std::memory_order_relaxed))" text "${text}")
  string(REPLACE "std::array<std::shared_ptr<LineLayout>, maxBatchLines> cachedLayouts;" "wrapMetrics::Count(wrapMetrics::claims); wrapMetrics::Count(wrapMetrics::lines, end - first);\n\t\t\tstd::array<std::shared_ptr<LineLayout>, maxBatchLines> cachedLayouts;" text "${text}")
  string(REPLACE "const size_t index = nextIndex.fetch_add(1, std::memory_order_relaxed);" "wrapMetrics::Count(wrapMetrics::attempts);\n\t\t\tconst size_t index = nextIndex.fetch_add(1, std::memory_order_relaxed);" text "${text}")
  string(REPLACE "\n\t\t\tconst Sci::Line lineNumber = lineToWrap + index;" "\n\t\t\twrapMetrics::Count(wrapMetrics::lines);\n\t\t\tconst Sci::Line lineNumber = lineToWrap + index;" text "${text}")
  string(REPLACE "PTP_WORK work = CreateThreadpoolWork" "const uint64_t setupStart = wrapMetrics::enabled ? wrapMetrics::Now() : 0;\n\t\tPTP_WORK work = CreateThreadpoolWork" text "${text}")
  string(REPLACE "WaitForThreadpoolWorkCallbacks(work, FALSE);" "const uint64_t waitStart = wrapMetrics::enabled ? wrapMetrics::Now() : 0;\n\t\tif (setupStart) wrapMetrics::Count(wrapMetrics::poolSetup, waitStart - setupStart);\n\t\tWaitForThreadpoolWorkCallbacks(work, FALSE);\n\t\tif (waitStart) wrapMetrics::Count(wrapMetrics::poolWait, wrapMetrics::Now() - waitStart);" text "${text}")
endif()
string(PREPEND text "#include \"LexerMetrics.h\"\n")
string(PREPEND text "#include \"LayoutMetrics.h\"\n")
string(REPLACE "cb.GetCharRange(buffer, position, lengthRetrieve);"
"layoutMetrics::Count(layoutMetrics::copied, lengthRetrieve);\n\t\tcb.GetCharRange(buffer, position, lengthRetrieve);" text "${text}")
string(REPLACE "cb.GetStyleRange(buffer, position, lengthRetrieve);"
"layoutMetrics::Count(layoutMetrics::styled, lengthRetrieve);\n\t\tcb.GetStyleRange(buffer, position, lengthRetrieve);" text "${text}")
string(REPLACE "instance->Lex(start, len, styleStart, pdoc);"
"lexerMetrics::Scope metrics(start, len);\n\t\t\tinstance->Lex(start, len, styleStart, pdoc);\n\t\t\tmetrics.Fold();" text "${text}")
string(REPLACE "instance->Fold(start, len, styleStart, pdoc);" "instance->Fold(start, len, styleStart, pdoc);\n\t\t\tmetrics.EndFold();" text "${text}")
string(REPLACE "endStyled = position;" "lexerMetrics::StartStyling(position);\n\tendStyled = position;" text "${text}")
string(REPLACE "enteredStyling++;" "lexerMetrics::Submit(length);\n\tenteredStyling++;" text "${text}")
string(REPLACE "cb.GetCharRange(buffer, position, lengthRetrieve);"
"lexerMetrics::Fetch(position, lengthRetrieve);\n\t\tcb.GetCharRange(buffer, position, lengthRetrieve);" text "${text}")
string(REPLACE "return cbView[position];" "lexerMetrics::Fetch(position, 1);\n\t\treturn cbView[position];" text "${text}")
string(REPLACE "return cbView.CharAt(position);" "lexerMetrics::Fetch(position, 1);\n\t\treturn cbView.CharAt(position);" text "${text}")
string(REPLACE "len = endPos_ - startPos_;" "len = endPos_ - startPos_;\n\tlexerMetrics::Fetch(startPos_, len);" text "${text}")
