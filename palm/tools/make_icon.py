#!/usr/bin/env python3
"""Generate the Palm Companion launcher icons into palm/res/.

    python3 -I palm/tools/make_icon.py [preview_dir]

Writes PPM images that use only colours of the Palm OS 256-colour system palette (read from PilRC's own
copy), so PilRC's conversion to BPP 8 is exact. Magenta is the transparent colour: the rcp says
TRANSPARENT 255 0 255. With a preview_dir, also writes each icon scaled 4x on a light background.

CBA: PPM, not BMP: the installed PilRC 3.2 (64-bit build) rejected every BMP tried (Pillow and ImageMagick,
1/4/8/24-bit) with "Bitmap not monochrome, 16, 256, 16bit, 24bit or 32bit color"; PPM goes through.

Design: a phone (dark body, light screen) with a blue speech bubble coming out of it, white "..." inside,
and a red notification dot on the bubble's corner. The 1x icons and the small 2x one are hand-drawn
pixel maps; the large 2x icon is drawn with primitives at full resolution (never a resize: that would
invent off-palette pixels).
"""
import os
import sys

from PIL import Image, ImageDraw

PALETTE = "/usr/share/pilrc/palette-256.ppm"
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "res")

# Role -> RGB. Every value must exist in the Palm 256-colour palette (checked below).
ROLES = {
    ".": (255, 0, 255),    # transparent
    "K": (0, 0, 0),        # outline
    "G": (68, 68, 68),     # phone body
    "g": (170, 170, 170),  # phone earpiece / button
    "S": (153, 204, 255),  # phone screen
    "B": (51, 153, 255),   # bubble
    "W": (255, 255, 255),  # "..." in the bubble
    "R": (255, 51, 0),     # notification dot
    "r": (255, 153, 102),  # its highlight
}
TRANSPARENT_INDEX = 5  # magenta in the Palm palette; only used while drawing, PilRC gets the RGB value

# 1x large icon, 22x22.
LARGE_1X = """
.......KKKKKKKKKKKKKK.
......KBBBBBBBBBKRRRRK
.....KBBBBBBBBBBKRrRRK
.....KBBBBBBBBBBKRRRRK
.....KBBBBBBBBBBKRRRRK
.....KBBBBBBBBBBBKKKK.
.....KBBWWBBWWBBWWBBK.
.....KBBWWBBWWBBWWBBK.
..KKKKBBBBBBBBBBBBBBK.
.KGggKBBBBBBBBBBBBBBK.
KGGGGKBBBBBBBBBBBBBBK.
KGSSSSKBBBBBBBBBBBBK..
KGSSSSKBBBKKKKKKKKK...
KGSSSSKBBK............
KGSSSSKBK.............
KGSSSSKKK.............
KGSSSSSGK.............
KGSSSSSGK.............
KGGGGGGGK.............
KGGgggGGK.............
KGGGGGGGK.............
.KKKKKKK..............
"""

# 1x small (list view) icon, 15x9: only the bubble and the dot fit.
SMALL_1X = """
.KKKKKKKKKKKRR.
KBBBBBBBBBBRRRR
KBBBBBBBBBBRRRR
KBBWBBWBBWBBRR.
KBBBBBBBBBBBK..
KBBBBBBBBBBBK..
.KBBKKKKKKKK...
.KBK...........
.KK............
"""

# 2x small icon, 30x18: hand-drawn too, primitives make a mess of the tail at this size.
SMALL_2X = """
...KKKKKKKKKKKKKKKKKKK.KKKK...
.KKKKKKKKKKKKKKKKKKKKKKKKKKKK.
.KKBBBBBBBBBBBBBBBBBBKKRRRRKK.
KKBBBBBBBBBBBBBBBBBBKKRrrRRRKK
KKBBBBBBBBBBBBBBBBBBKKRrRRRRKK
KKBBBBBBBBBBBBBBBBBBKKRRRRRRKK
KKBBWWWBBBWWWBBBWWWBKKRRRRRRKK
KKBBWWWBBBWWWBBBWWWBBKKRRRRKK.
KKBBWWWBBBWWWBBBWWWBBKKKKKKKK.
KKBBBBBBBBBBBBBBBBBBBBBKKKK...
KKBBBBBBBBBBBBBBBBBBBBBKK.....
.KKBBBBBBBBBBBBBBBBBBBKK......
.KKBBBBBKKKKKKKKKKKKKKKK......
.KKBBBKKKKKKKKKKKKKKKK........
.KKBBKK.......................
.KKBKK........................
.KKKK.........................
.KK...........................
"""


