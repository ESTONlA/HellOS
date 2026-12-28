#!/usr/bin/env python3
"""Exercise HellOS's real graphical desktop through QEMU mouse/keyboard input."""

import argparse
import contextlib
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from vm_smoke import (
    ROOT, Channel, Failure, Monitor, Shell, accept_channels, client_chardev,
    listener, qemu_path, require, stop_process,
)


class Frame:
    def __init__(self, path):
        with path.open("rb") as f:
            require(f.readline().strip() == b"P6", "Invalid VGA screenshot")
            line = f.readline()
            while line.startswith(b"#"):
                line = f.readline()
            self.w, self.h = map(int, line.split())
            require(f.readline().strip() == b"255", "Unsupported VGA pixel format")
            self.pixels = f.read()
        require(len(self.pixels) == self.w * self.h * 3, "Incomplete VGA screenshot")

    def color(self, x, y):
        i = (y * self.w + x) * 3
        return int.from_bytes(self.pixels[i:i+3], "big")

    def diff(self, other, rect=None):
        require((self.w, self.h) == (other.w, other.h), "Display size changed unexpectedly")
        x, y, w, h = rect or (0, 0, self.w, self.h)
        total = 0
        for row in range(max(y, 0), min(y+h, self.h), 2):
            for col in range(max(x, 0), min(x+w, self.w), 2):
                i = (row * self.w + col) * 3
                if self.pixels[i:i+3] != other.pixels[i:i+3]:
                    total += 1
        return total

    def count_color(self, rgb, rect):
        x, y, w, h = rect
        total = 0
        value = int(rgb).to_bytes(3, "big")
        for row in range(max(y, 0), min(y+h, self.h)):
            for col in range(max(x, 0), min(x+w, self.w)):
                i = (row * self.w + col) * 3
                if self.pixels[i:i+3] == value:
                    total += 1
        return total


class Desktop:
    def __init__(self, monitor, temporary):
        self.monitor = monitor
        self.temporary = temporary
        self.n = 0
        initial = self.frame()
        self.w, self.h = initial.w, initial.h
        self.x, self.y = self.w // 2, self.h // 2

    def hmp(self, command):
        result = self.monitor.execute("human-monitor-command", {"command-line": command})
        require(not result, "QEMU input command rejected", result)

    def frame(self):
        time.sleep(0.13)
        self.n += 1
        file = self.temporary / f"view-{self.n}.ppm"
        self.monitor.execute("screendump", {"filename": str(file.resolve()), "format": "ppm"})
        return Frame(file)

    def save(self, file):
        file.parent.mkdir(parents=True, exist_ok=True)
        self.monitor.execute("screendump", {"filename": str(file.resolve()), "format": "png"})

    def move(self, x, y):
        while (self.x, self.y) != (x, y):
            dx = max(-64, min(64, x - self.x))
            dy = max(-64, min(64, y - self.y))
            self.hmp(f"mouse_move {dx} {dy}")
            self.x += dx
            self.y += dy
            time.sleep(0.055)

    def button(self, down):
        self.hmp(f"mouse_button {1 if down else 0}")
        time.sleep(0.12)

    def click(self, x, y):
        self.move(x, y)
        self.button(True)
        self.button(False)

    def drag(self, x, y, target_x, target_y):
        self.move(x, y)
        self.button(True)
        self.move(target_x, target_y)
        self.button(False)

    def keys(self, *keys):
        for key in keys:
            self.monitor.sendkey(key)


