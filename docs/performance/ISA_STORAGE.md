# Scintilla ISA and storage checks

> Historical baseline. See [the production Highway migration](HIGHWAY.md) for the current paths and measurements.

The [channel assessment](ISA_CHANNELS.md) covers the application, toolchains
and release decision. The SSE4.2 clang-cl and ICX candidates dispatch
long, non-chunked brace matches to AVX2 on capable hosts. All other
Scintilla scans retain their compile-time selection. The AVX2 and AVX-512
builds remain comparison targets.

## Source inventory

The table covers the [Scintilla fork](../../3rdparty/notepad4-scintilla/scintilla)
at MultiPad4 `5d25047` and the generated changes in
[ScintillaStorage.cmake](../../cmake/ScintillaStorage.cmake) and
[ScintillaInstrumentation.cmake](../../cmake/ScintillaInstrumentation.cmake).
An AVX-512 build also defines `NP2_USE_AVX2`. The only active distinct
AVX-512 scan here is the non-chunked brace matcher.

| Source | Baseline and specialized behavior | Storage contract and decision | Coverage |
| --- | --- | --- | --- |
| `include/VectorISA.h` | Compiler builtins or bit operations versus LZCNT, POPCNT, ANDN, BZHI and MOVBE helpers depending on compiler | Keep inline definitions consistent across the target. AVX2 alone does not establish BMI1, BMI2, LZCNT or MOVBE availability. The generated representation lookup no longer depends on a readable four-byte suffix. | Callers below, no forced unsupported instructions |
| `src/CellBuffer.cxx` | Four unaligned 16-byte loads or two 32-byte loads per x64 block. Both AVX-512 experiments remain disabled. | The scanner fills a caller-owned 256-position array, preserves UTF-8 context and returns before overflow. The caller updates the line partitions and per-line state. Reserve the last byte for CRLF lookahead. Compute offsets before adding the document position. | `scintilla_line_index` checks 32/64-bit partitions, every insertion position in `a\r\nb`, CRLF around 16–512 byte boundaries, dense breaks, LS/PS/NEL, undo and redo |
| `src/Document.cxx` | Contiguous and gap scans consume 32 bytes with SSE2 or 64 with AVX2 or AVX-512BW. Chunked storage returns separately using 16-byte SSE2 reads and scalar tails on each span. | The dispatched AVX2 scan loads each side of the gap independently. The original specialized paths can load across the gap within one allocation and discard unrelated bits. An empty SSE2 mask after multiple vectors now skips a potentially oversized shift. | `literal_search` verifies actual storage layout, all gap offsets around vector boundaries, both directions, nesting, ignored styles, CP932 trail bytes across a gap and a leaf, and missing partners |
| `lexlib/WordList.cxx` and `.h` | Scalar byte comparison or AVX2 unsigned compare plus carry and population count | Keep allocation and scan in one translation unit. The AVX2 private copy reserves 32 extra bytes and zeroes 32 bytes from its own terminator. A wrapping subtraction used to misclassify bytes 0xA1–0xFF and could underallocate the pointer array. Index all 223 possible initial bytes above space, adding 516 bytes per list. Retain the upstream 16-bit range limit of 65,535 words. | `literal_search` checks guarded empty and unaligned inputs, mixed and all-high-byte tokens, lowercasing, prefix and abbreviated matches |
| `src/ScintillaBase.cxx` | SSE2 or AVX2 checks adjacent bytes for `://` or `www` candidates | Two unaligned reads, one byte apart, bounded by the current span. Scalar checks use the logical view across spans. Keep style and email filtering. | Existing editor link tests. No isolated URL timing. |
| `src/PositionCache.cxx` | Active ASCII detection uses 16-byte SSE2 blocks plus scalar remainder at every ISA. Both the masked tail and the alternative string-compare loop are disabled. | Copy exactly the supplied character bytes before byte swapping. Empty representation keys map to NUL. | `literal_search` checks 0–4 byte keys against a guard page. `long_line_layout` exercises layout. |
| `src/XPM.cxx`, `include/GraphicUtils.h` | SSE2 premultiplies one pixel at a time. AVX2 converts four and previously discarded the remainder. The eight-pixel AVX-512 code remains disabled. | Load full groups unaligned and reuse the one-pixel loop for 0–3 leftovers. Byte copies avoid four-byte alignment assumptions. GDI and Direct2D both call this conversion. | `literal_search` checks 0–33 pixels with guarded input and unaligned output, canaries, channel order and rounded premultiplication |
| `src/EditView.cxx`, `src/ViewStyle.cxx` | SSE2 versus SSE4 color unpack and blend helpers, or a duplicated double load instead of broadcast | Register values and paired widths within an odd-sized array. Keep compile-time paths. | Editor and layout tests, no per-helper timings |
| `win32/PlatWin.h`, `SurfaceGDI.cxx`, `SurfaceD2D.cxx` | Scalar rectangle and font conversions or AVX conversions of four coordinates. SSE2 or SSE4 color math for fills and gradients. | Use unaligned loads for rectangles, fill/stroke pairs and text metrics. All five consumers see one generated platform header. | `gpu_wakeup`, `gpu_wakeup_gdi` and editor tests exercise surfaces. No full pixel-equivalence claim. |
| `win32/ScintillaWin.cxx` | DBCS folding map initialization uses SSE2 shifts or SSSE3 byte shuffle | Eight entries per unaligned store, exactly 32,768 entries. Keep compile-time selection. | Editor coverage only. Brace tests separately check CP932 character boundaries. |

