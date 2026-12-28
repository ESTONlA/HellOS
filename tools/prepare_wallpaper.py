"""Convert a custom desktop wallpaper into the fixed on-disk RGB565 asset."""
import argparse
from pathlib import Path
from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT = 960, 540

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", type=Path, default=ROOT/"assets/wallpaper.png")
    parser.add_argument("--output", type=Path, default=ROOT/"assets/wallpaper.rgb565")
    args = parser.parse_args()
    with Image.open(args.source) as original:
        image = ImageOps.fit(original.convert("RGB"), (WIDTH, HEIGHT), method=Image.Resampling.LANCZOS)
    output = bytearray(WIDTH * HEIGHT * 2)
    for i, (r,g,b) in enumerate(image.getdata()):
        n = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        output[2*i] = n & 255
        output[2*i+1] = n >> 8
    args.output.parent.mkdir(exist_ok=True, parents=True)
    args.output.write_bytes(output)
    print(f"Prepared {WIDTH}x{HEIGHT} RGB565 wallpaper: {args.output}")

if __name__ == "__main__":
    main()

