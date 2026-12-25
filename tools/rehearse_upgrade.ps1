#requires -Version 7.4
# Run from the repository root with trusted local v0.7 packages. No requests from the editor.
param(
    [string]$Tests = 'cmake-msvc-build/multipad4-tests.exe',
    [string]$Packages = 'tmp/assets'
)
$ErrorActionPreference = 'Stop'
$Tests = (Resolve-Path -LiteralPath $Tests).Path
$Packages = (Resolve-Path -LiteralPath $Packages).Path
$cache = [IO.Path]::GetFullPath('tmp/upgrade', $PWD.Path)
$run = (New-Item -ItemType Directory -Path "$cache/$([guid]::NewGuid())").FullName
$environment = @{ TEMP=$run; TMP=$run }
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class UpgradeWindow {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string name, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr window);
    [DllImport("user32.dll")] public static extern int GetMenuState(IntPtr menu, uint item, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    public static bool EditorOpen() => FindWindow("MultiPad4.MainFrame", null) != IntPtr.Zero;
    public static IntPtr Frame(int processId) => Owned(processId, "MultiPad4.MainFrame", null);
    public static IntPtr ErrorDialog(int processId) => Owned(processId, "#32770", "MultiPad4 Update");
    static IntPtr Owned(int processId, string name, string title) {
        IntPtr window = FindWindow(name, title);
        GetWindowThreadProcessId(window, out uint owner);
        return owner == processId ? window : IntPtr.Zero;
    }
}
'@

function Get-Digest([string]$path) {
    'sha256:' + (Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant()
}

function New-NextRelease([string]$name) {
    # Only change dwFileVersionMS in the sole VS_FIXEDFILEINFO of a disposable copy.
    $path = "$run/$name"
    Copy-Item -LiteralPath "$Packages/$name" -Destination $path
    $archive = [IO.Compression.ZipFile]::Open($path, 'Update')
    try {
        $stream = $archive.GetEntry('multipad4.exe').Open()
        try {
            $bytes = [byte[]]::new($stream.Length)
            $stream.ReadExactly($bytes, 0, $bytes.Length)
            $binary = [Text.Encoding]::Latin1.GetString($bytes)
            $header = [Text.Encoding]::Latin1.GetString([Convert]::FromHexString('BD04EFFE000001000700000000000000'))
            $pos = $binary.IndexOf($header, [StringComparison]::Ordinal)
            if ($pos -lt 0 -or $pos -ne $binary.LastIndexOf($header, [StringComparison]::Ordinal)) {
                throw "Expected one v0.7 fixed file version in $name"
            }
            $stream.Position = $pos + 8
            $stream.WriteByte(8)
        } finally { $stream.Dispose() }
    } finally { $archive.Dispose() }
}

function New-Metadata([string]$directory, [string]$tag) {
    $assets = foreach ($file in Get-ChildItem -LiteralPath $directory -Filter '*.zip') {
        @{name=$file.Name; state='uploaded'; digest=(Get-Digest $file.FullName)
          browser_download_url="https://github.com/missdeer/multipad4/releases/download/$tag/$($file.Name)"}
    }
    @{draft=$false; prerelease=$false; tag_name=$tag; assets=$assets} | ConvertTo-Json -Depth 4
}

function Invoke-Replay([string]$case, [string]$json, [string]$zip, [string]$reject) {
    [IO.File]::WriteAllText("$case/latest.json", $json)
    [IO.File]::WriteAllText("$case/asset.txt", [IO.Path]::GetFileName($zip))
    Copy-Item -LiteralPath $zip -Destination "$case/download.zip" -Force
    $process = Start-Process -FilePath $Tests -ArgumentList "--app-update-test `"$case`"" -WindowStyle Hidden -PassThru `
        -Environment $environment -RedirectStandardError "$case/replay.log"
    if (!$process.WaitForExit(60000)) {
        $process.Kill()
        throw "Replay timed out in $case"
    }
    $message = Get-Content -LiteralPath "$case/replay.log" -Raw
    if ($reject) {
        if ($process.ExitCode -ne 1 -or $message.Trim() -ne $reject) { throw "Expected $reject, received $message" }
        return
    }
    if ($process.ExitCode) { throw "Replay failed for $zip in $case. $message" }
    $process.Id
}

function Test-Restart([string]$install, [string]$zip, [string]$stage, [string]$channel) {
    $exe = Join-Path $install 'multipad4.exe'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 100
        $app = Get-Process -Name multipad4 -ErrorAction SilentlyContinue | Where-Object Path -EQ $exe
        if ($timer.Elapsed.TotalSeconds -gt 30) { throw "Restart timed out in $install" }
    } until ($app -and [UpgradeWindow]::Frame($app.Id) -ne [IntPtr]::Zero -and !(Test-Path -LiteralPath $stage))
    try {
        $menu = [UpgradeWindow]::GetMenu([UpgradeWindow]::Frame($app.Id))
        if ([UpgradeWindow]::GetMenuState($menu, 45165, 0) -eq -1 -or
            [UpgradeWindow]::GetMenuState($menu, 45166, 0) -eq -1) {
            throw "Missing update commands in $install"
        }
        if (![Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($exe)).Contains($channel)) {
            throw "Missing installed update channel $channel"
        }
        $archive = [IO.Compression.ZipFile]::OpenRead($zip)
        try {
            foreach ($entry in $archive.Entries) {
                if (!$entry.Name) { continue }
                $relative = $entry.FullName.Replace('plugins/Base64/', 'plugins/disabled/Base64/')
                $source = $entry.Open()
                try { $expected = (Get-FileHash -InputStream $source).Hash }
                finally { $source.Dispose() }
                if ($expected -ne (Get-FileHash -LiteralPath "$install/$relative").Hash) {
                    throw "Installed file differs from ZIP: $relative"
                }
            }
        } finally { $archive.Dispose() }
        $plugins = @(Get-ChildItem -LiteralPath "$install/plugins" -Recurse -Filter '*.dll' |
            Where-Object FullName -NotLike '*\disabled\*')
        $loaded = $app.Modules.FileName
        if ($plugins.Count -ne 8 -or (Test-Path -LiteralPath "$install/plugins/Base64") -or
            ($loaded -like '*\Base64.dll') -or ($plugins | Where-Object { $_.FullName -notin $loaded })) {
            throw "Unexpected plugins after restart in $install"
        }
    } finally {
        if (![UpgradeWindow]::PostMessage([UpgradeWindow]::Frame($app.Id), 0x10, 0, 0) -or
            !$app.WaitForExit(15000) -or $app.ExitCode) {
            throw "Could not close test editor in $install"
        }
    }
    if (!(Test-Path -LiteralPath "$install/.portable") -or
        !(Select-String -LiteralPath "$install/data/MultiPad4.ini" -SimpleMatch 'Preserve=yes' -Quiet)) {
        throw 'Custom INI setting lost'
    }
}

