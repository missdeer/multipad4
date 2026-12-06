param([int]$Sessions = 20, [string]$Output = 'tmp/backpressure-ui-samples.csv')
$ErrorActionPreference = 'Stop'
$directory = Split-Path -Parent ([IO.Path]::GetFullPath($Output))
New-Item -ItemType Directory -Force $directory | Out-Null
$backing = Join-Path $PWD 'tmp/backpressure-ui-backing'
New-Item -ItemType Directory -Force $backing | Out-Null
$previousTemp = $env:TEMP
$previousTmp = $env:TMP
$env:TEMP = $backing
$env:TMP = $backing
try {
$first = $true
for ($session = 0; $session -lt $Sessions; ++$session) {
    $variants = if ($session % 2) { @('deferred','blocking') } else { @('blocking','deferred') }
    foreach ($variant in $variants) {
        $name = if ($variant -eq 'blocking') { 'multipad4-tests' } else { 'search_backpressure_ui_deferred' }
        $executable = Join-Path $PWD "cmake-msvc-build/$name.exe"
        $raw = Join-Path $directory "ui-$session-$variant.csv"
        $process = Start-Process -WindowStyle Hidden -FilePath $executable -Wait -PassThru -ArgumentList @(
            '--file-search-benchmark', ('"' + $raw + '"')
        ) -RedirectStandardOutput "$raw.stdout.txt" -RedirectStandardError "$raw.stderr.txt"
        if ($process.ExitCode) { throw "UI benchmark failed: $variant/$session, exit $($process.ExitCode)" }
        $lines = Get-Content -LiteralPath $raw
        if ($first) { "variant,session,$($lines[0])" | Set-Content $Output; $first = $false }
        $lines | Select-Object -Skip 1 | ForEach-Object { "$variant,$session,$_" | Add-Content $Output }
    }
}
} finally {
    $env:TEMP = $previousTemp
    $env:TMP = $previousTmp
}
