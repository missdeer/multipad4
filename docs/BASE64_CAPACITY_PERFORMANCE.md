# Base64 output capacity (#209)

The Base64 plugin now reserves its encoded output size and a decoded-output upper
bound before running the existing conversion loops. Encode uses quotient and
remainder before multiplication and rejects output beyond `string::max_size()`;
decode computes `floor(3*n/4)` without multiplying the full input length.
Alphabet, padding, whitespace, validation, encoding conversion and transactional
selection replacement are unchanged. No SIMD, dependency or Hex changes.

The decode estimate includes whitespace and padding, so whitespace-heavy inputs
can reserve substantially more memory than the decoded result needs. This avoids
an additional scan; a valid-digit pre-scan prototype was measured and rejected.
The regression suite covers this case, short and 1 MiB round trips with both
alphabets, Unicode/code-page conversion, invalid characters/length/padding,
and selection undo without partial edits on failure.

## Matched kernel measurement

Baseline: `ad74e905a520eb87cb81a3af000f5053aec4378d`, extracted Encode/Decode
functions unchanged. Candidate: the same functions with the four reserve lines
in this change. Windows x64, Intel Core i9-12900HK, MSVC 19.44.35228,
`/O2 /Ob2 /DNDEBUG` with C++20. Both variants are in one executable.
Deterministic arbitrary-byte corpus: byte `i` is `(i*73+i/251)%256`.
Nine alternating-order encode+decode samples at each size, alternating standard
and URL-safe alphabets. Every decoded result equals the input, and each encoded
result equals baseline output. Samples use in-memory inputs; no disk-cold claim.

Raw matched samples are in `BASE64_CAPACITY_PERFORMANCE_SAMPLES.csv`.
Median encode+decode milliseconds:

| Input bytes | Baseline | Candidate |
| ---: | ---: | ---: |
| 32 | 0.0004 | 0.0004 |
| 1,024 | 0.0086 | 0.0066 |
| 1,048,576 | 9.0980 | 7.3536 |
| 16,777,216 | 146.791 | 125.778 |

Samples were repeated after other task builds and test suites finished. Tiny
samples are timer-scale observations, not evidence of a meaningful small-input gain.
These measure conversion kernels only. Full plugin command latency and peak
memory were not measured; no end-to-end or peak-memory improvement is claimed.

## Validation

Wrapper configure/build with RelWithDebInfo (`/O2 /Ob1 /DNDEBUG`), targeted
clang-format, repository-configured clang-tidy on Plugin.cpp and TestMain.cpp,
and all four mandatory C++ Core Guidelines review passes completed with no
findings in the changed code. No Qt/clazy applies to this Win32 project.
The full native-desktop CTest suite passed all 63 tests in 312.11 seconds,
including editor integration with the new Base64 regression cases.