$legacy = gh api 'repos/{owner}/{repo}/releases/latest'
if ($LASTEXITCODE) { throw 'Cannot query latest release' }
$legacy = $legacy -join "`n"
if (($legacy | ConvertFrom-Json).tag_name -ne 'v0.6') {
    $legacy = (gh api 'repos/{owner}/{repo}/releases/tags/v0.6') -join "`n"
    if ($LASTEXITCODE) { throw 'Cannot query v0.6' }
}
$general = 'multipad4-x64.zip'
$intel = 'multipad4-x64-intel.zip'
$release = New-Metadata $Packages 'v0.7'
$assets = ($release | ConvertFrom-Json).assets
$names = ($legacy | ConvertFrom-Json).assets.name
if ($names.Count -ne 24 -or $assets.Count -ne 26) { throw 'Expected 24 originals and 26 replacement ZIPs' }
New-NextRelease $general
New-NextRelease $intel
foreach ($name in $names) {
    $channel = if ($name.StartsWith('multipad4-oneapi-')) { $intel } else { $general }
    if ($name -cnotin $assets.name -or $channel -cnotin $assets.name -or
        ($assets | Where-Object name -EQ $name).digest -ne ($assets | Where-Object name -EQ $channel).digest) {
        throw "Missing or mismatched alias: $name"
    }
    New-Item -ItemType HardLink -Path "$run/$name" -Target "$run/$channel" | Out-Null
}
$next = New-Metadata $run 'v0.8'
Write-Output "Validated 24 aliases. Working directory $run"

