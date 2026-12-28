#!/usr/bin/env python3
"""Verify HellOS 0.3's wide VBE preference and VGA compatibility in real QEMU."""

import argparse
import contextlib
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from vm_smoke import (
    ROOT, Channel, Failure, Monitor, Shell, accept_channels, client_chardev,
    listener, qemu_path, require, stop_process,
)
from vbe_smoke import FB_MAGIC, read_handoff

EXPECTED = (("std", 1280, 720, 32), ("cirrus", 1024, 768, 24), ("none", 0, 0, 0))


def verify_video(info, width, height, depth):
    if not depth:
        require(info[:12] == (0,) * 12,
                "No-video BIOS should leave a zero graphics handoff", info)
        return
    magic, addr, pitch, w, h, bpp, r, g, b, rs, gs, bs, font = info
    require((magic, w, h, bpp) == (FB_MAGIC, width, height, depth),
            "Wrong VBE geometry/depth", info)
    require(addr >= 0x100000 and pitch >= width * (depth // 8) and
            addr + pitch * height <= 0xffffffff,
            "Invalid physical framebuffer address/pitch", info)
    require((rs, gs, bs) == (8, 8, 8) and all(0 <= p <= depth - 8 for p in (r, g, b)),
            "Incorrect direct-colour masks", info)
    masks = tuple(255 << p for p in (r, g, b))
    require(all(not (masks[a] & masks[b]) for a, b in ((0, 1), (0, 2), (1, 2))),
            "Overlapping direct-colour masks", info)
    require(font in (0, 1), "Incorrect BIOS font flag", font)


def verify_screenshot(monitor, directory, width, height):
    path = directory / "screen.ppm"
    monitor.execute("screendump", {"filename": str(path), "format": "ppm"})
    raw = path.read_bytes()
    header = re.match(rb"P6[ \t\r\n]+(\d+)[ \t\r\n]+(\d+)[ \t\r\n]+255[ \t]*\r?\n", raw)
    require(header is not None, "Invalid QEMU PPM screenshot")
    require(tuple(map(int, header.groups())) == (width, height),
            "Actual screenshot dimensions differ from selected mode", header.groups())
    pixels = memoryview(raw)[header.end():]
    require(len(pixels) == width * height * 3 and
            len({bytes(pixels[i:i+3]) for i in range(0, len(pixels), 2991)}) > 1,
            "Actual framebuffer screenshot is incomplete or blank")


def smoke(qemu, image, mode, width, height, depth, timeout):
    with contextlib.ExitStack() as stack:
        serial_listener = stack.enter_context(listener())
        monitor_listener = stack.enter_context(listener())
        directory = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="hellos-wide-")))
        log_path = directory / "qemu.log"
        log = stack.enter_context(log_path.open("wb"))
        drive = str(image).replace(",", ",,")
        command = [
            qemu, "-no-user-config", "-machine", "pc,accel=tcg", "-m", "64M",
            "-boot", "c", "-display", "none", "-vga", mode, "-nic", "none",
            "-monitor", "none",
            "-drive", f"file={drive},format=raw,if=ide,snapshot=on",
            "-chardev", client_chardev("wide_serial", serial_listener),
            "-serial", "chardev:wide_serial",
            "-chardev", client_chardev("wide_qmp", monitor_listener),
            "-mon", "chardev=wide_qmp,mode=control",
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
            banner = shell.read_prompt()
            require("HellOS 0.3" in banner, "Missing HellOS 0.3 shell banner", banner)
            expected = (f"VBE   {width}x{height} linear framebuffer" if depth else
                        "VBE   Graphics unavailable; console mode")
            require(expected in banner, f"Unexpected kernel VBE status for {mode}", banner)
            monitor.connect()
            info = read_handoff(monitor, directory)
            verify_video(info, width, height, depth)
            result = shell.command("selftest")
            require("memory: PASS" in result and "ramfs: PASS" in result and "FAIL" not in result,
                    "Guest memory/RAMFS selftest failed", result)
            if depth:
                verify_screenshot(monitor, directory, width, height)
            monitor.execute("quit")
            process.wait(timeout=timeout)
            require(process.returncode == 0, "QEMU failed to exit cleanly", process.returncode)
            print(f"PASS -vga {mode}: " +
                  (f"{width}x{height}x{depth}, pitch {info[2]}, real screenshot"
                   if depth else "serial-only fallback, zero graphics handoff") +
                  "; selftest PASS", flush=True)
        except (Failure, OSError, subprocess.SubprocessError) as exc:
            stop_process(process)
            log.flush()
            if serial and serial.transcript:
                print(bytes(serial.transcript[-2000:]).decode("ascii", "backslashreplace"),
                      file=sys.stderr)
            diagnostic = log_path.read_text(encoding="utf-8", errors="replace")
            if diagnostic.strip():
                print(diagnostic[-3000:], file=sys.stderr)
            raise Failure(f"-vga {mode}: {exc}") from exc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", help="Path to qemu-system-i386 or qemu-system-x86_64")
    parser.add_argument("--image", type=Path, default=ROOT / "build" / "0.3" / "HellOS.img")
    parser.add_argument("--timeout", type=float, default=30)
    args = parser.parse_args()
    require(2 <= args.timeout <= 300, "--timeout must be between 2 and 300 seconds")
    image = args.image.resolve()
    require(image.is_file(), f"Disk image missing: {image}")
    qemu = qemu_path(args.qemu)
    for mode, width, height, depth in EXPECTED:
        smoke(qemu, image, mode, width, height, depth, args.timeout)
    print("HELLOS 0.3 BOOT MODES PASS (3 actual QEMU boots)", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"BOOT MODES FAIL: {exc}", file=sys.stderr)
        sys.exit(1)
