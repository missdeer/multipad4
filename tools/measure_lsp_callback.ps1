param([int]$Sessions = 20, [switch]$RefreshTransport, [switch]$Coroutine)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$env:TEMP = Join-Path $root 'tmp'
$env:TMP = $env:TEMP
$env:MULTIPAD4_BASELINE_FILES = Join-Path $root 'tmp/lsp-callback-files'
$dataset = if ($Coroutine) { 'lsp-coroutine-2026-12-06' } else { 'lsp-callback-2026-12-05' }
$output = Join-Path $root ('docs/performance/' + $dataset + '/sessions')
$backends = if ($Coroutine) { @('callback', 'coroutine') } else { @('synchronous', 'callback') }
$probe = Join-Path $root 'cmake-msvc-build/async_baseline_benchmark.exe'
$editor = Join-Path $root 'cmake-msvc-build/multipad4-tests.exe'
if ($Sessions -lt 1) { throw 'Sessions must be positive' }
$process = Start-Process -FilePath $probe -ArgumentList @('--files', ('"' + $env:MULTIPAD4_BASELINE_FILES + '"')) -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput (Join-Path $root 'tmp/lsp-fixtures.csv') -RedirectStandardError (Join-Path $root 'tmp/lsp-fixtures.resources.csv')
if ($process.ExitCode -ne 0) { throw 'Fixture generation failed' }
for ($session = 0; $session -lt $Sessions; ++$session) {
    $order = if ($session % 2) { @($backends[1], $backends[0]) } else { $backends }
    foreach ($backend in $order) {
        $env:MULTIPAD4_LSP_IO = $backend
        $destination = Join-Path $output ('{0:d2}/{1}' -f $session,$backend)
        New-Item -ItemType Directory -Force $destination | Out-Null
        $process = Start-Process -FilePath $probe -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput (Join-Path $destination 'lsp.csv') -RedirectStandardError (Join-Path $destination 'lsp.resources.csv')
        if ($process.ExitCode -ne 0) { throw "Transport failed $session/$backend exit $($process.ExitCode)" }
        if (!$RefreshTransport) {
            $process = Start-Process -FilePath $editor -ArgumentList @('--async-ui-baseline', ('"' + $destination + '"')) -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput (Join-Path $destination 'ui-stdout.txt') -RedirectStandardError (Join-Path $destination 'ui-stderr.txt')
            if ($process.ExitCode -ne 0) { throw "UI failed $session/$backend exit $($process.ExitCode)" }
            $plugin = Get-Content (Join-Path $destination 'plugin.txt')
            if (!($plugin -match '^lsp_sync_hover_657kib bytes=672940 iters=20 ') -or
                !($plugin -match '^lsp_format_on_save_657kib bytes=672955 iters=15 ')) {
                throw "Unexpected LSP workload in $session/$backend/plugin.txt"
            }
        }
        Write-Output "Completed $session/$backend"
    }
    if ($Coroutine) {
        & (Join-Path $root 'cmake-msvc-build/plugins/LSPClient/lsp_coroutine_tests.exe') | Set-Content (Join-Path $output ('{0:d2}/micro.csv' -f $session))
        if ($LASTEXITCODE -ne 0) { throw 'Coroutine lifetime/micro probe failed' }
    }
}
Remove-Item Env:MULTIPAD4_LSP_IO
Get-Item $probe,$editor,(Join-Path $root 'cmake-msvc-build/plugins/LSPClient/lsp_coroutine_tests.exe'),(Join-Path $root 'cmake-msvc-build/plugins/LSPClient/LSPClient.dll'),(Join-Path $root 'cmake-msvc-build/plugins/LSPClient/lsp_tests.exe'),(Join-Path $root 'tests/LSPTests.cpp'),(Join-Path $root 'plugins/LSPClient/Transport.cpp'),(Join-Path $root 'plugins/LSPClient/Transport.h'),(Join-Path $root 'plugins/LSPClient/Plugin.cpp'),(Join-Path $root 'plugins/LSPClient/IoContinuation.h'),(Join-Path $root 'tests/IoContinuationTests.cpp'),(Join-Path $root 'tests/AsyncBaselineBenchmark.cpp'),(Join-Path $env:MULTIPAD4_BASELINE_FILES '*.txt') | ForEach-Object {
    [pscustomobject]@{Path=$_.FullName;Bytes=$_.Length;SHA256=(Get-FileHash $_.FullName).Hash}
} | Export-Csv -NoTypeInformation (Join-Path $output $(if ($RefreshTransport) { 'transport-hashes.csv' } else { 'hashes.csv' }))
