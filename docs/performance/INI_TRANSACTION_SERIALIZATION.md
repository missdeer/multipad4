# INI transaction serialization (#216)

An INI commit held a mutex derived from the current file ID. Atomic replacement
published a new ID before the commit completed its attribute/cache work and
released that mutex. Another writer could therefore enter the same path's
transaction under the new ID. A headless regression reproduced this: the original
transaction guard did not
own the stable directory mutex after publication. A second thread's zero-timeout
acquisition succeeds with the original implementation and must time out with
the fix. A subsequent writer must preserve the first writer's published values.

Commits now acquire a stable canonical-directory mutex before the existing
file-ID mutex. Both remain held through transaction completion. File-ID
coordination and revalidation remain in place for hard-linked files in different
directories and alternate streams; their in-place write/rollback behavior is
unchanged. Directory lookup resolves reparse aliases and short directory names.
When canonical lookup is unavailable, the normalized absolute parent is the
fallback. The regression checks key stability before/after creation, casing,
short names (including a genuinely shortened leaf while that leaf is temporarily
missing) and available directory aliases. Both writers' values must survive.

This deliberately serializes independent INI writes in the same directory. It
avoids a leaf lookup and its replacement race; settings saves are infrequent.
Current callers acquire only one directory lock followed by one file-ID lock,
with no nested commit or reverse acquisition order.

## Investigation evidence

Baseline: `4087be3f7433360a169fc7452e606748a9d93499`. Windows x64,
MSVC 19.44.35228, local NTFS, RelWithDebInfo `/O2 /Ob1`, no other GUI/test load.
A small console probe compiled the unchanged AppSettings.cpp and IniStore.cpp
with the existing worker operations: four processes, 100 iterations each, two
Save calls per iteration, distinct keys in a shared UTF-16 INI. Each round
checks all final worker keys/options, deletion of temporary keys and preservation
of an unrelated section/comment.

- Untraced baseline: failed in round 7 of a bound of 30; worker 1's first Save
  exited 2 with last error 183. That error may be stale and is not a diagnosis.
- With failure-phase diagnostics: 30 rounds passed; a subsequent bound of 100
  failed in round 25. The immediate failed API was ReplaceFileW, error 1175
  (`ERROR_UNABLE_TO_REMOVE_REPLACED`), worker 1's first Save. Other workers finished.
- With a nonblocking diagnostic stable-path sentinel: 100 rounds passed, but
  the sentinel observed overlapping transactions holding different ID mutexes.
  This demonstrates the lock-contract defect independently of the API failure.
- An initial fix resolved the file handle's final path for the new mutex key.
  The original four-process application worker still failed in round 24 of 30.
  Actual-worker failure tracing then failed in round 3 of 50: ReplaceFileW
  immediately returned error 183, and another process recorded both the logical
  path and `run-2.ini~RF145fec5.TMP` as its computed key. File-handle path lookup
  had observed ReplaceFile's intermediate rename. A revised candidate used the
  canonical parent plus the expanded logical leaf.
  Review then reproduced `GetLongPathNameW` failing with error 2 while a long
  leaf was moved to its intermediate name, leaving the short alias unresolved.
  The final key therefore uses only the canonical parent directory, never the
  replaceable leaf. The regression simulates both the final-path lookup rename
  boundary and a missing long leaf accessed through its short alias.

Raw failed-round reports and the preserved profile are in `ini-transactions/`.
The failed profile retains the unrelated section and the three successful
workers' final values; the failed worker did not publish its pending values.
Existing failure cleanup removed the replacement temporary file. Instrumented
builds were investigation-only; the production change contains no tracing.

The specific historical cause of error 1175 is not proven. Windows documents
that the replaced file could not be deleted and both names remain intact:
[ReplaceFile](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-replacefilew).
The confirmed defect is the overlapping transaction, which can expose one
writer's post-publication work to another writer. The fix does not claim to
eliminate failures caused by external handles, permissions or storage errors.

## Validation

- Windows x64 MSVC 19.44, RelWithDebInfo `/O2 /Ob1`, SSE4.2.
- `clang-format` applied using repository configuration; `clang-tidy` passed
  with the configured analyzer/bugprone/performance checks and compile database
  (MSVC precompiled-header flags removed for analysis). No actionable diagnostics.
- Four chapter-group C++ Core Guidelines reviews completed after the tools;
  the short-leaf issue was fixed and all final reviews have no findings.
  Enum/A/NR were checked locally; no enum or architectural interface change.
- The current regression compiled against original `0abb649` IniStore.cpp with
  only the new naming helper appended for test access exits 1. The same test
  against the fixed source exits 0. The baseline has no new directory lock.
- Production tracing and investigation probes are excluded from the delivered
  sources. The dedicated `ini_transaction` test includes the implementation only
  to inspect its private lock without adding a production API.
- Full build and all 65 CTests passed in 339.01s; editor integration 56.73s, ini_transaction 0.18s. Full log: `ini-transactions/ctest-final.log`.
- 100/100 isolated headless rounds passed in 444.58s: 400 worker processes, 40,000 iterations and 80,000 saves; all final keys/options and the unrelated section/comment survived, and temporary keys were removed. The final run used the production --ini-merge-worker entry point; no concurrent suite/build/GUI load. Each worker was bounded to 60s. Per-round diagnostics were empty and every worker exited 0.
