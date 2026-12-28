"""Create a dedicated HellOS virtual data disk, never reformat an existing one."""
import argparse
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
SECTORS = 32768
SIZE = SECTORS * 512
MARKER = struct.pack("<8sII", b"HELLOD03", 1, SECTORS)

def create_data(path: Path) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with path.open("xb") as file:
            file.write(MARKER)
            file.truncate(SIZE)
        print(f"Created blank HellOS data disk: {path}")
        return True
    except FileExistsError:
        if path.stat().st_size != SIZE:
            raise ValueError(f"Existing disk has wrong size; refusing to overwrite: {path}")
        with path.open("rb") as file:
            if file.read(len(MARKER)) != MARKER:
                raise ValueError(f"Existing disk has wrong marker; refusing to overwrite: {path}")
        print(f"Preserved existing HellOS data disk: {path}")
        return False

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "data" / "HellOS-data.img")
    args = parser.parse_args()
    try:
        create_data(args.output.resolve())
    except (OSError, ValueError) as error:
        print(f"Data disk error: {error}", file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())

