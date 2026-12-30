[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BloodExe,
    [string]$Out = "bloodzip.exe"
)
$ErrorActionPreference = 'Stop'
$compiler = (Resolve-Path -LiteralPath $BloodExe).Path
$destination = [IO.Path]::GetFullPath($Out)
if ((& $compiler --version) -notmatch '^blood 0\.0\.26 \(') {
    throw 'BloodZip requires the official Blood 0.0.26 compiler.'
}
Push-Location -LiteralPath $PSScriptRoot
try {
    & $compiler check
    if ($LASTEXITCODE) { throw 'Blood check failed.' }
    & $compiler lint bloodzip
    if ($LASTEXITCODE) { throw 'Blood lint failed.' }
    & $compiler build bloodzip.main -o $destination
    if ($LASTEXITCODE) { throw 'Blood build failed.' }
} finally {
    Pop-Location
}
