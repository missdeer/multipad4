# ISA benchmark

For the [Highway ASCII comparison](../../docs/performance/ISA_HIGHWAY_ASCII.md),
use the main project's SSE4.2 `simd_tests` target. It shares the corpus below
and runs on the baseline without requiring AVX2.

## Standalone paired builds

MSVC Windows x64 only. This is a reproducible experiment, not an application
dependency. It needs AVX2/FMA/BMI1/BMI2/LZCNT/MOVBE and OS vector state and fails
before executing the AVX2 variant when those capabilities are absent.

From the repository root, create `tools/isa-benchmark/cmake-msvc-build`, then use
the repository wrappers from `tools/isa-benchmark`:

```powershell
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
.\cmake-msvc-build\boundariesAvx.exe
.\cmake-msvc-build\isa_benchmark.exe > samples.csv
```

The wrapper defaults to RelWithDebInfo. For the Release comparison, set
CMAKE_BUILD_TYPE to Release in the task-local cache and rebuild through the same
wrapper. Compilation emits annotated assembly under the build's Sse/Avx folders.
The MSVC STL search calls and isolated kernel instructions can be inspected there.
No new production kernel is implemented by this tool.

The application runner uses the existing #182 UI controller and private-desktop
helper, published in [the reproduction comment](https://github.com/missdeer/multipad4/issues/182#issuecomment-7432763223).
Place those unchanged helpers in `tmp/previous-probes`. The exact corpus recipes
and alternating order are in RunApplicationBenchmarks.py. Its artifact and
source/object freshness admission requires the manifests recorded with the
experiment; see docs/performance/ISA_ASSESSMENT.md and the archived rejected EOL
patch. Keep baseline switch edits confined to the dedicated worktree, snapshot
them, and touch restored C++ sources before rebuilding to avoid stale objects.

All C++ checks throw on failure even in Release/NDEBUG. The Python controller
refuses optimized Python so its assertions cannot be disabled. Timings must run
without concurrent compilers, tests or other benchmarks. Hardware/cache/frequency
conditions and the exact limits are recorded in the assessment.
