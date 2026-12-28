#!/usr/bin/env python3
"""Boot the actual HellOS image in an isolated QEMU VM and exercise its shell."""

import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
PROMPT = b"hellos> "
MAX_RESPONSE = 128 * 1024


class Failure(RuntimeError):
    pass


def require(condition, description, evidence=None):
    if not condition:
        detail = f"\nObserved: {evidence!r}" if evidence is not None else ""
        raise Failure(description + detail)


def qemu_path(explicit):
    if explicit:
        return shutil.which(explicit) or str(Path(explicit).resolve())
    for name in ("qemu-system-i386.exe", "qemu-system-x86_64.exe",
                 "qemu-system-i386", "qemu-system-x86_64"):
        candidate = ROOT / ".vm" / "qemu" / name
        if candidate.is_file():
            return str(candidate)
    for name in ("qemu-system-i386", "qemu-system-x86_64"):
        if result := shutil.which(name):
            return result
    for base in (os.environ.get("ProgramFiles"), os.environ.get("ProgramFiles(x86)")):
        if base:
            for name in ("qemu-system-i386.exe", "qemu-system-x86_64.exe"):
                candidate = Path(base) / "qemu" / name
                if candidate.is_file():
                    return str(candidate)
    raise Failure("QEMU executable not found. Use --qemu or put QEMU on PATH.")


def listener():
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        # Keep the listening port reserved before spawning QEMU. QEMU connects
        # as a client, rather than racing another process to bind a port.
        sock.bind(("127.0.0.1", 0))
        sock.listen(1)
        return sock
    except Exception:
        sock.close()
        raise


def client_chardev(name, sock):
    port = sock.getsockname()[1]
    return f"socket,id={name},host=127.0.0.1,port={port},server=off"


def accept_channels(process, listeners, timeout):
    deadline = time.monotonic() + timeout
    pending = dict(listeners)
    connected = {}
    try:
        while pending:
            if process.poll() is not None:
                raise Failure(f"QEMU exited during setup ({process.returncode})")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Failure("Timed out connecting QEMU serial and QMP channels")
            ready, _, _ = select.select(list(pending.values()), [], [], min(0.1, remaining))
            for name, sock in list(pending.items()):
                if sock in ready:
                    client, addr = sock.accept()
                    connected[name] = client
                    require(addr[0] == "127.0.0.1", "Unexpected non-local QEMU connection")
                    client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    pending.pop(name)
        return connected
    except Exception:
        for sock in connected.values():
            sock.close()
        raise


class Channel:
    def __init__(self, sock, process, timeout, name):
        self.socket = sock
        self.process = process
        self.timeout = timeout
        self.name = name
        self.buffer = bytearray()
        self.transcript = bytearray()

    def until(self, marker, deadline=None):
        if deadline is None:
            deadline = time.monotonic() + self.timeout
        while True:
            index = self.buffer.find(marker)
            if index != -1:
                end = index + len(marker)
                result = bytes(self.buffer[:end])
                del self.buffer[:end]
                return result
            if len(self.buffer) > MAX_RESPONSE:
                raise Failure(f"{self.name}: response exceeded {MAX_RESPONSE} bytes")
            if self.process.poll() is not None:
                raise Failure(f"QEMU exited unexpectedly ({self.process.returncode})")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                tail = bytes(self.buffer[-600:])
                raise Failure(f"{self.name}: timed out awaiting {marker!r}; received {tail!r}")
            self.socket.settimeout(min(remaining, 0.25))
            try:
                chunk = self.socket.recv(4096)
            except socket.timeout:
                continue
            if not chunk:
                raise Failure(f"{self.name}: QEMU closed connection")
            self.buffer.extend(chunk)
            self.transcript.extend(chunk)
            if len(self.transcript) > MAX_RESPONSE:
                del self.transcript[:-MAX_RESPONSE]

    def send(self, data):
        self.socket.settimeout(self.timeout)
        self.socket.sendall(data)


class Monitor:
    def __init__(self, channel):
        self.channel = channel
        self.sequence = 0

    def connect(self):
        greeting = self.message(time.monotonic() + self.channel.timeout)
        require("QMP" in greeting, "QEMU did not provide a QMP greeting", greeting)
        self.execute("qmp_capabilities")

    def message(self, deadline):
        line = self.channel.until(b"\n", deadline)
        try:
            return json.loads(line.decode("utf-8"))
        except (UnicodeError, ValueError) as exc:
            raise Failure(f"Invalid QMP reply: {line!r}") from exc

    def execute(self, command, arguments=None):
        self.sequence += 1
        request = {"execute": command, "id": self.sequence}
        if arguments is not None:
            request["arguments"] = arguments
        self.channel.send(json.dumps(request).encode("ascii") + b"\r\n")
        deadline = time.monotonic() + self.channel.timeout
        while True:
            response = self.message(deadline)
            if response.get("id") != self.sequence:
                if "event" in response:
                    continue
                raise Failure(f"Unmatched QMP response: {response!r}")
            if "error" in response:
                raise Failure(f"QMP {command} failed: {response['error']}")
            return response.get("return")

    def sendkey(self, key):
        result = self.execute(
            "human-monitor-command", {"command-line": f"sendkey {key} 45"}
        )
        require(not result, "QEMU rejected a PS/2 keystroke", result)
        # Allow the emulated keyboard to release each key before the next.
        time.sleep(0.085)


