[CmdletBinding()]
param([string]$Folder)
$ErrorActionPreference = 'Stop'
if (-not $Folder) { $Folder = $PSScriptRoot }
$Folder = (Resolve-Path -LiteralPath $Folder).Path
$launcher = Join-Path $Folder 'BloodZip-Explorer.exe'
foreach ($file in @($launcher,(Join-Path $Folder 'bloodzip.exe'))) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
}
$classes = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\Classes')
function Set-Key([string]$Path, [hashtable]$Values) {
    $key = $classes.CreateSubKey($Path)
    try { foreach ($name in $Values.Keys) { $key.SetValue($name,[string]$Values[$name],[Microsoft.Win32.RegistryValueKind]::String) } }
    finally { $key.Dispose() }
}
function Add-Verb($menu,$order,$name,$action,$index) {
    $clsid = '{6AD96DA5-7738-41B8-BF58-6EAB7AD5890' + $index + '}'
    Set-Key "CLSID\$clsid" @{''="BloodZip Explorer $name"}
    Set-Key "CLSID\$clsid\LocalServer32" @{''=('"{0}" --server {1}' -f $launcher,$action)}
    Set-Key "$menu\shell\$order" @{''=$name; MUIVerb=$name; MultiSelectModel='Player'}
    Set-Key "$menu\shell\$order\command" @{''=''; DelegateExecute=$clsid}
}
try {
    $pack = 'BloodZip.Explorer.PackMenu'
    $extract = 'BloodZip.Explorer.ExtractMenu'
    Add-Verb $pack '01' 'Compress to ZIP' pack 1
    Add-Verb $pack '02' 'Compress with BloodZip...' pack-options 2
    Add-Verb $extract '01' 'Extract with BloodZip...' extract-options 3
    Add-Verb $extract '02' 'Extract here' extract-here 4
    Add-Verb $extract '03' 'Extract to folder' extract-folder 5
    Set-Key 'AllFilesystemObjects\shell\BloodZip.Explorer.Pack' @{
        ''=''; MUIVerb='BloodZip'; ExtendedSubCommandsKey=$pack; MultiSelectModel='Player'
    }
    foreach ($extension in @('.zip','.zst','.zstd','.lz4')) {
        Set-Key "SystemFileAssociations\$extension\shell\BloodZip.Explorer.Extract" @{
            ''=''; MUIVerb='BloodZip Extract'; ExtendedSubCommandsKey=$extract; MultiSelectModel='Player'
        }
    }
} finally { $classes.Dispose() }
if (-not ('BloodZipShellRefresh' -as [type])) {
    Add-Type 'using System; using System.Runtime.InteropServices; public static class BloodZipShellRefresh { [DllImport("shell32.dll")] public static extern void SHChangeNotify(int id, uint flags, IntPtr a, IntPtr b); }'
}
[BloodZipShellRefresh]::SHChangeNotify(0x08000000,0,[IntPtr]::Zero,[IntPtr]::Zero)
Write-Output 'BloodZip menus registered for the current user. In Windows 11 use Show more options.'
