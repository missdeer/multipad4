# Updating and recovering the two release channels (#324)

Starting with [v0.8](https://github.com/missdeer/multipad4/releases/tag/v0.8),
keep the repository variable `MULTIPAD4_RELEASE_MODE` set to `channels`.
Each stable release must carry **26 ZIPs** so clients can skip a release.
Both builds require the Visual C++ x64 runtime. See the
[offline recovery guide](../../config/UPDATE.md) for older MinGW installations.

| Installed channel | New asset | Legacy copies with identical bytes and SHA-256 |
| --- | --- | --- |
| oneAPI | `multipad4-x64-intel.zip` | 3 oneAPI names |
| MSVC, clang-cl, MINGW64 GCC/Clang, UCRT64 GCC/Clang, CLANG64 | `multipad4-x64.zip` | 21 names |

For each old toolchain keep the exact `SSE4.2`, `AVX2` and `AVX512` names.
The old updater selects one exact name from `releases/latest`. The installed
replacement follows its own new channel from then on. It requires an uploaded
asset at the expected release URL, a SHA-256 digest and a newer tag matching
the executable's numeric file version. The v0.6 worker only allows the two
executables, DLLs and `Miniz.License.txt` at the root, plus files under
`config/` and plugin subdirectories. A new root license would break migration.

## Verify each stable release

While each release is latest, check its tag, uploaded asset URLs and SHA-256.
Download all 26 ZIPs, compare the 24 copies byte for byte with their respective
packages and check each executable's version and embedded update name.
Use the installed editor's **Help → Check for Updates** in separate portable
folders. Retain the two upgraded installations for the next release and fresh
copies of both v0.7 starting packages for a direct jump. Record rollback,
restart and file checks in [#324](https://github.com/missdeer/multipad4/issues/324).

## Historical local rehearsal

Run on Windows x64 from the repository root, with PowerShell 7.4+, `gh`, a
current `multipad4-tests.exe`, a scratch directory supporting hard links and
the trusted 26-file output from
[`release_packages.py`](../../tools/release_packages.py). Close other MultiPad4
windows before starting. Use a dedicated desktop and avoid typing into the
restarted windows. The test starts actual worker processes and editors.
Keep the generated `tmp/upgrade/` directory for inspection if a check fails.

```powershell
ctest --test-dir cmake-msvc-build -R '^app_update$' --output-on-failure
pwsh -NoProfile -File tools/rehearse_upgrade.ps1 -Tests cmake-msvc-build/multipad4-tests.exe -Packages tmp/assets
```

[`rehearse_upgrade.ps1`](../../tools/rehearse_upgrade.ps1) queries GitHub via
`gh api`, falling back to the v0.6 tag if latest has advanced. It downloads or
reuses the two original v0.6 SSE4.2 ZIPs. The test host selects each asset
from GitHub metadata, verifies SHA-256, extracts and checks the numeric version.
The same host replays local v0.7 and v0.8 responses through the product's
`SelectRelease` and `StageUpdate`. The updater source and ZIP verification
code are unchanged since v0.6. Only the staged installed executable runs
`--apply-update`. Each restart uses its own portable profile with automatic
checks disabled.

For the second hop the tool copies each v0.7 ZIP and changes only the numeric
file version in the executable's `VS_FIXEDFILEINFO` to 0.8.0.0. Product version
and display strings remain unchanged. These are disposable fixtures. They
must never be published. Both new responses are local. This exercise does
not test the editor's live WinHTTP requests, GitHub redirects, a real v0.8
build or the interactive update prompt.

## Checks at each stage

- Compare the 24 exact v0.6 names against the 26 candidate files and match
  every alias to its corresponding channel digest.
- Reject the v0.6 ZIP with the v0.7 digest and the valid v0.7 ZIP with a
  v0.8 tag. Check the precise errors and require clean staging directories.
- Hold `WebTools.dll` open during replacement. Require a worker failure,
  restart, removal of the staging directory and an exact match against
  every original ZIP member. Repeat without the lock and verify the
  replacement files. Also run v0.6 directly to v0.8 from a separate copy.
- After each restart verify both update commands, the embedded package
  name and every installed member's SHA-256. Verify the disabled Base64
  folder receives the replacement DLL and only the other eight plugin
  DLLs are loaded. Recheck the portable marker, custom INI key, plugin
  preferences, user documents, extra configuration, third-party plugin
  directory marker and old MinGW runtime DLLs. The `app_update` test also
  checks preservation of a third-party DLL fixture. Neither test establishes
  binary compatibility with arbitrary external plugins.

## Local results, 2026-12-25

On Windows x64, from `b693f61` plus the brace dispatch change, the clang-cl test
host passed `app_update` and the [complete rehearsal](isa-upgrade/rehearsal.txt)
on a private desktop. GitHub latest was v0.6. All 24 aliases matched. The
original MinGW64 and oneAPI workers both rolled back the locked plugin,
then installed v0.7 and the simulated v0.8 in sequence. Both also installed
the simulated v0.8 directly. All eight restarts passed the checks above.
A separate MSVC build with an empty channel omitted both update commands.
The supplied release candidates used Release and SSE4.2.

| Local v0.7 ZIP | SHA-256 |
| --- | --- |
| `multipad4-x64.zip` | `4e774f68d82039f82f496ef23713bd7b5a492356ea7d5e189933b90190a3aacc` |
| `multipad4-x64-intel.zip` | `432eb693a22bdd260890228b34cdca830bcf74be7d20c17785203e8cfd9a4bbb` |

## Recovery and retirement

1. Preserve the last known good release, tag, workflow and matching ZIPs.
   Keep both published channel names available even during recovery.
   Rebuild the last working sources with the correction,
   a **higher** file version and matching tag. Rehearse both hops again and
   publish both channels and all 24 aliases together. An older tag cannot
   auto-repair newer clients.
2. For a failed install, retain any reported backup directory. Close all
   windows and back up the installation and settings. For manual recovery
   extract the appropriate known-good channel into a fresh writable folder.
   Keep its executables and runtime DLLs together. Restore `.portable` and
   `data/` for a portable install, or preserve `%APPDATA%\MultiPad4` for a
   regular install. Copy plugin settings from `plugins/Config/`, restore
   third-party plugins and check disabled folders before opening documents.
   Use this route for v0.6 clang-cl startup error 14001, skipped releases
   after alias retirement or a manual downgrade. Keep the previous folder
   until launch, plugins and saved documents have been verified.
3. Keep aliases on every stable release until a separate retirement decision.
   Review changes in per-alias GitHub download counts over multiple releases,
   known migration failures, and successful tests of both manual recovery
   paths. Download counts cannot identify dormant installations. Announce
   the last compatible release in advance and keep manual instructions
   available after retirement.
