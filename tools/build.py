from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import struct
import zlib
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "0.3"
SECTOR = 512
STAGE2_SECTORS = 8
KERNEL_LIMIT = 127 * SECTOR
DISK_SIZE = 16 * 1024 * 1024

def toolchain(explicit: str | None) -> tuple[dict[str, str], dict[str, str], bool]:
    env = os.environ.copy()
    if explicit:
        env["PATH"] = str(Path(explicit).resolve()) + os.pathsep + env.get("PATH", "")
    elif os.name == "nt":
        candidates = [Path("C:/msys64/mingw64/bin"), Path("C:/msys64/ucrt64/bin")]
        for base in candidates:
            if all((base / (name + ".exe")).is_file() for name in ("gcc", "as", "ld", "objcopy")):
                env["PATH"] = str(base) + os.pathsep + env.get("PATH", "")
                break
    tools = {}
    for name in ("gcc", "as", "ld", "objcopy"):
        exe = shutil.which(name, path=env.get("PATH"))
        if exe is None:
            raise RuntimeError(f"Missing {name}; install GNU GCC/binutils or pass --toolchain PATH.")
        tools[name] = exe
    target = subprocess.check_output([tools["gcc"], "-dumpmachine"], env=env, text=True).strip()
    return tools, env, "mingw" in target

def run(command, env):
    subprocess.run([str(x) for x in command], check=True, cwd=ROOT, env=env)

def build(explicit: str | None) -> None:
    tools, env, coff = toolchain(explicit)
    OUT.mkdir(parents=True, exist_ok=True)
    obj = OUT / "obj"
    obj.mkdir(exist_ok=True)
    flags = ["-m32", "-march=i386", "-std=c11", "-Os", "-ffreestanding",
             "-fno-builtin", "-fno-stack-protector", "-fno-pic", "-fno-pie",
             "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
             "-fno-tree-loop-distribute-patterns", "-mno-sse", "-mno-mmx",
             "-Wall", "-Wextra", "-Werror", "-I", ROOT / "include"]
    boot_obj = obj / "boot.o"
    run([tools["as"], "--32", ROOT / "boot/boot.S", "-o", boot_obj], env)
    run([tools["objcopy"], "-O", "binary", "-j", ".text", boot_obj, OUT / "boot.bin"], env)
    stage2_obj = obj / "stage2.o"
    run([tools["as"], "--32", ROOT / "boot/stage2.S", "-o", stage2_obj], env)
    run([tools["objcopy"], "-O", "binary", "-j", ".text", stage2_obj, OUT / "stage2.bin"], env)
    entry_obj = obj / "entry.o"
    irq_obj = obj / "interrupts.o"
    asm_flags = [] if coff else ["--defsym", "HELLOS_ELF=1"]
    run([tools["as"], "--32", *asm_flags, ROOT / "kernel/entry.S", "-o", entry_obj], env)
    run([tools["as"], "--32", ROOT / "kernel/interrupts.S", "-o", irq_obj], env)
    objects = [entry_obj, irq_obj]
    for src in sorted((ROOT / "kernel").glob("*.c")):
        dest = obj / (src.stem + ".o")
        run([tools["gcc"], *flags, "-c", src, "-o", dest], env)
        objects.append(dest)
    linked = OUT / ("kernel.pe" if coff else "kernel.elf")
    link_flags = ["-mi386pe", "--image-base", "0", "--section-alignment", "16",
                  "--file-alignment", "16"] if coff else ["-m", "elf_i386"]
    run([tools["ld"], *link_flags, "-e", "kernel_entry", "-nostdlib", "-T", ROOT / "kernel/linker.ld",
         "-Map", OUT / "kernel.map", "-o", linked, *objects], env)
    run([tools["objcopy"], "-O", "binary", "-j", ".text", "-j", ".rodata", "-j", ".data",
         linked, OUT / "kernel.bin"], env)
    boot = (OUT / "boot.bin").read_bytes()
    stage2 = (OUT / "stage2.bin").read_bytes()
    kernel = (OUT / "kernel.bin").read_bytes()
    if len(boot) != SECTOR or boot[-2:] != b"\x55\xaa":
        raise RuntimeError("Invalid BIOS boot sector")
    if stage2[:6] != b"\xeb\x04H2OS" or not 6 <= len(stage2) <= STAGE2_SECTORS * SECTOR:
        raise RuntimeError("Stage 2 marker or size invalid")
    if kernel[:6] != b"\xeb\x04HOS1":
        raise RuntimeError("Kernel entry marker missing; entry is not first")
    if not 6 <= len(kernel) <= KERNEL_LIMIT:
        raise RuntimeError(f"Kernel size {len(kernel)} exceeds {KERNEL_LIMIT} byte bootloader limit")
    tmp = OUT / "HellOS.img.tmp"
    with tmp.open("wb") as fd:
        fd.write(boot)
        fd.write(stage2.ljust(STAGE2_SECTORS * SECTOR, b"\x00"))
        fd.write(kernel)
        for name, filename, lba in (
            ("Galaxy", "wallpaper.rgb565", 136),
            ("Autumn", "autumn.rgb565", 3072),
        ):
            asset = ROOT / "assets" / filename
            if not asset.is_file():
                print(f"{name} wallpaper missing")
                continue
            pixels = asset.read_bytes()
            if len(pixels) != 960 * 540 * 2:
                raise RuntimeError(f"{name} wallpaper must be 960x540 RGB565")
            header = struct.pack("<8sIIII", b"HELLOWP1", 960, 540, len(pixels), zlib.crc32(pixels))
            fd.seek(lba * SECTOR)
            fd.write(header.ljust(SECTOR, b"\x00"))
            fd.write(pixels)
            print(f"Packed verified {name} wallpaper at LBA{lba}")
        desktop = (ROOT / "assets/desktop.bin").read_bytes()
        if len(desktop) != 286799 or desktop[:4] != b"HUI1":
            raise RuntimeError("Invalid desktop atlas")
        fd.seek(2304 * SECTOR)
        fd.write(desktop)
        fd.truncate(DISK_SIZE)
    disk = OUT / "HellOS.img"
    tmp.replace(disk)
    print(f"Boot: {len(boot)} bytes; stage2: {len(stage2)} bytes; kernel: {len(kernel)} / {KERNEL_LIMIT} bytes")
    print(f"Disk: {disk} ({disk.stat().st_size} bytes)")
    print("SHA256:", hashlib.sha256(disk.read_bytes()).hexdigest())

