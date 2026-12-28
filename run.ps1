param(
    [string]$Qemu = "",
    [switch]$Serial,
    [switch]$Legacy,
    [ValidateSet("0.1","0.2","0.3")][string]$Version = "0.3"
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if ($Legacy) { $Version = "0.1" }
if (-not $Qemu) {
    if (Test-Path ".vm/qemu/qemu-system-i386.exe") {
        $Qemu = (Resolve-Path ".vm/qemu/qemu-system-i386.exe").Path
    } else {
        $command = Get-Command qemu-system-i386.exe -ErrorAction SilentlyContinue
        if ($command) { $Qemu = $command.Source }
    }
}
if (-not $Qemu) { throw 'QEMU not found. See README.md or specify -Qemu.' }
$relative = if ($Version -eq "0.1") {"build/HellOS.img"} else {"build/$Version/HellOS.img"}
$disk = (Resolve-Path $relative).Path.Replace(",", ",,")
$arguments = @("-no-user-config", "-machine", "pc,accel=tcg", "-m", "64", "-boot", "c",
    "-drive", "file=$disk,format=raw,if=ide,index=0,snapshot=on", "-nic", "none",
    "-rtc", "base=localtime", "-name", "HellOS $Version")
if ($Version -eq "0.3") {
    $python = Get-Command python.exe -ErrorAction SilentlyContinue
    $localPython = Get-ChildItem "$env:LOCALAPPDATA/Programs/Python/Python*/python.exe" -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if ($localPython -and (!$python -or $python.Source -like "*WindowsApps*")) {
        & $localPython.FullName tools/create_data.py
    } else {
        & $python.Source tools/create_data.py
    }
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $data = (Resolve-Path "data/HellOS-data.img").Path.Replace(",", ",,")
    $arguments += @("-drive", "file=$data,format=raw,if=ide,index=1,cache=writeback")
}
if (Test-Path (Join-Path (Split-Path $Qemu) "share/bios-256k.bin")) {
    $arguments += @("-L", (Join-Path (Split-Path $Qemu) "share"))
}
if ($Serial) { $arguments += @("-display", "none", "-serial", "stdio", "-monitor", "none") }
else { $arguments += @("-display", "sdl", "-serial", "null", "-monitor", "none") }
& $Qemu @arguments
exit $LASTEXITCODE

