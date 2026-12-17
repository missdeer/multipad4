# MultiPad4

Preserve full functionality. Among correct solutions, prioritize runtime performance over implementation effort. Support speedup claims with before-and-after measurements using the same build settings and workload.

## Project constraints

- MultiPad4 is a Windows-only C++20 editor using Scintilla and native Win32 MDI, tabs and docking. Keep document state isolated across tabs. Use Unicode Win32 APIs and explicit UTF-8/UTF-16 conversions.
- Follow `docs/PROJECT_SCOPE.md` for migration requirements. Verify behavior against `3rdparty/notepad4`. The UI inventory lists resources but cannot establish feature parity.
- Provide new UI strings in English and Chinese. Load plugin strings from the owning DLL.
- Preserve third-party notices per `THIRD_PARTY.md`. Keep build adaptations in `cmake/`. Treat `cmake-*-build/` and `tmp/` as generated.

## Working together

- When challenged, check the evidence. Explain conclusions that hold up and correct specific mistakes.
- If blocked, investigate and try another approach within scope. Report any dependency or decision that still prevents completion.
- During long tasks, share a brief progress update at a natural break about once a minute.

## Verification

For code changes, build and run the relevant tests. Run the full suite for changes that affect shared behavior. Report what passed, what failed and what remains unverified.

- Extend `tests/FileIOTests.cpp` for encoding, newline preservation, invalid input and protection of existing files after failed saves.
- Cover document isolation and UI behavior in `tests/SmokeTest.h` or the relevant feature tests. Manually verify affected drag, IME and multi-monitor DPI interactions. Include screenshots for visual changes.

Run the local MSVC wrappers from the repository root. Create the build directory and configure on first use. Reconfigure when build settings change.

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
```

To run just the file roundtrip and editor smoke tests, append `-R '^(fileio_roundtrip|editor_integration)$'` to the CTest command. Keep editor test entry points in `multipad4-tests.exe` (`BUILD_TESTING=ON`). See `README.md` for the `msvc-x64` presets and other toolchains.
