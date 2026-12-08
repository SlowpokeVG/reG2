#!/usr/bin/env python3
"""make_livearea.py <reg2_512.png> <sce_sys folder>: the VPK's icon and LiveArea images from the reG2 logo.

The Vita takes 8-bit palette PNGs only: icon0.png 128x128, livearea/contents/bg.png 840x500 and
startup.png 280x158 (the gate's button). Run once; the results are committed (port/vita/sce_sys)."""
import os
import sys

from PIL import Image


def logo_on(size, logo, scale, background):
    out = Image.new("RGBA", size, background)
    side = int(min(size) * scale)
    mark = logo.resize((side, side), Image.LANCZOS)
    out.alpha_composite(mark, ((size[0] - side) // 2, (size[1] - side) // 2))
    return out


def save_palette(image, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    image.convert("RGB").quantize(colors=256, method=Image.Quantize.MEDIANCUT).save(path, optimize=True)


def main():
    logo = Image.open(sys.argv[1]).convert("RGBA")
    out = sys.argv[2]
    white = (255, 255, 255, 255)
    save_palette(logo_on((128, 128), logo, 0.9, white), os.path.join(out, "icon0.png"))
    save_palette(logo_on((840, 500), logo, 0.8, white), os.path.join(out, "livearea/contents/bg.png"))
    save_palette(logo_on((280, 158), logo, 0.85, white), os.path.join(out, "livearea/contents/startup.png"))


if __name__ == "__main__":
    main()
