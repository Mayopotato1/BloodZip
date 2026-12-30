[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$classes = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\Classes',$true)
if ($null -ne $classes) {
    try {
        $keys = @('BloodZip.Explorer.PackMenu','BloodZip.Explorer.ExtractMenu','AllFilesystemObjects\shell\BloodZip.Explorer.Pack')
        $keys += @('.zip','.zst','.zstd','.lz4') | ForEach-Object { "SystemFileAssociations\$_\shell\BloodZip.Explorer.Extract" }
        $keys += 1..5 | ForEach-Object { 'CLSID\{6AD96DA5-7738-41B8-BF58-6EAB7AD5890' + $_ + '}' }
        foreach ($key in $keys) { $classes.DeleteSubKeyTree($key,$false) }
    } finally { $classes.Dispose() }
}
if (-not ('BloodZipShellRefresh' -as [type])) {
    Add-Type 'using System; using System.Runtime.InteropServices; public static class BloodZipShellRefresh { [DllImport("shell32.dll")] public static extern void SHChangeNotify(int id, uint flags, IntPtr a, IntPtr b); }'
}
[BloodZipShellRefresh]::SHChangeNotify(0x08000000,0,[IntPtr]::Zero,[IntPtr]::Zero)
Write-Output 'BloodZip menus removed for the current user.'
