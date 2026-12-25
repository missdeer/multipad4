param(
    [Parameter(Mandatory = $true)]
    [string]$Directory
)

$ErrorActionPreference = 'Stop'
$sourceDirectory = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../config'))
$packageDirectory = [IO.Path]::GetFullPath((Join-Path $Directory 'config'))

foreach ($required in @('languages/default.xml', 'themes/light.xml', 'themes/dark.xml', 'NOTEPAD4-LICENSE.txt')) {
    $source = Join-Path $sourceDirectory $required
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Required configuration source is missing: $source"
    }
}

$files = @(Get-ChildItem -LiteralPath $sourceDirectory -File -Recurse)
foreach ($file in $files) {
    $relative = $file.FullName.Substring($sourceDirectory.Length).TrimStart('\', '/')
    $packaged = Join-Path $packageDirectory $relative
    if (!(Test-Path -LiteralPath $packaged -PathType Leaf)) {
        throw "Packaged configuration is missing: $packaged"
    }
    if ((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash -ne
        (Get-FileHash -LiteralPath $packaged -Algorithm SHA256).Hash) {
        throw "Packaged configuration differs from its source: $packaged"
    }
}
Write-Output "Verified $($files.Count) runtime configuration files in $packageDirectory"

# Ask Windows to parse the embedded manifest without executing an unsupported ISA or elevating the helper.
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class RuntimeManifest {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct ACTCTX {
        public uint size, flags;
        public string source;
        public ushort architecture, language;
        public IntPtr assemblyDirectory, resourceName, applicationName, module;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateActCtx(ref ACTCTX context);
    [DllImport("kernel32.dll")]
    private static extern void ReleaseActCtx(IntPtr handle);

    public static void Verify(string path) {
        var context = new ACTCTX {
            size = (uint)Marshal.SizeOf<ACTCTX>(), source = path,
            flags = 8, resourceName = (IntPtr)1 // ACTCTX_FLAG_RESOURCE_NAME_VALID, process manifest
        };
        var handle = CreateActCtx(ref context);
        if (handle == (IntPtr)(-1)) {
            int error = Marshal.GetLastWin32Error();
            throw new Win32Exception(error, $"Invalid activation context for {path} (Windows error {error})");
        }
        ReleaseActCtx(handle);
    }
}
'@
foreach ($name in 'multipad4.exe', 'multipad4-registry.exe') {
    $path = (Get-Item -LiteralPath (Join-Path $Directory $name)).FullName
    [RuntimeManifest]::Verify($path)
    Write-Output "Verified Windows activation context for $path"
}