def load_palette():
    toks = [t for line in open(PALETTE) for t in line.split("#")[0].split()]
    if toks[0] != "P3":
        sys.exit(f"{PALETTE}: not a plain PPM")
    vals = list(map(int, toks[4:]))
    pal = [tuple(vals[i:i + 3]) for i in range(0, len(vals), 3)]
    if len(pal) != 256:
        sys.exit(f"{PALETTE}: {len(pal)} colours, expected 256")
    return pal


def role_indices(pal):
    idx = {}
    for role, rgb in ROLES.items():
        if rgb not in pal:
            sys.exit(f"colour {rgb} for '{role}' is not in the Palm palette")
        idx[role] = pal.index(rgb)
    assert idx["."] == TRANSPARENT_INDEX
    return idx


def new_image(pal, w, h, idx):
    im = Image.new("P", (w, h), idx["."])
    im.putpalette([c for rgb in pal for c in rgb])
    return im


def from_map(pal, idx, text):
    rows = text.strip("\n").split("\n")
    w = len(rows[0])
    assert all(len(r) == w for r in rows), "ragged pixel map"
    im = new_image(pal, w, len(rows), idx)
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            im.putpixel((x, y), idx[ch])
    return im


def large_2x(pal, idx):
    im = new_image(pal, 44, 44, idx)
    d = ImageDraw.Draw(im)
    k, b = idx["K"], idx["B"]
    # Phone, behind the bubble.
    d.rounded_rectangle([0, 16, 17, 43], radius=4, fill=idx["G"], outline=k, width=2)
    d.rectangle([4, 22, 13, 35], fill=idx["S"])
    d.rectangle([4, 19, 8, 20], fill=idx["g"])
    d.rectangle([7, 38, 10, 40], fill=idx["g"])
    # Bubble with its tail pointing down into the phone screen.
    d.rounded_rectangle([10, 0, 41, 25], radius=7, fill=b, outline=k, width=2)
    d.polygon([(15, 23), (23, 23), (12, 33)], fill=b, outline=k, width=2)
    d.polygon([(16, 22), (21, 22), (14, 29)], fill=b)  # open the tail's mouth into the bubble
    for x in (17, 24, 31):
        d.rectangle([x, 12, x + 3, 15], fill=idx["W"])
    # Notification dot over the bubble's corner.
    d.ellipse([32, 0, 43, 11], fill=idx["R"], outline=k, width=2)
    d.rectangle([35, 3, 36, 4], fill=idx["r"])
    return im


def preview(im, path):
    rgba = im.convert("RGBA")
    px = rgba.load()
    for y in range(rgba.height):
        for x in range(rgba.width):
            if im.getpixel((x, y)) == TRANSPARENT_INDEX:
                px[x, y] = (0, 0, 0, 0)
    bg = Image.new("RGBA", rgba.size, (232, 232, 232, 255))
    out = Image.alpha_composite(bg, rgba).resize((rgba.width * 4, rgba.height * 4), Image.NEAREST)
    out.convert("RGB").save(path)


def main():
    pal = load_palette()
    idx = role_indices(pal)
    icons = {
        "icon-large-1x.ppm": (from_map(pal, idx, LARGE_1X), (22, 22)),
        "icon-large-2x.ppm": (large_2x(pal, idx), (44, 44)),
        "icon-small-1x.ppm": (from_map(pal, idx, SMALL_1X), (15, 9)),
        "icon-small-2x.ppm": (from_map(pal, idx, SMALL_2X), (30, 18)),
    }
    os.makedirs(OUT, exist_ok=True)
    allowed = set(idx.values())
    for name, (im, size) in icons.items():
        assert im.size == size, f"{name}: {im.size} != {size}"
        stray = set(im.tobytes()) - allowed
        assert not stray, f"{name}: stray colours {stray}"
        im.convert("RGB").save(os.path.join(OUT, name))
        print("wrote", os.path.normpath(os.path.join(OUT, name)))
    if len(sys.argv) > 1:
        os.makedirs(sys.argv[1], exist_ok=True)
        for name, (im, _) in icons.items():
            preview(im, os.path.join(sys.argv[1], name.replace(".ppm", "@4x.png")))


if __name__ == "__main__":
    main()
