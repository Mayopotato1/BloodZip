param(
    [string]$Out = (Join-Path $PSScriptRoot 'BloodZip-Explorer.exe'),
    [string]$BuildDirectory = (Join-Path $PSScriptRoot 'build')
)
$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Install Visual Studio C++ x64 Build Tools and the Windows SDK.' }
$setup = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$outPath = [IO.Path]::GetFullPath($Out)
New-Item -ItemType Directory -Path $BuildDirectory -Force | Out-Null
Push-Location -LiteralPath $BuildDirectory
try {
    & cmd.exe /d /c (Join-Path $PSScriptRoot 'explorer\native-build.cmd') $setup $outPath
    if ($LASTEXITCODE) { throw 'Native BloodZip Explorer build failed.' }
} finally { Pop-Location }