foreach ($tool in 'mingw64', 'oneapi') {
    $channel = if ($tool -eq 'oneapi') { $intel } else { $general }
    $alias = "multipad4-$tool-x64-SSE4.2.zip"
    $case = (New-Item -ItemType Directory -Path "$run/$tool").FullName
    gh release download v0.6 --dir $cache --pattern $alias --skip-existing
    if ($LASTEXITCODE) { throw "Cannot download $alias" }
    $null = Invoke-Replay $case $legacy "$cache/$alias"
    $install = Join-Path $case 'install'
    Rename-Item -LiteralPath "$case/contents" -NewName 'install'
    $exe = "$install/multipad4.exe"
    if (![Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($exe)).Contains($alias)) {
        throw "Missing original update channel $alias"
    }
    New-Item -ItemType Directory -Path "$install/data","$install/plugins/disabled","$install/plugins/External","$install/plugins/Config" | Out-Null
    New-Item -ItemType File -Path "$install/.portable" | Out-Null
    $settings = "$install/data/MultiPad4.ini"
    "[Options]`r`nCommand45166=0`r`n[Custom]`r`nPreserve=yes" | Set-Content -LiteralPath $settings -Encoding Unicode
    Move-Item -LiteralPath "$install/plugins/Base64" -Destination "$install/plugins/disabled"
    $preserve = @{}
    foreach ($file in 'user.txt','plugins/External/custom.txt','plugins/Config/local.ini','config/user.xml') {
        Set-Content -LiteralPath "$install/$file" -Value 'Preserve me'
        $preserve[$file] = Get-Digest "$install/$file"
    }
    if ($tool -eq 'mingw64') {
        foreach ($dll in Get-ChildItem -LiteralPath $install -Filter '*.dll') { $preserve[$dll.Name] = Get-Digest $dll.FullName }
    }
    Write-Output "$tool v0.6 $alias $(Get-Digest "$cache/$alias") exe $(Get-Digest $exe)"
    $wrongVersion = $release.Replace('v0.7','v0.8')
    Invoke-Replay $case $wrongVersion "$Packages/$alias" 'The update executable does not match the release version.'
    Invoke-Replay $case $release "$cache/$alias" 'SHA-256 mismatch.'
    if (Get-ChildItem -LiteralPath $install -Directory -Filter '.multipad4-update-*') { throw 'Failed staging not cleaned' }
    $jump = (New-Item -ItemType Directory -Path "$run/$tool-skip").FullName
    Copy-Item -LiteralPath $install -Destination "$jump/install" -Recurse -Force
    foreach ($hop in 'rollback','v0.7','v0.8','skip') {
        if ([UpgradeWindow]::EditorOpen()) { throw 'Close other editors before the drill' }
        if ($hop -eq 'skip') {
            $case = $jump
            $install = Join-Path $case 'install'
            $settings = "$install/data/MultiPad4.ini"
            $exe = "$install/multipad4.exe"
        }
        $zip = switch ($hop) {
            'v0.8' { "$run/$channel" }
            'skip' { "$run/$alias" }
            default { "$Packages/$alias" }
        }
        $json = if ($hop -in 'v0.8','skip') { $next } else { $release }
        $parent = Invoke-Replay $case $json $zip
        $stage = Get-ChildItem -LiteralPath $install -Directory -Filter '.multipad4-update-*'
        $worker = Join-Path $stage.FullName 'runner/multipad4.exe'
        if ((Get-Digest $worker) -ne (Get-Digest $exe)) { throw 'Runner differs from installed app' }
        # Block replacement of a bundled plugin. Only dismiss our own worker's error dialog.
        $rollback = $hop -eq 'rollback'
        $lock = if ($rollback) { [IO.File]::OpenRead("$install/plugins/WebTools/WebTools.dll") }
        try {
            $process = Start-Process -FilePath $worker -ArgumentList "--apply-update $parent `"$settings`"" `
                -WindowStyle Hidden -Environment $environment -WorkingDirectory (Split-Path -Parent $worker) -PassThru
            if ($rollback) {
                $timer = [Diagnostics.Stopwatch]::StartNew()
                while (!$process.HasExited -and $timer.Elapsed.TotalSeconds -lt 15) {
                    $dialog = [UpgradeWindow]::ErrorDialog($process.Id)
                    if ($dialog -ne [IntPtr]::Zero -and [UpgradeWindow]::PostMessage($dialog, 0x10, 0, 0)) { break }
                    Start-Sleep -Milliseconds 50
                }
            }
            if (!$process.WaitForExit(30000)) {
                $process.Kill()
                throw "Worker timed out in $case"
            }
            if ($process.ExitCode -ne [int]$rollback) { throw "Unexpected worker result in $case" }
        } finally { if ($lock) { $lock.Dispose() } }
        if ($rollback) {
            $zip = "$cache/$alias"
            Test-Restart $install $zip $stage.FullName $alias
            Write-Output "$tool rejected both corrupt fixtures and rolled back a locked plugin"
        } else {
            Test-Restart $install $zip $stage.FullName $channel
        }
        foreach ($file in $preserve.Keys) {
            if ((Get-Digest "$install/$file") -ne $preserve[$file]) { throw "Lost $file" }
        }
        Write-Output "$tool $hop $([IO.Path]::GetFileName($zip)) $(Get-Digest $zip) exe $(Get-Digest $exe) restart, cleanup, 8 plugins and preserved files passed"
    }
}
