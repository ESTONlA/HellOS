param([string]$Toolchain = "")
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$python = Get-Command python.exe -ErrorAction SilentlyContinue
if (-not $python) { throw 'Python 3 is required.' }
$arguments = @("tools/build.py")
if ($Toolchain) { $arguments += @("--toolchain", $Toolchain) }
& $python.Source @arguments
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

