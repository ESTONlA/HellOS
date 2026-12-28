#!/usr/bin/env python3
"""Boot HellOS in three real QEMU video configurations and verify the VBE handoff."""

import argparse
import contextlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from vm_smoke import (
    ROOT, Channel, Failure, Monitor, Shell, accept_channels, client_chardev,
    listener, qemu_path, require, stop_process,
)

WIDTH = 1024
HEIGHT = 768
FB_MAGIC = 0x31424648
HANDOFF = 0x6000
HANDOFF_SIZE = 13 * 4
MODES = (("std", 32), ("cirrus", 24), ("none", 0))


def read_handoff(monitor, directory):
    path = directory / "framebuffer.bin"
    monitor.execute("pmemsave", {
        "val": HANDOFF,
        "size": HANDOFF_SIZE,
        "filename": str(path),
    })
    raw = path.read_bytes()
    require(len(raw) == HANDOFF_SIZE, "Incorrect framebuffer handoff size", len(raw))
    return struct.unpack("<13I", raw)


def verify_handoff(info, expected_bpp):
    magic, addr, pitch, width, height, bpp, red, green, blue, rs, gs, bs, font = info
    require(font in (0, 1), "Invalid BIOS font validity flag", font)
    if expected_bpp == 0:
        require(info[:12] == (0,) * 12,
                "No-video BIOS must leave the framebuffer handoff zero", info)
        return
    require((magic, width, height, bpp) == (FB_MAGIC, WIDTH, HEIGHT, expected_bpp),
            "Wrong framebuffer mode or depth", info)
    require(addr >= 0x100000 and pitch >= width * (bpp // 8) and
            addr + pitch * height <= 0xffffffff,
            "Invalid physical framebuffer address or row pitch", info)
    require((rs, gs, bs) == (8, 8, 8),
            "Expected eight-bit direct-colour channels", info)
    require(all(pos <= bpp - 8 for pos in (red, green, blue)),
            "Pixel channel extends beyond framebuffer depth", info)
    masks = tuple(0xff << pos for pos in (red, green, blue))
    require(all(not (masks[a] & masks[b]) for a, b in ((0, 1), (0, 2), (1, 2))),
            "Overlapping framebuffer channel masks", info)


def verify_screenshot(monitor, directory):
    path = directory / "screen.ppm"
    monitor.execute("screendump", {"filename": str(path), "format": "ppm"})
    raw = path.read_bytes()
    header = re.match(rb"P6[ \t\r\n]+(\d+)[ \t\r\n]+(\d+)[ \t\r\n]+255[ \t]*\r?\n", raw)
    require(header is not None, "Actual QEMU screenshot has an invalid PPM header")
    dimensions = tuple(map(int, header.groups()))
    require(dimensions == (WIDTH, HEIGHT),
            "Actual QEMU screenshot has incorrect dimensions", dimensions)
    pixels = memoryview(raw)[header.end():]
    require(len(pixels) == WIDTH * HEIGHT * 3, "Incomplete actual framebuffer screenshot")
    colors = {bytes(pixels[offset:offset + 3]) for offset in range(0, len(pixels), 3 * 997)}
    require(len(colors) > 1, "QEMU screenshot is uniformly blank")
    return dimensions


def smoke_case(qemu, image, variant, bpp, timeout):
    drive = str(image).replace(",", ",,")
    with contextlib.ExitStack() as stack:
        serial_listener = stack.enter_context(listener())
        monitor_listener = stack.enter_context(listener())
        directory = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="hellos-vbe-")))
        log_path = directory / "qemu.log"
        log = stack.enter_context(log_path.open("wb"))
        command = [
            qemu, "-no-user-config", "-machine", "pc,accel=tcg", "-m", "64M",
            "-boot", "c", "-display", "none", "-vga", variant, "-nic", "none",
            "-monitor", "none",
            "-drive", f"file={drive},format=raw,if=ide,snapshot=on",
            "-chardev", client_chardev("vbe_serial", serial_listener),
            "-serial", "chardev:vbe_serial",
            "-chardev", client_chardev("vbe_qmp", monitor_listener),
            "-mon", "chardev=vbe_qmp,mode=control",
        ]
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        stack.callback(stop_process, process)
        serial = None
        try:
            sockets = accept_channels(process, {
                "serial": serial_listener, "monitor": monitor_listener,
            }, timeout)
            for sock in sockets.values():
                stack.enter_context(sock)
            serial = Channel(sockets["serial"], process, timeout, "serial")
            monitor = Monitor(Channel(sockets["monitor"], process, timeout, "QMP"))
            shell = Shell(serial)
            banner = shell.boot()
            require("HellOS 0.2" in banner, "Missing HellOS 0.2 banner", banner)
            expected = ("VBE   1024x768 linear framebuffer" if bpp
                        else "VBE   Graphics unavailable; console mode")
            require(expected in banner, f"Unexpected kernel VBE status for {variant}", banner)
            monitor.connect()
            status = monitor.execute("query-status")
            require(status.get("running") is True, "QEMU guest CPU is not running", status)

            result = shell.command("selftest")
            require("memory: PASS" in result and "ramfs: PASS" in result and
                    "FAIL" not in result, "Guest memory/RAMFS selftest failed", result)
            memory = shell.command("mem")
            match = re.search(r"Managed: (\d+) KiB\s+Free: (\d+) KiB", memory)
            require(match is not None, "Missing guest memory counters", memory)
            managed, free = map(int, match.groups())
            require(0 < free <= managed <= 64 * 1024 and managed >= 60 * 1024,
                    "Unexpected memory statistics for a 64 MiB VM", memory)

            info = read_handoff(monitor, directory)
            verify_handoff(info, bpp)
            if bpp:
                width, height = verify_screenshot(monitor, directory)
                status_text = f"{width}x{height}x{bpp}, pitch {info[2]}, actual screenshot"
            else:
                status_text = "serial-only fallback, zero framebuffer handoff"

            monitor.execute("quit")
            process.wait(timeout=timeout)
            require(process.returncode == 0, "QEMU did not exit cleanly", process.returncode)
            print(f"PASS -vga {variant}: {status_text}; selftest PASS; "
                  f"{free}/{managed} KiB free", flush=True)
        except (Failure, OSError, subprocess.SubprocessError) as exc:
            stop_process(process)
            log.flush()
            if serial and serial.transcript:
                tail = bytes(serial.transcript[-2000:]).decode("ascii", "backslashreplace")
                print(f"{variant} guest transcript tail:\n{tail}", file=sys.stderr)
            diagnostic = log_path.read_text(encoding="utf-8", errors="replace")
            if diagnostic.strip():
                print(f"{variant} QEMU diagnostics:\n{diagnostic[-3000:]}", file=sys.stderr)
            raise Failure(f"-vga {variant}: {exc}") from exc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", help="Path to qemu-system-i386 or qemu-system-x86_64")
    parser.add_argument("--image", type=Path, default=ROOT / "build" / "0.2" / "HellOS.img")
    parser.add_argument("--timeout", type=float, default=30.0, help="Seconds per VM response")
    args = parser.parse_args()
    require(2 <= args.timeout <= 300, "--timeout must be between 2 and 300 seconds")
    image = args.image.resolve()
    require(image.is_file(), f"Disk image missing: {image}")
    qemu = qemu_path(args.qemu)
    for variant, bpp in MODES:
        smoke_case(qemu, image, variant, bpp, args.timeout)
    print("VBE SMOKE PASS (3 actual QEMU boots)", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"VBE SMOKE FAIL: {exc}", file=sys.stderr)
        sys.exit(1)
