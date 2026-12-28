"""Build the offline desktop atlas with Pillow and resvg-py.
Place Icons8 flat-color-icons master zip in build/icons.zip and Google Fonts
Lato-Light.ttf and Lato-Regular.ttf in build/light.ttf and build/regular.ttf.
"""
from pathlib import Path
import io, zipfile
from PIL import Image, ImageFont, ImageDraw
import resvg_py

icons = "command_line folder settings document sim_card_chip database clock list customer_support info ok".split()
data = bytearray(b"HUI1")
with zipfile.ZipFile("build/icons.zip") as archive:
    root = "flat-color-icons-master/"
    Path("assets/Icons8-LICENSE.md").write_bytes(archive.read(root+"LICENSE.md"))
    for name in icons:
        svg = archive.read(root+"svg/"+name+".svg").decode()
        if name == "folder":
            svg = svg.replace("#FFA000","#1976D2").replace("#FFCA28","#4FC3F7")
        png = resvg_py.svg_to_bytes(svg_string=svg, width=96, height=96)
        data.extend(Image.open(io.BytesIO(png)).convert("RGBA").resize((32,32),Image.Resampling.LANCZOS).tobytes())

for face, size, w, h, baseline, chars in [
    ("regular", 11, 12, 16, 12, range(32,128)),
    ("light", 36, 40, 46, 35, range(32,128)),
    ("light", 76, 48, 88, 72, range(48,59)),
]:
    font = ImageFont.truetype("build/"+face+".ttf",size)
    for code in chars:
        glyph = Image.new("L",(w,h))
        ImageDraw.Draw(glyph).text((0,baseline),chr(code),font=font,fill=255,anchor="ls")
        data.append(round(font.getlength(chr(code))))
        data.extend(glyph.tobytes())
Path("assets/desktop.bin").write_bytes(data)
print(len(data))
