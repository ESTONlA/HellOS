param([string]$Toolchain = "")
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$python = Get-Command python.exe -ErrorAction SilentlyContinue
$localPython = Get-ChildItem "$env:LOCALAPPDATA/Programs/Python/Python*/python.exe" -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if ($python -and $python.Source -notlike "*WindowsApps*") {
    $pythonPath = $python.Source
} elseif ($localPython) {
    $pythonPath = $localPython.FullName
} else {
    throw 'Python 3 is required.'
}
$arguments = @("tools/build.py")
if ($Toolchain) { $arguments += @("--toolchain", $Toolchain) }
& $pythonPath @arguments
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
