param([int]$Sessions = 20, [int[]]$Sizes = @(0,20,320))
$ErrorActionPreference = 'Stop'
$pipelineRoot = Split-Path -Parent $PSScriptRoot
Set-Location $pipelineRoot
$env:TEMP = Join-Path $pipelineRoot 'tmp'
$env:TMP = $env:TEMP
$env:MULTIPAD4_PIPELINE_ONLY = '1'
$pipelineOutput = Join-Path $pipelineRoot 'docs/performance/buffered-pipeline-2026-12-05'
$pipelineExe = Join-Path $pipelineRoot 'cmake-msvc-build/buffered_pipeline_benchmark.exe'
$pipelineEditor = Join-Path $pipelineRoot 'cmake-msvc-build/multipad4-tests.exe'
if ($Sessions -lt 1) { throw 'Sessions must be positive.' }
function Invoke-Pipeline([string]$Exe, [string[]]$ProbeArgs, [string]$Destination) {
    $pipelineProcess = Start-Process -FilePath $Exe -ArgumentList (($ProbeArgs | ForEach-Object { '"'+$_+'"' }) -join ' ') -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput $Destination -RedirectStandardError ($Destination+'.stderr')
    if ($pipelineProcess.ExitCode -ne 0) { throw "Pipeline probe failed: $ProbeArgs, exit $($pipelineProcess.ExitCode)" }
}
New-Item -ItemType Directory -Force $pipelineOutput | Out-Null
$pipelinePhase = $Sizes -join '-'
git rev-parse HEAD | Set-Content (Join-Path $pipelineOutput "source-$pipelinePhase.txt")
Get-Item $pipelineExe,$pipelineEditor | ForEach-Object { [pscustomobject]@{Name=$_.Name;Bytes=$_.Length;SHA256=(Get-FileHash $_.FullName).Hash} } | Export-Csv -NoTypeInformation (Join-Path $pipelineOutput "executable-hashes-$pipelinePhase.csv")
foreach ($pipelineSize in $Sizes) {
    $env:MULTIPAD4_BASELINE_FILES = Join-Path $pipelineRoot "tmp/pipeline-$pipelineSize"
    Invoke-Pipeline $pipelineExe @('--fixtures', $env:MULTIPAD4_BASELINE_FILES, "$pipelineSize") (Join-Path $pipelineOutput "fixtures-$pipelineSize.txt")
    Get-ChildItem $env:MULTIPAD4_BASELINE_FILES -File | ForEach-Object { [pscustomobject]@{Name=$_.Name;Bytes=$_.Length;SHA256=(Get-FileHash $_.FullName).Hash} } | Export-Csv -NoTypeInformation (Join-Path $pipelineOutput "hashes-$pipelineSize.csv")
    for ($pipelineSession = 0; $pipelineSession -lt $Sessions; ++$pipelineSession) {
        foreach ($pipelineOffset in @(0,1,2)) {
            $pipelineMode = ($pipelineOffset + $pipelineSession) % 3
            $pipelineDir = Join-Path $pipelineOutput "$pipelineSize/$pipelineSession/$pipelineMode"
            New-Item -ItemType Directory -Force $pipelineDir | Out-Null
            Invoke-Pipeline $pipelineExe @('--measure',$env:MULTIPAD4_BASELINE_FILES,"$pipelineMode") (Join-Path $pipelineDir 'files.csv')
            $env:MULTIPAD4_PIPELINE_MODE = "$pipelineMode"
            Invoke-Pipeline $pipelineEditor @('--async-ui-baseline',$pipelineDir) (Join-Path $pipelineDir 'ui.txt')
        }
        if ($pipelineSize -ne 320) {
            Remove-Item Env:MULTIPAD4_PIPELINE_MODE
            $pipelineControl = Join-Path $pipelineOutput "$pipelineSize/$pipelineSession/control"
            New-Item -ItemType Directory -Force $pipelineControl | Out-Null
            Invoke-Pipeline $pipelineEditor @('--async-ui-baseline',$pipelineControl) (Join-Path $pipelineControl 'ui.txt')
        }
        Write-Output "Completed $pipelineSize MiB session $pipelineSession"
    }
}
Remove-Item Env:MULTIPAD4_PIPELINE_MODE -ErrorAction SilentlyContinue
Get-Item $pipelineExe,$pipelineEditor | ForEach-Object { [pscustomobject]@{Name=$_.Name;Bytes=$_.Length;SHA256=(Get-FileHash $_.FullName).Hash} } | Export-Csv -NoTypeInformation (Join-Path $pipelineOutput 'executable-hashes.csv')
