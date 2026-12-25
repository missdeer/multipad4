# x64 release candidates and ISA comparison (#310)

## Decision

Keep the tag workflow on the existing 24 dedicated builds. Do not change
the SSE4.2 floor, choose an update channel by CPU vendor or advertise an
Intel speed advantage. Retain [production UTF-8 dispatch](ISA_UTF8_DISPATCH.md)
and the existing ASCII and EOL scanners. The [Highway experiment](ISA_HIGHWAY_ASCII.md)
still links only into the test host. A faster dedicated scan does not
establish a faster general editor. The [Scintilla audit](ISA_STORAGE.md)
lists storage and inline assumptions, fixes and layout tests separately.

## Application inventory

The source paths below are relative to `src/`. The reference editor is
`3rdparty/notepad4/src`. This inventory supplements the
[previous paired trials and assembly](ISA_ASSESSMENT.md).

| Operation | Current paths and contract | Decision and coverage |
| --- | --- | --- |
| `SimdText.cpp` ASCII | `CheckUTF7` uses SSE, AVX2 or AVX-512 blocks. `IsAscii` sends complete multiples of 64, then copies the remainder to a zero-filled 64-byte array. | Keep the existing implementation. The Highway comparison regressed on some compilers. The protected-page scalar oracle runs against each generated, supported target. |
| EOL | SSE, AVX2 and AVX-512 count CR, LF and CRLF. Lookahead and line counts must survive a split pair, mixed endings and ties. | Retain baseline. Prior EOL-only changes varied in sign at first paint. The current end-to-end comparison changes the ISA of the entire application, so isolate the EOL stage before attributing any difference. |
| UTF-8 | The separately compiled AVX2 object needs AVX/FMA, XSAVE/OSXSAVE, BMI1/2 and active XMM/YMM state. Eligible chunks are 128 bytes through 16 MiB, with the next chunk beginning at a code point. | Keep this guard. The strict Windows oracle covers incomplete sequences, invalid bytes, empty ranges, seams and fallback. Direct AVX2 tests first check host support. |
| UTF-16 | Count zero bytes by parity, then run the per-ISA Latin heuristic on at most 4 KiB with 64 bytes of private padding. | Keep the heuristic. Sub-microsecond opportunity in earlier trials. Test both endiannesses and inaccessible tails. |
| Indentation | Up to 1 MiB, scalar line traversal, SIMD voting for spaces and tabs. AVX2 builds enlarge the private vote array. | Keep layout tied to its implementation. Earlier AVX2 results did not justify dispatch. Protected tails, split positions, spaces, CR and tabs are covered. |
| `SimdGraphics.cpp` | Bitmap blending handles four pixels with AVX2 or two with SSE4 plus leftovers. The disabled AVX-512 path assumes complete groups of eight. Merge, tag narrowing and contrast retain narrower code. | Leave disabled branches off. Compare 1–17 pixel widths at three heights and varied alpha against per-channel arithmetic. Prior toolbar results do not establish an end-user benefit. |
| Lexers and plugins | No direct `NP2_USE_AVX2` or `NP2_USE_AVX512` branches in the lexer catalogue or plugin sources. Vector helpers and compiler flags still matter. | Keep whole-program flags at baseline, keep the lexer word-table allocation with its scanner and verify all nine DLLs in the installed package. |

## Release and diagnostics

- A normal build leaves `MULTIPAD4_RELEASE_TOOLCHAIN` empty. Manual
  Windows Build dispatch with `specialized=true` adds AVX2 and AVX512.
  The diagnostic job logs generated, CPU/OS-available and skipped targets.
  The dedicated checks run only when the host advertises the required state.
- For a candidate build, use Release and `MULTIPAD4_SIMD=SSE4.2`.
  Set `MULTIPAD4_RELEASE_TOOLCHAIN=x64` for clang-cl or `x64-intel` for ICX.
  CMake rejects mismatched toolchains and higher baselines. Include
  `libmmd.dll` and `svml_dispmd.dll` from that ICX installation.
  Retain the Windows VC++ x64 runtime prerequisite.
- The candidate validation job downloads exactly two named artifacts.
  Cross-check the embedded channel, members, configuration, SHA-256
  sidecars and 24 aliases. The archive list excludes test fixtures.
  Start each extracted app in its own portable folder with only Windows
  directories on PATH. Confirm all nine plugins, edit a Unicode-path file,
  save it without changing its line ending and close. This limits lookup
  paths but the hosted runner still has development tools installed.
- Follow the [migration, rollback and retirement procedure](ISA_UPGRADE.md).
  Leave the repository variable `MULTIPAD4_RELEASE_MODE` unset pending
  native baseline and cross-vendor comparisons, clean Windows deployment,
  live upgrade verification and review of any unexplained regressions.
  The value `channels` selects the two approved packages plus 24 copies
  on subsequent tag pushes. Never drop channel names already shipped.

From the repository root with fresh staging directories:

```powershell
python tools/release_packages.py cmake-clang-cl-build tmp/channels/channel-clang-cl --pack clang-cl
python tools/release_packages.py cmake-oneapi-build tmp/channels/channel-oneapi --pack oneapi
python tools/release_packages.py tmp/channels tmp/assets
python tests/ReleasePackageTests.py tmp/channels
python tools/smoke_package.py tmp/assets/multipad4-x64.zip
python tools/smoke_package.py tmp/assets/multipad4-x64-intel.zip
```

## Measuring

Use a dedicated desktop without other editors or build tasks. Compile
each variant with the same Release optimization and IPO settings and
`BUILD_TESTING=ON`. Keep each build tree, plugins and runtime DLLs together.
For diagnostic variants, create `package.zip` in the build root with the same
member list as `release_packages.members(toolchain)`. Use trusted local
archives and execute only variants supported by the machine. Run
`simd_tests` first for the guarded checks and Highway target report, then
specify each measured build as `directory=archive` or just `directory`.

```powershell
python tools/isa-benchmark/MeasureChannels.py tmp/results.csv cmake-clang-cl-build=tmp/assets/multipad4-x64.zip cmake-oneapi-build=tmp/assets/multipad4-x64-intel.zip tmp/isa/cmake-clang-cl-build tmp/isa/cmake-oneapi-build
```

Each of six rounds rotates or reverses the process order. The first
128-byte UTF-8 call includes detection. Subsequent batches exercise short
sizes and the 1 and 16 MiB corpora from `Corpus.h`. Storage tests time
checked document insertion, local edits and both brace directions.
The 32 MiB ASCII and mixed UTF-8 reads use the previous `needle` recipe.
Each process performs five measured pairs after warm-up. The editor clock
includes document creation through synchronous redraw. Startup measures
process creation to discovering the file in a Scintilla window and plugin
log. The poll interval is 10 ms. EXE readiness excludes extraction. Timings
are warm-cache microseconds. Peak working set covers each process, including
setup, validation and all its samples. The measurements do not cover
physical display latency, OS clipboard transfer, IME or monitor changes.
