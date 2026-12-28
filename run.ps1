param([string]$Qemu = "", [switch]$Serial, [switch]$Legacy)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (-not $Qemu) {
    if (Test-Path ".vm/qemu/qemu-system-i386.exe") {
        $Qemu = (Resolve-Path ".vm/qemu/qemu-system-i386.exe").Path
    } else {
        $command = Get-Command qemu-system-i386.exe -ErrorAction SilentlyContinue
        if ($command) { $Qemu = $command.Source }
    }
}
if (-not $Qemu) { throw 'QEMU not found. See README.md or specify -Qemu.' }
$disk = (Resolve-Path $(if ($Legacy) {"build/HellOS.img"} else {"build/0.2/HellOS.img"})).Path
$disk = $disk.Replace(",", ",,")
$arguments = @("-no-user-config", "-machine", "pc,accel=tcg", "-m", "64", "-boot", "c",
    "-drive", "file=$disk,format=raw,if=ide,snapshot=on", "-nic", "none",
    "-name", $(if ($Legacy) {"HellOS 0.1"} else {"HellOS 0.2"}))
if (Test-Path (Join-Path (Split-Path $Qemu) "share/bios-256k.bin")) {
    $arguments += @("-L", (Join-Path (Split-Path $Qemu) "share"))
}
if ($Serial) { $arguments += @("-display", "none", "-serial", "stdio", "-monitor", "none") }
else { $arguments += @("-display", "sdl", "-serial", "null", "-monitor", "none") }
& $Qemu @arguments
exit $LASTEXITCODE



