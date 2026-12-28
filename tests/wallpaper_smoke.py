#!/usr/bin/env python3
"""Exercise the actual HellOS 0.3 wallpaper settings with QEMU mouse input."""

import contextlib
from pathlib import Path
import struct
import subprocess
import tempfile
import time

from vm_smoke import (
    ROOT, Channel, Monitor, Shell, accept_channels, client_chardev,
    listener, qemu_path, require, stop_process,
)
from desktop_smoke import Desktop


def verify_theme(before, after):
    require(before.diff(after, (25, 100, 160, 100)) > 1500,
            "Wallpaper did not visibly change")


def screenshot(desk, name):
    desk.save(ROOT / "build" / "0.3" / name)


def main():
    qemu = qemu_path(None)
    image = ROOT / "build" / "0.3" / "HellOS.img"
    with contextlib.ExitStack() as stack:
        serial_listener = stack.enter_context(listener())
        monitor_listener = stack.enter_context(listener())
        temp = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="hellos-wallpaper-")))
        data = temp / "data.img"
        with data.open("wb") as file:
            file.write(struct.pack("<8sII", b"HELLOD03", 1, 32768))
            file.truncate(16777216)
        log = stack.enter_context((temp / "qemu.log").open("wb"))
        command = [
            qemu, "-no-user-config", "-machine", "pc,accel=tcg", "-m", "64M",
            "-boot", "c", "-display", "none", "-vga", "std", "-nic", "none",
            "-monitor", "none",
            "-drive", f"file={image},format=raw,if=ide,index=0,snapshot=on",
            "-drive", f"file={data},format=raw,if=ide,index=1,cache=writeback",
            "-chardev", client_chardev("wall_serial", serial_listener),
            "-serial", "chardev:wall_serial",
            "-chardev", client_chardev("wall_qmp", monitor_listener),
            "-mon", "chardev=wall_qmp,mode=control",
        ]
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        stack.callback(stop_process, process)
        sockets = accept_channels(process, {
            "serial": serial_listener, "monitor": monitor_listener,
        }, 30)
        for sock in sockets.values():
            stack.enter_context(sock)
        shell = Shell(Channel(sockets["serial"], process, 30, "serial"))
        monitor = Monitor(Channel(sockets["monitor"], process, 30, "QMP"))
        banner = shell.read_prompt()
        require("HellOS 0.3" in banner and "UI    Wallpaper loaded" in banner,
                "Autumn wallpaper was not loaded at boot", banner)
        monitor.connect()
        desk = Desktop(monitor, temp)
        desk.y = desk.h * 2 // 3
        time.sleep(0.7)
        autumn = desk.frame()
        screenshot(desk, "autumn-desktop.png")
        step = max(34, min(46, desk.w // 29))
        desk.click((desk.w - 11 * step) // 2 + 2 * step + step // 2, desk.h - 23)
        desk.click(417, 180)
        screenshot(desk, "wallpaper-settings.png")
        desk.click(450, 273)
        time.sleep(0.7)
        galaxy = desk.frame()
        verify_theme(autumn, galaxy)
        require(shell.command("cat .wallpaper").strip() == "1", "Galaxy selection was not saved")
        screenshot(desk, "galaxy-settings.png")
        print("PASS: Galaxy changes the actual framebuffer and persists", flush=True)
        desk.click(450, 309)
        time.sleep(0.7)
        gradient = desk.frame()
        verify_theme(galaxy, gradient)
        require(shell.command("cat .wallpaper").strip() == "2", "Gradient selection was not saved")
        print("PASS: Gradient is rendered and persisted", flush=True)
        desk.click(450, 237)
        time.sleep(0.7)
        restored = desk.frame()
        require(autumn.diff(restored, (25, 100, 160, 100)) == 0,
                "Re-selecting Autumn did not restore original pixels")
        require(shell.command("cat .wallpaper").strip() == "0", "Autumn selection was not saved")
        print("PASS: Autumn can be restored exactly", flush=True)
        desk.click(450, 273)
        time.sleep(0.5)
        shell.reboot()
        banner = shell.read_prompt()
        require("HellOS 0.3" in banner and "UI    Wallpaper loaded" in banner,
                "Wallpaper did not initialize after reboot", banner)
        time.sleep(0.8)
        rebooted = desk.frame()
        require(galaxy.diff(rebooted, (25, 100, 160, 100)) == 0,
                "Saved wallpaper was not restored by guest reboot")
        require(shell.command("cat .wallpaper").strip() == "1", "Saved choice was lost")
        result = shell.command("selftest")
        require("memory: PASS" in result and "ramfs: PASS" in result and "FAIL" not in result,
                "Selftest failed after switching wallpapers", result)
        print("PASS: selected wallpaper restored after guest reboot; memory and RAMFS selftests PASS", flush=True)
        monitor.execute("quit")
        process.wait(timeout=30)
        require(process.returncode == 0, "QEMU failed to exit cleanly")
    print("HELLOS WALLPAPER SETTINGS PASS", flush=True)


if __name__ == "__main__":
    main()