def package_disks() -> None:
    raw = OUT / "HellOS.img"
    subprocess.run([sys.executable, str(ROOT / "tools/package_vm.py"), str(raw),
                    str(OUT / "HellOS.vhd")], check=True, cwd=ROOT)
    local = ROOT / ".vm/qemu/qemu-img.exe"
    qemu_img = str(local) if local.is_file() else shutil.which("qemu-img")
    if not qemu_img:
        print("qemu-img not found: raw and VHD ready. VDI/VMDK were not rebuilt.")
        return
    for fmt in ("vdi", "vmdk"):
        final = OUT / ("HellOS." + fmt)
        with tempfile.TemporaryDirectory(prefix="package-", dir=OUT) as staging:
            temporary = Path(staging) / final.name
            subprocess.run([qemu_img, "convert", "-f", "raw", "-O", fmt,
                            str(raw), str(temporary)], check=True)
            subprocess.run([qemu_img, "compare", "-f", "raw", "-F", fmt,
                            str(raw), str(temporary)], check=True)
            temporary.replace(final)
        print(f"Verified {fmt.upper()}: {final}")


def main():
    parser = argparse.ArgumentParser(description="Build HellOS's freestanding BIOS/i386 disk image")
    parser.add_argument("--toolchain", help="Path to GNU compiler and binutils directory")
    parser.add_argument("--raw-only", action="store_true", help="Build just the raw image")
    args = parser.parse_args()
    try:
        build(args.toolchain)
        if not args.raw_only:
            package_disks()
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"Build failed: {exc}", file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())





