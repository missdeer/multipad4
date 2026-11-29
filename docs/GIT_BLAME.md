# Git Blame

The optional `GitBlame` DLL displays the current line's author, local date and commit summary
after the text, using Scintilla EOL annotations. It does not change document text,
selection, undo history, or saved files. The Scintilla fork's disabled extended
style allocation is restored so annotations can safely use a separate style.

Use **Plugins → GitBlame** to toggle annotations, refresh blame after an external
commit/checkout, or open commit details with the keyboard. Hover over the inline
note for details, or click it to keep the card open. Escape, a different line,
switching documents, or editing closes the card. The card shows the abbreviated
hash and **Open Commit** link, author/email, full author date with time zone,
commit message and file statistics (added lines, deleted lines, path), separated
by horizontal rules in a scrollable, read-only view. Binary files use `-` for
line counts. **Open Commit** opens the complete commit diff in a read-only tab;
right-click the card to copy the full hash. Colors follow the editor background/text;
dimensions follow the editor monitor's DPI.
The inline note leaves eight spaces after the code. The card fits the wrapped
content height and shows a scrollbar only when the content exceeds its height limit.

![Current-line blame annotation](screenshots/git-blame-inline.png)

![Commit details card](screenshots/git-blame-details.png)

Requires `git.exe` on PATH and a tracked file with an existing HEAD. Untracked
files and folders outside a Git repository show no annotation; the details
command reports the last query error. Unsaved lines are attributed using
`git blame --porcelain --contents` against a temporary snapshot encoded with
the document's current file encoding. Snapshots are deleted after each query.
UTF-16 and any CR-only line endings are excluded because Git's byte-oriented
lines can differ from decoded editor lines; the details command explains this
restriction instead of showing attribution for the wrong line.
There are no network requests, repository writes, or avatar downloads.

Queries run on a background thread after a 600 ms debounce. Cursor movement
uses the cached blame data. Editing and document changes cancel old queries;
generation checks discard stale results. Before edits move line annotations,
only the plugin's annotated line is cleared. Commit details are fetched on demand
and cached until the next refresh. Git processes use explicit argument quoting,
restricted handle inheritance, a 15-second timeout and a 64 MiB output bound.
Snapshots currently have a 16 MiB limit; larger documents remain editable but
have no blame annotation. A refresh can be required after external Git changes.

The implementation was informed by Kate's local `addons/git-blame` (inline
notes, delayed Git queries, porcelain metadata and commit tooltips), by
Kåre Särs, copyright 2021/2025, LGPL-2.0-or-later. It is a native Win32
implementation, with no Qt or KDE dependency. The reference license is retained
in `plugins/GitBlame/Kate.License.txt`.

Validation: `git_blame` tests real temporary repositories, Unicode paths,
UTF-16/CR-only exclusion, CRLF support, unsaved insertions/changes, parser metadata caching, unchanged disk contents,
untracked files and cancellation. Bundled editor smoke tests cover annotation
movement, caret-frame preservation across drawing layers, phases, line widths and buffering,
the detail card and link styling, opening a read-only diff, toggle/cleanup
and editing without saved-file changes.
