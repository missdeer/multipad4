param([int]$Sessions = 20, [switch]$RefreshFileMetrics, [switch]$RefreshSearchMetrics)
$ErrorActionPreference = 'Stop'
$baselineRoot = Split-Path -Parent $PSScriptRoot
Set-Location $baselineRoot
$env:TEMP = Join-Path $baselineRoot 'tmp'
$env:TMP = $env:TEMP
$env:MULTIPAD4_BASELINE_FILES = Join-Path $baselineRoot 'tmp/baseline-files'
$baselineOutput = Join-Path $baselineRoot 'docs/performance/async-baseline-2026-12-05/sessions'
$baselineExe = Join-Path $baselineRoot 'cmake-msvc-build/async_baseline_benchmark.exe'
$baselineEditor = Join-Path $baselineRoot 'cmake-msvc-build/multipad4-tests.exe'
if ($Sessions -lt 1) { throw 'Sessions must be positive.' }
function Invoke-Probe([string[]]$ProbeArgs, [string]$Destination) {
    $probeParameters = @{FilePath=$baselineExe; WindowStyle='Hidden'; PassThru=$true; Wait=$true; RedirectStandardOutput=$Destination; RedirectStandardError=($Destination+'.resources.csv')}
    if ($ProbeArgs.Count -gt 0) { $probeParameters.ArgumentList = (($ProbeArgs | ForEach-Object { '"'+$_+'"' }) -join ' ') }
    $probeProcess = Start-Process @probeParameters
    if ($probeProcess.ExitCode -ne 0) { throw "Probe failed: $ProbeArgs, exit $($probeProcess.ExitCode)" }
}
for ($baselineSession = 0; $baselineSession -lt $Sessions; ++$baselineSession) {
    $baselineDir = Join-Path $baselineOutput ('{0:d2}' -f $baselineSession)
    New-Item -ItemType Directory -Force $baselineDir | Out-Null
    if ($RefreshSearchMetrics) {
        Invoke-Probe -ProbeArgs @('--search', (Join-Path $baselineRoot 'tmp/baseline-search')) -Destination (Join-Path $baselineDir 'search.csv')
        Write-Output "Refreshed search baseline session $baselineSession"
        continue
    }
    Invoke-Probe -ProbeArgs @('--files', $env:MULTIPAD4_BASELINE_FILES) -Destination (Join-Path $baselineDir 'files.csv')
    if ($RefreshFileMetrics) {
        Invoke-Probe -ProbeArgs @('--cancel-files', $env:MULTIPAD4_BASELINE_FILES) -Destination (Join-Path $baselineDir 'cancel-files.csv')
        Write-Output "Refreshed file and file-cancellation baseline session $baselineSession"
        continue
    }
    Invoke-Probe -ProbeArgs @('--search', (Join-Path $baselineRoot 'tmp/baseline-search')) -Destination (Join-Path $baselineDir 'search.csv')
    Invoke-Probe -ProbeArgs @('--cancel-files', $env:MULTIPAD4_BASELINE_FILES) -Destination (Join-Path $baselineDir 'cancel-files.csv')
    Invoke-Probe -ProbeArgs @() -Destination (Join-Path $baselineDir 'lsp.csv')
    $baselineUi = Start-Process -FilePath $baselineEditor -ArgumentList @('--async-ui-baseline', ('"' + $baselineDir + '"')) -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput (Join-Path $baselineDir 'ui-stdout.txt') -RedirectStandardError (Join-Path $baselineDir 'ui-stderr.txt')
    if ($baselineUi.ExitCode -ne 0) { throw "UI probe failed: session $baselineSession, exit $($baselineUi.ExitCode)" }
    Write-Output "Completed independent baseline session $baselineSession"
}
Get-Item $baselineExe,$baselineEditor,(Join-Path $env:MULTIPAD4_BASELINE_FILES '*.txt') | ForEach-Object {
    [pscustomobject]@{Path=$_.FullName;Bytes=$_.Length;SHA256=(Get-FileHash $_.FullName).Hash}
} | Export-Csv -NoTypeInformation (Join-Path $baselineOutput $(if ($RefreshSearchMetrics) { 'search-hashes.csv' } else { 'hashes.csv' }))