def run_suite(serial, monitor, temporary, screenshot):
    shell = Shell(serial)
    banner = shell.boot()
    require("HellOS 0.2" in banner and "VBE   1024x768 linear framebuffer" in banner,
            "Desktop framebuffer not initialized", banner)
    require("INPUT PS/2 mouse" in banner, "Mouse initialization did not succeed", banner)
    monitor.connect()
    desk = Desktop(monitor, temporary)
    initial = desk.frame()
    require((desk.w, desk.h) == (1024, 768), "Unexpected desktop size", (desk.w, desk.h))
    require(len(set(initial.pixels[i:i+3] for i in range(0, len(initial.pixels), 3))) > 10,
            "Framebuffer appears blank")
    print("PASS real VBE desktop, framebuffer and PS/2 AUX initialization", flush=True)

    desk.keys("e", "c", "h", "o", "spc", "g", "u", "i", "ret")
    require(shell.read_prompt().splitlines()[-1:] == ["gui"],
            "Hardware keys did not reach focused graphical terminal")
    print("PASS real PS/2 keyboard to native terminal and shell", flush=True)

    before_drag = desk.frame()
    desk.drag(400, 76, 460, 121)
    after_drag = desk.frame()
    require(before_drag.diff(after_drag, (132,62,820,545)) > 2500,
            "Dragging terminal did not move its framebuffer content")
    print("PASS graphical window drag through PS/2 mouse", flush=True)

    before_resize = desk.frame()
    desk.drag(948, 593, 978, 623)
    after_resize = desk.frame()
    require(before_resize.diff(after_resize, (900,530,115,130)) > 400,
            "Resize did not change the window's bottom-right corner")
    print("PASS resize using actual window border", flush=True)

    desk.click(918, 120)
    minimized = desk.frame()
    require(after_resize.diff(minimized, (190,110,790,510)) > 12000,
            "Minimize did not hide terminal")
    desk.click(192, 752)
    restored = desk.frame()
    require(minimized.diff(restored, (190,110,790,510)) > 12000,
            "Taskbar did not restore terminal")
    print("PASS minimize and taskbar restore", flush=True)

    desk.click(942, 120)
    maximized = desk.frame()
    require(restored.diff(maximized, (0,28,1024,708)) > 15000,
            "Maximize did not fill work area")
    desk.click(984, 41)
    normal = desk.frame()
    require(maximized.diff(normal, (0,28,1024,708)) > 15000,
            "Restore did not restore normal frame")
    print("PASS maximize and restore", flush=True)

    desk.click(66, 290)
    notes = desk.frame()
    require(normal.diff(notes, (202,88,600,380)) > 6000, "Notes did not open")
    desk.keys("h", "e", "l", "l", "o", "spc", "h", "e", "l", "l", "o", "s")
    edited = desk.frame()
    require(notes.diff(edited, (210,155,580,80)) > 20, "Notes did not render keyboard edits")
    desk.click(241, 130)
    require(shell.command("cat notes.txt") == "hello hellos\n",
            "Saving through GUI Notes did not create actual RAM file")
    print("PASS native Notes typing and Save to actual RAMFS", flush=True)
    if screenshot:
        desk.save(screenshot.with_name("HellOS-notes.png"))

    desk.click(66, 146)
    files = desk.frame()
    require(edited.diff(files, (180,95,520,358)) > 5000, "Files did not open")
    desk.click(225, 222)
    selected = desk.frame()
    require(selected.count_color(0x394244, (183,121,250,300)) > 100,
            "File manager did not display selected row")
    desk.click(653, 137)
    require(shell.command("cat notes.txt") == "hello hellos\n",
            "First delete click did not preserve data for confirmation")
    desk.click(653, 137)
    require("RAMFS: file not found" in shell.command("cat notes.txt"),
            "Confirmed GUI deletion did not remove the actual file")
    print("PASS graphical file list, selection, confirmed delete", flush=True)
    if screenshot:
        desk.save(screenshot.with_name("HellOS-files.png"))

    desk.click(66, 218)
    system = desk.frame()
    require(files.diff(system, (248,128,420,320)) > 3000, "System app did not open")
    print("PASS graphical System app", flush=True)
    if screenshot:
        desk.save(screenshot.with_name("HellOS-system.png"))
    desk.click(652, 141)
    closed = desk.frame()
    require(system.diff(closed, (248,128,420,320)) > 3000, "Close did not hide System window")
    print("PASS window close", flush=True)

    desk.click(55, 752)
    menu = desk.frame()
    require(closed.diff(menu, (4,520,226,216)) > 1000, "Desktop menu did not open")
    desk.click(900, 705)
    dismissed = desk.frame()
    require(menu.diff(dismissed, (4,520,226,216)) > 1000, "Desktop menu did not dismiss")
    print("PASS taskbar menu open and dismiss", flush=True)

    if screenshot:
        desk.save(screenshot)
    print("DESKTOP SMOKE PASS (11 live check groups)", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu")
    parser.add_argument("--image", type=Path, default=ROOT / "build" / "0.2" / "HellOS.img")
    parser.add_argument("--screenshot", type=Path)
    parser.add_argument("--timeout", type=float, default=30)
    args = parser.parse_args()
    require(args.image.is_file(), f"Disk not found: {args.image}")
    qemu = qemu_path(args.qemu)
    with contextlib.ExitStack() as stack:
        sl = stack.enter_context(listener())
        ml = stack.enter_context(listener())
        temporary = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="hellos-desktop-")))
        log = stack.enter_context((temporary/"qemu.log").open("wb"))
        image = str(args.image.resolve()).replace(",", ",,")
        command = [qemu, "-no-user-config", "-machine", "pc,accel=tcg", "-m", "64M",
                   "-boot", "c", "-display", "none", "-vga", "std", "-nic", "none",
                   "-monitor", "none", "-drive", f"file={image},format=raw,if=ide,snapshot=on",
                   "-chardev", client_chardev("gui_serial", sl), "-serial", "chardev:gui_serial",
                   "-chardev", client_chardev("gui_qmp", ml), "-mon", "chardev=gui_qmp,mode=control"]
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log,
                                   stderr=subprocess.STDOUT,
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        stack.callback(stop_process, process)
        sockets = accept_channels(process, {"serial": sl, "monitor": ml}, args.timeout)
        for sock in sockets.values():
            stack.enter_context(sock)
        serial = Channel(sockets["serial"], process, args.timeout, "serial")
        monitor = Monitor(Channel(sockets["monitor"], process, args.timeout, "QMP"))
        try:
            run_suite(serial, monitor, temporary, args.screenshot)
        except (Failure, OSError) as exc:
            print("Guest transcript:", bytes(serial.transcript[-2000:]).decode("ascii", "replace"),
                  file=sys.stderr)
            raise Failure(str(exc)) from exc

if __name__ == "__main__":
    try:
        main()
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"DESKTOP SMOKE FAIL: {exc}", file=sys.stderr)
        sys.exit(1)


