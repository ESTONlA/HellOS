"""Read-only host export for a powered-off HellOS dedicated raw data disk."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import re
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
SECTOR = 512
DISK_SECTORS = 32768
BANK_SECTORS = 64
PAYLOAD_BYTES = (BANK_SECTORS - 1) * SECTOR
RECORD_BYTES = 1058
MAX_FILES = 24
MAGIC = 0x31534648
NAME = re.compile(rb"[A-Za-z0-9._-]{1,31}")
WINDOWS_DEVICES = {"CON", "PRN", "AUX", "NUL"} | {
    f"{kind}{n}" for kind in ("COM", "LPT") for n in range(1, 10)
}


@dataclass(frozen=True)
class Bank:
    index: int
    generation: int = 0
    payload_crc: int = 0
    files: tuple[tuple[str, bytes], ...] = ()
    state: str = "invalid"


def crc(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def parse_records(payload: bytes) -> tuple[tuple[str, bytes], ...]:
    if len(payload) != PAYLOAD_BYTES or any(payload[MAX_FILES * RECORD_BYTES:]):
        raise ValueError("nonzero or missing bank padding")

    files = []
    seen = set()
    for i in range(MAX_FILES):
        record = payload[i * RECORD_BYTES:(i + 1) * RECORD_BYTES]
        if not record[0]:
            if any(record):
                raise ValueError("nonzero unused file record")
            continue
        name, sep, padding = record[:32].partition(b"\0")
        if not sep or any(padding) or not NAME.fullmatch(name) or name in (b".", b".."):
            raise ValueError("invalid or unterminated filename")
        if name in seen:
            raise ValueError("duplicate filename")
        seen.add(name)

        (size,) = struct.unpack_from("<H", record, 32)
        data = record[34:]
        if size > 1023 or b"\0" in data[:size] or any(data[size:]):
            raise ValueError("invalid file length or text padding")
        files.append((name.decode("ascii"), data[:size]))
    return tuple(files)


def parse_bank(image: bytes, index: int) -> Bank:
    start = (1 + index * BANK_SECTORS) * SECTOR
    header = image[start:start + SECTOR]
    payload = image[start + SECTOR:start + BANK_SECTORS * SECTOR]
    if len(header) != SECTOR or len(payload) != PAYLOAD_BYTES:
        return Bank(index, state="truncated")
    if not any(header):
        return Bank(index, state="blank")

    magic, version, generation, length, payload_crc, header_crc, bank = struct.unpack_from("<7I", header)
    if magic != MAGIC or version != 1 or length != PAYLOAD_BYTES or bank != index or any(header[28:]):
        return Bank(index, state="invalid header")
    if crc(header[:20] + bytes(4) + header[24:]) != header_crc:
        return Bank(index, state="header CRC mismatch")
    if crc(payload) != payload_crc:
        return Bank(index, state="payload CRC mismatch")
    try:
        files = parse_records(payload)
    except ValueError as exc:
        return Bank(index, state=str(exc))
    return Bank(index, generation, payload_crc, files, "valid")


def read_image(path: Path) -> bytes:
    count = (1 + 2 * BANK_SECTORS) * SECTOR
    with path.open("rb") as source:
        before = os.fstat(source.fileno())
        if before.st_size != DISK_SECTORS * SECTOR:
            raise ValueError("not a 16 MiB HellOS dedicated data image")
        data = source.read(count)
        source.seek(0)
        duplicate = source.read(count)
        after = os.fstat(source.fileno())
    if len(data) != count or data != duplicate or before.st_size != after.st_size or before.st_mtime_ns != after.st_mtime_ns:
        raise ValueError("data disk changed while being read; power off the VM and try again")
    if data[:8] != b"HELLOD03" or struct.unpack_from("<2I", data, 8) != (1, DISK_SECTORS):
        raise ValueError("dedicated data-disk marker does not match; refusing this image")
    return data


def select_bank(banks: tuple[Bank, Bank], requested: str) -> Bank:
    a, b = banks
    if requested != "auto":
        selected = a if requested == "a" else b
        if selected.state != "valid":
            raise ValueError(f"Bank {requested.upper()} is not valid ({selected.state})")
        return selected
    if a.state == b.state == "valid":
        delta = (b.generation - a.generation) & 0xFFFFFFFF
        if delta == 0x80000000 or (delta == 0 and a.payload_crc != b.payload_crc):
            raise ValueError("bank generations are ambiguous; use --bank a or --bank b to inspect one valid recovery snapshot")
        return b if 0 < delta < 0x80000000 else a
    if a.state == "valid" or b.state == "valid":
        other = b if a.state == "valid" else a
        if other.state != "blank":
            print(f"Warning: bank {'AB'[other.index]} rejected ({other.state}); recovering the remaining valid snapshot.", file=sys.stderr)
        return a if a.state == "valid" else b
    raise ValueError(f"no valid filesystem bank: A={a.state}, B={b.state}")


def target_names(files: tuple[tuple[str, bytes], ...]) -> dict[str, str]:
    counts: dict[str, int] = {}
    for name, _ in files:
        key = name.casefold()
        counts[key] = counts.get(key, 0) + 1

    targets = {}
    for name, _ in files:
        # Keep names portable without dropping otherwise-valid guest files.
        # '~' is not a valid guest filename character, so escaped names cannot collide.
        reserved = name.split(".", 1)[0].upper() in WINDOWS_DEVICES
        unsafe = name.endswith(".") or reserved or counts[name.casefold()] > 1
        targets[name] = "~" + name.encode("ascii").hex() if unsafe else name
    return targets


def export(bank: Bank, destination: Path) -> None:
    if destination.exists() or destination.is_symlink():
        details = destination.lstat()
        if (destination.is_symlink() or
                getattr(details, "st_file_attributes", 0) & 0x400 or
                not destination.is_dir()):
            raise ValueError("output must be an ordinary directory, not a file or link")
    names = target_names(bank.files)
    destination.mkdir(parents=True, exist_ok=True)
    existing = {p.name.rstrip(" .").casefold() for p in destination.iterdir()}
    for name in names.values():
        if name.rstrip(" .").casefold() in existing:
            raise FileExistsError(f"refusing to overwrite {destination / name}; choose a different --output directory")

    for name, data in bank.files:
        target = destination / names[name]
        # Exclusive creation also rejects races and dangling symlinks.
        with target.open("xb") as output:
            output.write(data)
        description = f"{name} -> {target.name}" if target.name != name else name
        print(f"  {description} ({len(data)} bytes)")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=ROOT / "data/HellOS-data.img",
                        help="raw data image (default: data/HellOS-data.img)")
    parser.add_argument("--output", type=Path, default=ROOT / "exports",
                        help="export directory; existing files are never overwritten")
    parser.add_argument("--list", action="store_true", help="list verified files without exporting")
    parser.add_argument("--bank", choices=("auto", "a", "b"), default="auto",
                        help="choose a particular valid bank for recovery; default selects newest")
    args = parser.parse_args()
    try:
        image = read_image(args.image)
        bank = select_bank((parse_bank(image, 0), parse_bank(image, 1)), args.bank)
        print(f"Bank {'AB'[bank.index]}, generation {bank.generation}; {len(bank.files)} file(s)")
        if args.list:
            for name, data in bank.files:
                print(f"  {name} ({len(data)} bytes)")
        else:
            export(bank, args.output)
            print(f"Exported to {args.output.resolve()}")
    except (ValueError, OSError) as exc:
        print(f"HellOS export: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
