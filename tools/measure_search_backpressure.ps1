param([int]$Sessions = 20, [string]$Output = 'tmp/backpressure-samples.csv')
$ErrorActionPreference = 'Stop'
$outputDirectory = Split-Path -Parent ([IO.Path]::GetFullPath($Output))
New-Item -ItemType Directory -Force $outputDirectory | Out-Null
$backing = Join-Path $PWD 'tmp/backpressure-backing'
New-Item -ItemType Directory -Force $backing | Out-Null
$previousTemp = $env:TEMP
$previousTmp = $env:TMP
$env:TEMP = $backing
$env:TMP = $backing
try {
$corpus = Join-Path $PWD 'cmake-msvc-build/backpressure-corpus'
& ./cmake-msvc-build/search_backpressure_blocking.exe prepare $corpus
if ($LASTEXITCODE) { throw 'Corpus preparation failed' }
'variant,session,mode,wall_ms,first_ms,max_poll_ms,cpu_ms,context_switches_observed,end_threads,peak_private_bytes,peak_working_set,peak_queue_count,peak_live_payloads,peak_live_logical_bytes,peak_active_workers,active_workers_at_stop,stop_return_ms,retirement_ms,results,worker_ms,queue_wait_ms,start_private_bytes,peak_unconsumed_payloads' | Set-Content $Output
for ($session = 0; $session -lt $Sessions; ++$session) {
    foreach ($mode in @('normal','slow','stopped','nohit','huge','cancel')) {
        $variants = if ($session % 2) { @('deferred','blocking') } else { @('blocking','deferred') }
        foreach ($variant in $variants) {
            $executable = Join-Path $PWD "cmake-msvc-build/search_backpressure_$variant.exe"
            $row = & $executable $mode $corpus
            if ($LASTEXITCODE) { throw "Benchmark failed: $variant/$session/$mode" }
            if (Get-ChildItem -LiteralPath $backing -File) { throw 'Search backing files did not retire' }
            "$variant,$session,$row" | Add-Content $Output
        }
    }
}
} finally {
    $env:TEMP = $previousTemp
    $env:TMP = $previousTmp
}
