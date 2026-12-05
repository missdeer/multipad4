# Remaining performance candidates (#184)

Assessment source: `857296503f5a2c3b8cf4f203b230ea8d995d02a1`.
This is a triage inventory, not an assertion that every listed path is a
runtime hotspot. A call's event/loop frequency below comes from its callers;
only the Base64 kernel has new elapsed-time samples. Unknown workload
frequency is not treated as evidence of low importance or a reason to remove
a candidate from scope.

## Promote one measured candidate

Track safe Base64 output-capacity estimates in #209. Encode and Decode each
append bytes without reserving capacity; they run once per conversion command
and scan the selected text. A reserve-only prototype retains the same loops.
On a deterministic arbitrary-byte corpus, nine alternating standard/URL-safe
encode+decode samples per size produced these medians:

| Input | Existing, ms | Prototype, ms |
|---|---:|---:|
| 32 B | 0.0006 | 0.0005 |
| 1 KiB | 0.0121 | 0.0090 |
| 1 MiB | 16.6852 | 11.2127 |
| 16 MiB | 227.496 | 196.885 |

Each result decoded exactly to its input. Raw samples are in
`backlog/base64-screening.csv`. The extracted functions came directly from
`plugins/Base64/Plugin.cpp`; only the prototype's output reservation differs.
Windows x64, MSVC 19.44.35228 `/O2 /Ob2 /EHsc /std:c++20`, i9-12900HK.
This is memory-resident kernel screening, without a disk-cold, peak-memory or
UI-latency claim. Other workflow activity was present, so #209 must repeat
matched comparisons before adopting the change. The prototype size expression
is not production-ready for overflow limits. Suggested priority: P2, subject
to that confirmation and the existing invalid-input/undo regression gates.

## Retained candidates and their current boundaries

| Range | Current behavior and frequency boundary | Next useful measurement; behavior to preserve |
|---|---|---|
| Plugin host/session | `PluginHost::Notify` visits all plugins per host event; editor notifications also broadcast. Session restore traverses saved documents. | Measure callback CPU by event and startup work by plugin before a subscription/lazy-load design; retain old-plugin broadcasts, shortcuts, startup, snapshots and background documents. |
| Matepath | `Navigate` validates via Shell enumeration before `RefreshItems` enumerates the directory; button drawing opens/closes an HTHEME per paint. | Measure navigation and paint with local/network directories and icon workloads; preserve COM apartment rules, generation rejection, theme/DPI invalidation and failed-navigation state. |
| Project | `LoadCurrent` reads the library per command/refresh; `Contains` scans members and may query physical equivalence per member. | Measure small/large libraries with external edits and aliases before choosing caches/indexes; retain freshness, hard links, Save As and cancelled close. |
| OpenDocuments | Structural document notifications call `Refresh`; activation-only notifications already call `UpdateSelection`. Refresh compares all labels before redrawing. | Measure many-tab rename/open/close batches; do not replace the existing activation shortcut with a full refresh. Retain sort, selection, scroll, identities and activation. |
| GitBlame data | Process/job retirement and I/O already have separate lifecycle controls. Parsed line/commit data remains a candidate for deduplication. | Measure long blame output and repeated painting, separating process time from parsing/formatting; preserve commit/view ownership and invalidation. |
| WebTools/Base64 | WebTools already has checked batch-read/format benchmark coverage. Base64 is the measured promotion above; Hex still appends formatted bytes. | Reuse WebTools benchmark corpora; measure Hex separately. Preserve URL flags, Unicode, whitespace, invalid Base64 and undo; SIMD stays a separate ISA experiment. |
| SelectionActions | Selection/path commands parse location suffixes and open the resulting path; the suffix uses the existing regex/conversion path. | Measure long lines and repeated invocations before replacing parsing or caching settings; retain path syntax, numeric bounds, non-ASCII and live settings changes. |
| TextTransliteration | ELS API entry points are already cached in a static `ElsApi`; each transliteration enumerates the requested service and frees the service list/property bag. | Measure service enumeration versus recognition; any service cache must preserve returned-resource ownership and service availability changes. |
| EditExpression | Each evaluation creates and initializes a COM script engine/parser. | Measure repeated expressions and engine creation separately; preserve full grammar, variable/error isolation and clean engine state. No arithmetic-only replacement. |
| Editing/rich text | Character-info generation loads system ICU, resolves symbols, obtains names/properties and unloads it per command. Other transformations retain their own selection/encoding paths. | Measure repeated info/format commands and temporary bytes by input; preserve Unicode, styles, selection, format and errors. |
| File identity/batch close | Open/Save As compare paths and physical equivalence; batch close calls each document's confirmed close and stops on failure/cancel. | Measure many-tab aliases and close refreshes; update identities after atomic replacement and retain per-document prompts/watch lifetime. |
| Upstream UI/tabs/layout/printing | Font/layout/print operations have separate font, DPI, theme, zoom and page-state inputs; existing status/layout benchmarks cover portions. | Reuse those probes before adding caches; invalidate each changing input, including language and page-dependent print information. |
| Language/commands/associations | Configuration sharing and plugin command indexes already exist. File-association UI still queries external registry/association state. | Measure remaining lookups at actual collection sizes; retain dynamic configuration and external association freshness rather than freezing them globally. |
| PluginAdmin | `Load` parses the bundled catalog with a validated local override; filtering normalizes text. | Measure filter CPU/repaint separately from catalog parsing at realistic catalog sizes; preserve override validation/fallback and restore redraw on exceptions. |
| Updates/plugin maintenance | `StageZip` downloads with a size limit, then `VerifyAndExtractZip` verifies SHA-256 before extraction. Hashing rereads the downloaded file in a bounded buffer. | Measure download/hash/extract I/O separately before streaming hash integration; preserve validation-before-extraction, limits, paths, signature/hash semantics and rollback. |

The remaining ranges stay in the performance candidate inventory. No priority
is invented from engineering cost or an unmeasured guess. Each future promoted
task needs a source/build identity, concrete corpus, correctness entry points,
raw baseline/candidate samples and its row's full behavior boundary. #209 is
the only new implementation task produced by this assessment; it does not
subsume all WebTools/Hex or other backlog work.

Validation of this assessment: the screening executable checked every output
roundtrip. No production/test/build source changes. The retained source is the
same baseline validated by PR #207 (63/63 local CTest, 24 successful build CI
jobs); no new full-suite pass is claimed for the reserve prototype. Manual
IME, drag and multi-monitor checks are inapplicable to this documentation-only
triage and remain required when a future change affects those interactions.