class Shell:
    def __init__(self, channel):
        self.channel = channel

    def read_prompt(self):
        data = self.channel.until(PROMPT)[:-len(PROMPT)]
        return data.decode("ascii", "replace").replace("\r\n", "\n")

    def boot(self):
        banner = self.read_prompt()
        require(("HellOS 0.1" in banner or "HellOS 0.2" in banner), "Missing HellOS boot banner", banner)
        require("Type help for commands." in banner, "Missing shell readiness text", banner)
        return banner

    def command(self, command):
        # Pace the input for the guest's polled UART and tiny hardware FIFO.
        for value in (command + "\r").encode("ascii"):
            self.channel.send(bytes([value]))
            time.sleep(0.02)
        text = self.read_prompt()
        echo, separator, result = text.partition("\n")
        require(bool(separator) and echo == command, "Serial command was not received intact", text)
        return result

    def reboot(self):
        for value in b"reboot\r":
            self.channel.send(bytes([value]))
            time.sleep(0.02)
        output = self.channel.until(b"Restarting HellOS...")
        require(b"reboot" in output, "Guest did not execute reboot", output)


def run_suite(serial, monitor, screenshot=None):
    shell = Shell(serial)
    checks = []

    def passed(label):
        checks.append(label)
        print(f"PASS {label}", flush=True)

    shell.boot()
    monitor.connect()
    status = monitor.execute("query-status")
    require(status.get("running") is True, "QEMU guest CPU is not running", status)
    passed("BIOS image booted and real guest shell accepted input")

    result = shell.command("version")
    require(("HellOS 0.1" in result or "HellOS 0.2" in result) and "i386 protected mode" in result,
            "Unexpected kernel version", result)
    passed("kernel version and architecture")

    result = shell.command("help")
    for item in ("selftest", "write NAME TEXT", "reboot | halt", "Files are volatile."):
        require(item in result, f"Missing shell help: {item}", result)
    passed("shell help")

    result = shell.command("selftest")
    require("memory: PASS" in result and "ramfs: PASS" in result and "FAIL" not in result,
            "Guest selftest failed", result)
    passed("live memory and RAM filesystem selftests")

    result = shell.command("mem")
    memory = re.search(r"Managed: (\d+) KiB\s+Free: (\d+) KiB", result)
    require(memory is not None, "Missing memory counters", result)
    managed, free = map(int, memory.groups())
    require(0 < free <= managed <= 64 * 1024 and managed >= 60 * 1024,
            "Unexpected memory statistics for a 64 MiB VM", result)
    passed(f"BIOS memory map and page accounting ({free}/{managed} KiB free)")

    def uptime():
        result = shell.command("uptime")
        match = re.fullmatch(r"Uptime: (\d+)\.(\d{2}) s\n", result)
        require(match is not None, "Missing PIT uptime", result)
        return int(match.group(1)) * 100 + int(match.group(2))

    before = uptime()
    time.sleep(1.15)
    after = uptime()
    require(after - before >= 100, "PIT did not advance by at least 100 ticks",
            (before, after))
    passed(f"100 Hz timer interrupts ({before} -> {after} centiseconds)")

    result = shell.command("ls")
    require("readme.txt" in result and "about.txt" in result and "2 files (RAM)" in result,
            "Unexpected initial RAM filesystem", result)
    result = shell.command("cat readme.txt")
    require("RAM drive" in result and "until reset" in result,
            "Initial file text is wrong", result)
    passed("initial RAM files list and read")

    data = "testing HellOS 123"
    result = shell.command(f"write smoke.txt {data}")
    require(f"Wrote {len(data)} B to smoke.txt" in result, "File write failed", result)
    require(shell.command("cat smoke.txt") == data + "\n", "File contents are wrong")
    result = shell.command("ls")
    require("smoke.txt" in result and "3 files (RAM)" in result,
            "Written file missing from directory", result)
    result = shell.command("write smoke.txt updated")
    require("Wrote 7 B" in result and shell.command("cat smoke.txt") == "updated\n",
            "File replacement failed", result)
    passed("RAM filesystem create, read, list and replace")

    result = shell.command("rm smoke.txt")
    require("Removed." in result, "File deletion failed", result)
    result = shell.command("cat smoke.txt")
    require("RAMFS: file not found" in result, "Deleted file remained readable", result)
    result = shell.command("ls")
    require("smoke.txt" not in result and "2 files (RAM)" in result,
            "Deleted file remained listed", result)
    passed("RAM filesystem removal and missing-file error")

    result = shell.command("echo serial-echo")
    require(result == "serial-echo\n", "Serial echo command failed", result)
    result = shell.command("not_a_command")
    require("Unknown command: not_a_command." in result, "Missing unknown command error", result)
    passed("real COM1 commands and invalid-command handling")

    # Send hardware keys through QEMU, not through the serial port.
    for key in ("e", "c", "h", "o", "spc", "shift-p", "s", "2",
                "shift-k", "e", "y", "z", "backspace", "shift-1", "ret"):
        monitor.sendkey(key)
    result = shell.read_prompt()
    require(result.splitlines()[-1:] == ["Ps2Key!"],
            "Hardware keyboard command did not execute correctly", result)
    passed("actual emulated PS/2 keyboard IRQs, Shift, Backspace and Enter")

    result = shell.command("write volatile.txt only until reset")
    require("Wrote 16 B to volatile.txt" in result, "Volatile-file setup failed", result)
    require("volatile.txt" in shell.command("ls"), "Volatile file was not created")
    shell.reboot()
    shell.boot()
    result = shell.command("ls")
    require("volatile.txt" not in result and "2 files (RAM)" in result,
            "RAM contents did not reset after reboot", result)
    result = shell.command("selftest")
    require("memory: PASS" in result and "ramfs: PASS" in result and "FAIL" not in result,
            "Selftests failed after guest reboot", result)
    passed("real guest reboot, RAM volatility, and successful second boot")

    if screenshot is not None:
        for command in ("clear", "about", "mem", "ls", "selftest"):
            shell.command(command)
        suffix = screenshot.suffix.lower()
        require(suffix in (".ppm", ".png"), "Screenshot path must end in .ppm or .png")
        monitor.execute("screendump", {"filename": str(screenshot.resolve()), "format": suffix[1:]})
        require(screenshot.is_file() and screenshot.stat().st_size > 1000,
                "QEMU did not produce a valid screenshot")
        with screenshot.open("rb") as file:
            header = file.read(8)
        require(header.startswith(b"P6") if suffix == ".ppm" else header == b"\x89PNG\r\n\x1a\n",
                "Unexpected screenshot encoding", header)
        print(f"Saved actual guest VGA screenshot: {screenshot}", flush=True)

    print(f"\nVM SMOKE PASS ({len(checks)} checks)", flush=True)


