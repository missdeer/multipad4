# Plugin module lifetime during frame shutdown (#182)

PGO instrumentation exposed an existing shutdown fault. GitBlame installs a
subclass on the main window. Its callback forwards WM_CLOSE with DefSubclassProc;
MainFrame::OnClose calls PluginHost::Shutdown before the outer callback returns.
FreeLibrary inside Shutdown therefore releases code that is still on the stack.
An optimized tail call can conceal this lifetime error.

The symbol-enabled diagnostic captured an execute access violation at
`<Unloaded_GitBlame.dll>+0x589c1`, resolved by the matching PDB to
`GitBlame!HostProc+0x141`, after the forwarded call. The matching diagnostic
artifacts remain in the original issue-182 experiment worktree under
`tmp/resume182/instrument-symbols` and `train-cpp-symbols.cdb.log`.

Shutdown still synchronously sends NPPN_SHUTDOWN and tears down plugin panes,
modeless windows, indexes, accelerators and proxy windows. It retains module
references until PluginHost destruction. MainFrame lives on the RunApplication
stack outside message dispatch; its plugin host is destroyed after dispatch
returns and the remaining frame members are destroyed. Stopped menu/context
entry points do not call retained plugin tables. A MainFrame destructor also
shuts down an initialized host and destroys a surviving HWND while members are
still alive, covering initialization failure and abnormal loop exits.

Both production Shutdown callers (OnClose and OnDestroy), the direct test caller,
the host's dispatch tables and PluginAdmin consumers were traced. PluginAdmin
closes before Shutdown. No queued unload message or HWND reuse dependency was
introduced. Module order remains the reverse of successful load order.

## Reentrant shutdown and resource requests (#259)

The host marks itself stopped before the first shutdown callback. It sends
`NPPN_SHUTDOWN` directly to each plugin once. Nested calls to `Shutdown`
return immediately, leaving cleanup to the outer call after all callbacks
return. A dialog may unregister itself while handling `WM_DESTROY`.

From shutdown entry onward, the host rejects new dock registrations,
modeless additions, Scintilla window creation and command, marker or
indicator ID allocations. It also rejects file open/switch requests,
menu commands, folder opens and external commands. These messages return
zero. ID allocation clears the output just as for an invalid count.
Queries and cleanup requests, including modeless removal and Scintilla
window destruction, remain available while their targets are valid.

## Regression coverage

The plugin_shutdown CTest builds a test-only DLL with a main-window subclass.
After forwarding WM_CLOSE it writes volatile shared state, so optimization
cannot replace the call with a tail jump. The test checks synchronous, exactly
once shutdown notification, successful callback return and continued module
residence until frame destruction. The existing beforeOleShutdown hook checks
the fixture's eventual unload. Bundled Matepath/OpenDocuments unload assertions
also run at this safe boundary; their window-cleanup assertions still run
immediately after Shutdown.

The fixture reenters shutdown from the first plugin callback. A second
listener verifies delivery continues. The test checks resource requests
inside the callback and counts destruction of the pane, three modeless
dialogs and both proxies before frame destruction starts. Each dialog
unregisters itself during `WM_DESTROY`.

The primary #182 experiment independently applied the four production source
changes to its instrumented build: a 22 KiB C++ production probe then exited
successfully and wrote host and all nine plugin PGC files, whereas the previous
build faulted before producing accepted profiles. This establishes the shutdown
correction; it does not establish a PGO performance benefit or complete #182's
broader experiments.

Validation used MSVC 19.44 x64, SSE4.2, RelWithDebInfo through the required
configure/build wrappers, with four compile jobs. The dedicated shutdown test
passed in 0.48 seconds. The full 64-test CTest run passed 63 tests, including both
smoke tests (52.16/38.25 seconds); its inventory coverage check correctly detected
the moved PluginHost lexer reference. Regeneration changed only line 424 to 427
in lexer-baseline-inventory.json, and both inventory coverage/hash checks passed
on retry. Thus all 64 enabled checks passed for the final source and inventory.

Changed C++ ranges/new files passed clang-format and repository-configured
clang-tidy. Analysis removed MSVC PCH switches from a copied compilation database
for PluginHost/MainFrame; all other compilation settings were retained. The four
required C++ Core Guidelines chapter passes and Enum/A/NR coverage found no
issues. Startup-failure fallback was reviewed from source without fault injection;
drag/IME/multi-monitor manual checks were not performed for this nonvisual fix.
