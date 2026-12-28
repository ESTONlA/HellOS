import argparse
import os
from pathlib import Path
import stat
import struct
import tempfile
import time
import uuid

SECTOR = 512
MAX_BYTES = 2040 * 1024**3
MAX_CHS = 65535 * 16 * 255
EPOCH = 946684800
CHECKSUM_OFFSET = 64
CREATOR = b"HLOS"
FOOTER = struct.Struct(">8sIIQI4sI4sQQHBBII16sB427s")
CHUNK = 1024 * 1024


def geometry(sectors):
    sectors = min(sectors, MAX_CHS)
    if sectors >= 65535 * 16 * 63:
        heads, spt = 16, 255
        return sectors // spt // heads, heads, spt

    spt = 17
    ch = sectors // spt
    heads = max(4, (ch + 1023) // 1024)
    if ch >= heads * 1024 or heads > 16:
        heads, spt = 16, 31
        ch = sectors // spt
    if ch >= heads * 1024:
        heads, spt = 16, 63
        ch = sectors // spt
    return ch // heads, heads, spt


def validate_size(size):
    if not 68 * SECTOR <= size <= MAX_BYTES or size % SECTOR != 0:
        raise ValueError("raw disk must be sector-aligned, 34 KiB to 2040 GiB")


def checksum(footer):
    blank = footer[:CHECKSUM_OFFSET] + bytes(4) + footer[CHECKSUM_OFFSET + 4:]
    return (~sum(blank)) & 0xFFFFFFFF


def make_footer(size):
    validate_size(size)
    stamp = int(time.time()) - EPOCH
    if not 0 <= stamp <= 0xFFFFFFFF:
        raise ValueError("system date cannot be represented in a VHD footer")
    host = b"Wi2k" if os.name == "nt" else b"Lnx "
    footer = bytearray(FOOTER.pack(
        b"conectix", 2, 0x10000, 0xFFFFFFFFFFFFFFFF, stamp,
        CREATOR, 0x10000, host, size, size,
        *geometry(size // SECTOR), 2, 0, uuid.uuid4().bytes, 0, bytes(427)
    ))
    struct.pack_into(">I", footer, CHECKSUM_OFFSET, checksum(footer))
    return bytes(footer)


def raw_size(path):
    info = path.stat()
    if not stat.S_ISREG(info.st_mode):
        raise ValueError("raw image is not a regular file")
    validate_size(info.st_size)
    return info.st_size


def verify_fixed(raw, vhd):
    size = raw_size(raw)
    info = vhd.stat()
    if not stat.S_ISREG(info.st_mode) or info.st_size != size + SECTOR:
        raise ValueError("VHD is not a regular file of raw payload + 512 bytes")
    with raw.open("rb") as source, vhd.open("rb") as disk:
        remaining = size
        while remaining:
            block = source.read(min(remaining, CHUNK))
            if not block or disk.read(len(block)) != block:
                raise ValueError("VHD payload does not match the raw image")
            remaining -= len(block)
        if source.read(1):
            raise ValueError("raw image changed during verification")
        footer = disk.read(SECTOR)
        if len(footer) != SECTOR or disk.read(1):
            raise ValueError("invalid footer position or size")

    (cookie, features, version, offset, _stamp, creator, creator_version,
     host, original_size, current_size, cyl, heads, spt, disk_type,
     stored_checksum, disk_id, saved, reserved) = FOOTER.unpack(footer)

    if (cookie, features, version, offset, disk_type) != (
        b"conectix", 2, 0x10000, 0xFFFFFFFFFFFFFFFF, 2
    ):
        raise ValueError("invalid fixed VHD footer fields")
    if creator != CREATOR or creator_version != 0x10000 or host not in (b"Wi2k", b"Lnx "):
        raise ValueError("unexpected HellOS VHD creator metadata")
    if original_size != size or current_size != size:
        raise ValueError("VHD virtual size does not match the raw image")
    if (cyl, heads, spt) != geometry(size // SECTOR):
        raise ValueError("invalid disk geometry")
    if stored_checksum != checksum(footer):
        raise ValueError("invalid VHD footer checksum")
    if not any(disk_id) or saved != 0 or any(reserved):
        raise ValueError("invalid disk ID, saved state or reserved bytes")

    return size, cyl, heads, spt, uuid.UUID(bytes=disk_id)


def package_fixed(raw, output):
    size = raw_size(raw)
    if output.suffix.lower() != ".vhd":
        raise ValueError("output must be a .vhd file")
    if raw.resolve() == output.resolve() or (output.exists() and raw.samefile(output)):
        raise ValueError("raw input and output cannot be the same file")
    if output.is_symlink() or (output.exists() and not output.is_file()):
        raise ValueError("output must be a regular file, not a link or device")

    footer = make_footer(size)
    temp_name = None
    try:
        # Stage a normal file alongside the destination, never a physical drive.
        with tempfile.NamedTemporaryFile(dir=output.parent, suffix=".tmp", delete=False) as disk:
            temp_name = Path(disk.name)
            with raw.open("rb") as source:
                remaining = size
                while remaining:
                    block = source.read(min(CHUNK, remaining))
                    if not block:
                        raise ValueError("raw image became shorter while packaging")
                    disk.write(block)
                    remaining -= len(block)
                if source.read(1):
                    raise ValueError("raw image became longer while packaging")
            disk.write(footer)
            disk.flush()
            os.fsync(disk.fileno())
        result = verify_fixed(raw, temp_name)
        os.replace(temp_name, output)
        return result
    finally:
        if temp_name is not None:
            temp_name.unlink(missing_ok=True)


def selftest():
    def require(condition, label):
        if not condition:
            raise RuntimeError(f"selftest failed: {label}")

    def reject(call, label):
        try:
            call()
        except ValueError:
            return
        raise RuntimeError(f"selftest failed: accepted {label}")

    require(FOOTER.size == SECTOR, "footer layout")
    require(geometry(32768) == (481, 4, 17), "16 MiB geometry")
    require(geometry(MAX_CHS) == (65535, 16, 255), "maximum geometry")
    with tempfile.TemporaryDirectory(prefix="hellos-vhd-") as work:
        root = Path(work)
        raw, disk = root / "test.img", root / "test.vhd"
        payload = bytes(range(256)) * 512
        raw.write_bytes(payload)
        first = package_fixed(raw, disk)
        require(first == verify_fixed(raw, disk), "fixed disk verification")
        require(disk.read_bytes()[:len(payload)] == payload, "sector payload")
        require(raw.read_bytes() == payload, "original raw image unchanged")
        second = package_fixed(raw, disk)
        require(first[-1] != second[-1], "new disks get different IDs")

        valid = disk.read_bytes()
        broken = bytearray(valid)
        broken[17] ^= 0x80
        disk.write_bytes(broken)
        reject(lambda: verify_fixed(raw, disk), "payload corruption")
        broken = bytearray(valid)
        broken[-1] ^= 1
        disk.write_bytes(broken)
        reject(lambda: verify_fixed(raw, disk), "footer corruption")
        disk.write_bytes(valid[:-1])
        reject(lambda: verify_fixed(raw, disk), "truncated footer")
        disk.write_bytes(valid)
        reject(lambda: package_fixed(disk, disk), "same input and output")
        raw.write_bytes(b"not aligned")
        reject(lambda: package_fixed(raw, disk), "unaligned image")
        require(disk.read_bytes() == valid, "failed package preserves destination")
    print("Fixed VHD selftest passed.")


def main():
    parser = argparse.ArgumentParser(description="Package a HellOS raw disk as a fixed VHD.")
    parser.add_argument("raw", nargs="?", type=Path)
    parser.add_argument("vhd", nargs="?", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--verify-only", action="store_true")
    mode.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        if args.raw is not None or args.vhd is not None:
            parser.error("--selftest takes no disk paths")
        selftest()
        return

    project = Path(__file__).resolve().parent.parent
    raw = args.raw or project / "build" / "0.2" / "HellOS.img"
    vhd = args.vhd or raw.with_suffix(".vhd")
    try:
        result = verify_fixed(raw, vhd) if args.verify_only else package_fixed(raw, vhd)
    except (OSError, ValueError) as err:
        parser.exit(1, f"VHD error: {err}\n")
    size, cyl, heads, spt, disk_id = result
    print(f"Verified fixed VHD: {vhd}")
    print(f"{size} bytes ({size // SECTOR} sectors), geometry {cyl}/{heads}/{spt}, ID {disk_id}")


if __name__ == "__main__":
    main()