def stop_process(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", help="Path to qemu-system-i386 or qemu-system-x86_64")
    parser.add_argument("--image", type=Path, default=ROOT / "build" / "0.2" / "HellOS.img")
    parser.add_argument("--format", choices=("raw", "vpc", "vdi", "vmdk"), default="raw",
                        help="Disk container format (vpc for a .vhd file)")
    parser.add_argument("--screenshot", type=Path, help="Optional real VGA screenshot path (.ppm or .png)")
    parser.add_argument("--timeout", type=float, default=20.0, help="Seconds per VM response")
    args = parser.parse_args()
    require(2 <= args.timeout <= 300, "--timeout must be between 2 and 300 seconds")
    image = args.image.resolve()
    require(image.is_file(), f"Disk image missing: {image}")
    qemu = qemu_path(args.qemu)
    # QEMU drive key/value parameters escape a literal comma by doubling it.
    drive = str(image).replace(",", ",,")
    with contextlib.ExitStack() as stack:
        serial_listener = stack.enter_context(listener())
        monitor_listener = stack.enter_context(listener())
        log_dir = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="hellos-vm-")))
        log_path = log_dir / "qemu.log"
        log = stack.enter_context(log_path.open("wb"))
        command = [
            qemu, "-no-user-config", "-machine", "pc,accel=tcg", "-m", "64M",
            "-boot", "c", "-display", "none", "-nic", "none", "-monitor", "none",
            "-drive", f"file={drive},format={args.format},if=ide,snapshot=on",
            "-chardev", client_chardev("test_serial", serial_listener),
            "-serial", "chardev:test_serial",
            "-chardev", client_chardev("test_qmp", monitor_listener),
            "-mon", "chardev=test_qmp,mode=control",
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
            }, args.timeout)
            for sock in sockets.values():
                stack.enter_context(sock)
            serial = Channel(sockets["serial"], process, args.timeout, "serial")
            monitor = Monitor(Channel(sockets["monitor"], process, args.timeout, "QMP"))
            run_suite(serial, monitor, args.screenshot)
        except (Failure, OSError) as exc:
            stop_process(process)
            log.flush()
            if serial and serial.transcript:
                tail = bytes(serial.transcript[-2000:]).decode("ascii", "backslashreplace")
                print(f"Guest transcript tail:\n{tail}", file=sys.stderr)
            diagnostic = log_path.read_text(encoding="utf-8", errors="replace")
            if diagnostic.strip():
                print(f"QEMU diagnostics:\n{diagnostic[-3000:]}", file=sys.stderr)
            raise Failure(str(exc)) from exc


if __name__ == "__main__":
    try:
        main()
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"VM SMOKE FAIL: {exc}", file=sys.stderr)
        sys.exit(1)

