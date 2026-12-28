# HellOS desktop artwork

The offline desktop.bin atlas contains rasterized [Icons8 Flat Color Icons](https://github.com/icons8/flat-color-icons) and [Lato](https://github.com/google/fonts/tree/main/ofl/lato) Regular and Light glyphs. The folder icon uses a blue palette. See Icons8-LICENSE.md and Lato-OFL.txt.

The normal OS build reads the packed atlas directly. To regenerate it, install Pillow and resvg-py and follow the input filenames in tools/prepare_desktop.py. Run the script from the repository root.

The two native wallpaper assets are 960x540 packed RGB565. The existing `wallpaper.rgb565` is Galaxy; `autumn.rgb565` is generated Autumn and the original source is `HellOS-autumn-wallpaper.jpg`. Use `python tools/prepare_wallpaper.py INPUT --output assets/autumn.rgb565` to replace the Autumn built-in.