Binary prefix lookup now requires the end of the query, as linear lookup
does. In a five-word UTF-8 group with `ék()` in the middle, comparing it with
`éC` produced a byte difference of 40, which matched the marker `(` even
though the query had not ended. The regression checks both queries.

No direct macro branches were found in `lexers/`. The keyword implementation
is in `lexlib/`. Standalone upstream `test/` sources are outside the CMake
targets. The generated lexer headers must precede vendor copies in consumers
that instantiate `WordList`.

## Reproduction

Use the repository's MSVC wrappers with `BUILD_TESTING=ON`, or use the
corresponding configured toolchain directory. Compare both
`notepad4_scintilla` and `notepad4_scintilla_tests` when changing layouts.
For each ISA use a separate build directory, identical optimization and IPO
settings and a host that supports the entire executable.

```powershell
$build = "cmake-msvc-build"
$vendor = "3rdparty/notepad4-scintilla/scintilla"
$generated = "$build/framework-compat/notepad4_scintilla"
rg -n 'NP2_USE_AVX(2|512)' "$vendor" --glob '!test/**'
git diff --no-index -- "$vendor/src/CellBuffer.cxx" "$generated/ScintillaCore/CellBuffer.cxx"
git diff --no-index -- "$vendor/lexlib/WordList.cxx" "$generated/Lexlib/WordList.cxx"
ctest --test-dir $build --output-on-failure -R '^(scintilla_line_index|literal_search)$'
& "$build/literal_search_tests.exe" --storage-isa-benchmark
```

The diffs return 1 for expected changes. The benchmark emits one CSV sample
per layout and operation per process. Setup creates a 1 MiB C++ body of
32-byte CRLF lines surrounded by braces. The gap is placed in the middle.
Two distant edits promote the chunked case. Forward and reverse timings
each average eight complete matches. A short edit averages 512 insert/delete
pairs, followed by one 1 MiB insert. The contiguous case edits at the end,
the others in the middle. Compare the **same layout** across builds.
The program checks match positions, resulting bytes and line count. This
measures document operations with undo enabled, excluding clipboard,
window creation, lexing and painting. Keep process order, raw samples and
host metadata with the [channel measurements](ISA_CHANNELS.md).
