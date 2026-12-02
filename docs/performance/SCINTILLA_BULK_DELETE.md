# Scintilla performance 2.1: indexed bulk deletion (#136)

## Decision and scope

Use the existing line index to count removed line boundaries before changing its
offsets. Remove the contiguous partitions once, including UTF-16/32 partitions.
Inspect only the CR/LF and UTF-8 separator fragments at the two endpoints; there
is no deleted-text line-ending scan, including with Unicode line endings enabled.
Keep undo payload collection, style deletion, notifications and save points.
No SIMD kernel or dependency is needed.

Document metadata is dispatched once per batch. State, annotations and tab stops
erase contiguous ranges; annotations still delete from the preceding line.
Markers retain their handles and merge in the original order. Fold levels retain
successive removal semantics, including the last-line header rule. Those two
metadata types still require per-line semantic work when active.

The exhaustive oracle also exposed baseline boundary bugs, fixed here:

* Insertion/undo recognized penultimate NEL/LS/PS even with Unicode endings off.
* Extending CR to CRLF on undo did not recalculate the preceding character-index
  width; deleting LF and following characters could leave the surviving next
  line's character width stale. Merging CR/LF also needs the previous line.
* Deleting between separator fragments could form a new Unicode separator
  without inserting its line boundary.

These are intentional correctness improvements over the baseline, rather than
weakened equivalence assertions. The regression enumerates every byte range of a
29-byte mixed CR/LF/NEL/LS/PS/astral/invalid-UTF-8 fixture for 32/64-bit storage,
Unicode endings on/off and UTF-16/32 indexes on/off. It compares text and line
indexes against fresh reconstruction after deletion, undo and redo, and checks
savepoints and retained styles. Separate tests compare batched metadata with
successive legacy RemoveLine calls and delete across 100,000 lines.

## Reproduction and configuration

Measured on Windows, Intel Core i9-12900HK (14 cores, 20 logical processors),
MSVC 19.44.35228, x64 Release `/O2 /Ob1 /arch:SSE4.2`, default Consolas 96-DPI
Scintilla host. The hidden native Scintilla control uses its default renderer;
selection/Clear, Undo and Redo messages exercise the ordinary editor path.
No mapped-file host is involved: largest input is 8 MiB, below the 300 MiB
mapping threshold. No mapped-path result is claimed.

Starting revision was `57ebc44`; CellBuffer.cxx was unchanged from the issue's
`b6d56157ca7e90b19780fff42384983077b3539a` baseline. Production and test builds
compile the generated ScintillaCore copy through ScintillaInstrumentation.cmake;
the source modification is applied to both, preserving existing transforms.

To build both variants, materialize the old source in the ignored temporary
directory before configuring (PowerShell):

```powershell
New-Item -ItemType Directory -Force tmp, cmake-msvc-build | Out-Null
git show 57ebc44:3rdparty/notepad4-scintilla/scintilla/src/CellBuffer.cxx |
    Set-Content -Encoding utf8 tmp/CellBufferBaseline.cxx
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
1..5 | ForEach-Object {
    & ./cmake-msvc-build/bulk_delete_baseline.exe --bench > "tmp/baseline-$_.csv"
    & ./cmake-msvc-build/bulk_delete_tests.exe --bench > "tmp/optimized-$_.csv"
}
```

The baseline executable overrides CellBuffer with the old object and shares the
same host/library/build settings. It intentionally fails the new correctness
oracle at the pre-existing boundary bugs; use `--bench` for the comparison.

Each process runs nine rounds per scenario; round zero is warmup. Five alternating
baseline/optimized processes yield 40 retained samples per case. Competing agent
builds and benchmarks were held during measurement. All rounds, including warmup,
are in [bulk-delete-results.csv](bulk-delete-results.csv). Times are uninstrumented
wall-clock milliseconds; peak private memory is the process high-water value,
including prior scenarios. No instrumentation is enabled in production.

Corpora are generated in BulkDeleteTests.cpp: (0) 8 MiB + 2 copies of `x`,
(1) 100,002 copies of `alpha beta\r\n`, (2) the literal short two-line control.
Each operation selects everything except the first/last byte, clears, undoes and
redoes, checking resulting lengths. Exhaustive byte correctness is checked
separately outside the benchmark.

## Results

| Workload | Delete median baseline → indexed | Delete p95 baseline → indexed | Undo median baseline → indexed | Redo median baseline → indexed |
|---|---:|---:|---:|---:|
| 8 MiB single line | 8.099 → 0.925 ms | 22.182 → 1.260 ms | 258.898 → 258.996 ms | 7.770 → 0.513 ms |
| 100,000+ lines | 4.928 → 0.143 ms | 5.645 → 0.289 ms | 0.229 → 0.190 ms | 4.806 → 0.069 ms |
| Short two-line control | 0.013 → 0.012 ms | 0.025 → 0.014 ms | 0.013 → 0.012 ms | 0.009 → 0.009 ms |

Peak private memory: baseline 122,339,328 bytes; indexed 121,847,808 bytes. This
small difference is allocator noise, not a storage reduction claim. Large undo
is unchanged and remains dominated by insertion/layout; the improvement removes
redundant deletion work, not undo payload copying or reinsertion costs.

A separate baseline/indexed process pair measured total process CPU using
System.Diagnostics.Process.TotalProcessorTime: 6000.0 / 5812.5 ms. This includes
all nine rounds, text resets, undo/layout and startup, so it is context rather
than an isolated deletion-CPU speedup estimate.

Work counts follow directly from the removed loop and fixture boundaries:
single-line baseline scans 8,388,608 bytes per delete/redo, versus zero indexed
line-ending scan bytes. Multiline baseline scans 1,200,022 bytes and dispatches
100,001 individual line removals; indexed dispatches one batch. Both still copy
the undo payload and maintain styles. Character indexes, when explicitly enabled,
still count code-point widths or remeasure affected surviving boundary lines.
No claim is made that those required character-width scans disappear.

## Validation and remaining limits

The wrapper build and all 58 CTests pass (215.89 seconds), including `bulk_delete`,
`fileio_roundtrip`, `ordinary_search_storage` and `editor_integration`. CI results
are recorded in the PR. Current GitHub release CI has 24 compiler/ISA jobs (nine
MSVC/Clang-CL/oneAPI and fifteen MSYS2 variants) and
`BUILD_TESTING=OFF`, so local CTest is essential.

No visual behavior was changed, and no drag/IME/multi-monitor-DPI interaction was
modified or manually tested. No screenshot is needed for this internal change.
Benchmark tails are from 40 samples, not a statistically strong p99 estimate.
Line-index-only timings and active-marker/fold performance were not isolated;
the recorded end-to-end times include undo copying and normal editor callbacks.
