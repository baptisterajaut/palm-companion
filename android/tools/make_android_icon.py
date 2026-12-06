#!/usr/bin/env python3
"""Generate the Palm Companion Android adaptive icon (vector drawables) plus SVG previews.

    python3 -I make_android_icon.py <res_dir> <preview_dir>

Sibling of palm/tools/make_icon.py: same palette and black outlines. There the phone has a bubble
coming out of it; here the bubble goes toward a small PDA (screen + keyboard strip).
All paths live on the 108x108 adaptive-icon canvas; everything must sit inside the 66dp safe circle.
"""
import math
import os
import subprocess
import sys

K, G, g, S, B, W, R, r = ("#000000", "#444444", "#AAAAAA", "#99CCFF",
                          "#3399FF", "#FFFFFF", "#FF3300", "#FF9966")
BG = "#F2F2F2"
T = 2.5                    # visible outline thickness
C, SAFE = 54.0, 33.0       # canvas centre, safe-zone radius
# The artwork is drawn on a roomy grid, then scaled about the centre and nudged to fit the safe circle.
SCALE, SHIFT_X, SHIFT_Y = 0.83, 1.5, -1.5

extremes = []              # (x, y, pad) points whose distance + pad must stay inside SAFE


def f(v):
    return f"{v:g}"


def rrect(x0, y0, x1, y1, rad, ccw=False):
    """Rounded rectangle path; ccw reverses the winding (unused with evenOdd but harmless)."""
    p = (f"M{f(x0 + rad)},{f(y0)} H{f(x1 - rad)} A{f(rad)},{f(rad)} 0 0 1 {f(x1)},{f(y0 + rad)} "
         f"V{f(y1 - rad)} A{f(rad)},{f(rad)} 0 0 1 {f(x1 - rad)},{f(y1)} H{f(x0 + rad)} "
         f"A{f(rad)},{f(rad)} 0 0 1 {f(x0)},{f(y1 - rad)} V{f(y0 + rad)} "
         f"A{f(rad)},{f(rad)} 0 0 1 {f(x0 + rad)},{f(y0)} Z")
    return p


def circle(cx, cy, rad):
    return (f"M{f(cx - rad)},{f(cy)} A{f(rad)},{f(rad)} 0 1 1 {f(cx + rad)},{f(cy)} "
            f"A{f(rad)},{f(rad)} 0 1 1 {f(cx - rad)},{f(cy)} Z")


def poly(pts):
    return "M" + " L".join(f"{f(x)},{f(y)}" for x, y in pts) + " Z"


def track_rrect(x0, y0, x1, y1, rad, pad):
    for cx in (x0 + rad, x1 - rad):
        for cy in (y0 + rad, y1 - rad):
            extremes.append((cx, cy, rad + pad))


# ---- geometry -------------------------------------------------------------------------------------
# PDA, lower right: dark body, light screen, keyboard strip.
PX0, PY0, PX1, PY1, PR = 56, 54, 79, 84, 4.5
pda_body = rrect(PX0, PY0, PX1, PY1, PR)
track_rrect(PX0, PY0, PX1, PY1, PR, T)
SX0, SY0, SX1, SY1 = PX0 + 3.5, PY0 + 4, PX1 - 3.5, PY0 + 15
pda_screen = rrect(SX0, SY0, SX1, SY1, 1)
keys = []
KW, KH, KG = 3, 2.4, 1.2            # key size and gap
kx0 = (PX0 + PX1) / 2 - (4 * KW + 3 * KG) / 2
for row in range(3):
    for col in range(4):
        x = kx0 + col * (KW + KG)
        y = SY1 + 3 + row * (KH + KG)
        keys.append(rrect(x, y, x + KW, y + KH, 0.6))
pda_keys = " ".join(keys)

# Bubble, upper left, tail pointing down-right at the PDA screen (not touching it).
BX0, BY0, BX1, BY1, BR = 25, 25, 69, 51, 10
bubble = rrect(BX0, BY0, BX1, BY1, BR)
track_rrect(BX0, BY0, BX1, BY1, BR, T)
TAIL_TIP = (PX0 - 3.5, PY0 + 6)
tail = poly([(41, BY1 - 4), (51, BY1 - 4), TAIL_TIP])
extremes.append((*TAIL_TIP, T))
dots = []
for i in range(3):
    cx = (BX0 + BX1) / 2 + (i - 1) * 11
    cy = (BY0 + BY1) / 2
    dots.append(rrect(cx - 3, cy - 3, cx + 3, cy + 3, 1))
bubble_dots = " ".join(dots)

# Notification dot over the bubble's top-right corner, pulled inward.
DX, DY, DR = 66, BY0 + 3, 6
dot = circle(DX, DY, DR)
extremes.append((DX, DY, DR + T))
dot_hl = circle(DX - 2.2, DY - 2.2, 1.6)



def notched_bubble(nr):
    """Bubble outline with a circular notch (radius nr around the dot) taken out of its top-right corner.
    Only valid when the notch swallows the whole corner arc: checked below."""
    xa = DX - math.sqrt(nr * nr - (DY - BY0) ** 2)      # notch meets the top edge
    yb = DY + math.sqrt(nr * nr - (BX1 - DX) ** 2)      # notch meets the right edge
    assert xa <= BX1 - BR and yb >= BY0 + BR, "notch does not cover the corner arc"
    return (f"M{f(BX0 + BR)},{f(BY0)} H{xa:.3f} A{f(nr)},{f(nr)} 0 0 0 {f(BX1)},{yb:.3f} "
            f"V{f(BY1 - BR)} A{f(BR)},{f(BR)} 0 0 1 {f(BX1 - BR)},{f(BY1)} H{f(BX0 + BR)} "
            f"A{f(BR)},{f(BR)} 0 0 1 {f(BX0)},{f(BY1 - BR)} V{f(BY0 + BR)} "
            f"A{f(BR)},{f(BR)} 0 0 1 {f(BX0 + BR)},{f(BY0)} Z")


# ---- layers ---------------------------------------------------------------------------------------
# Each entry: dict(d, fill, stroke, width, evenodd). Outline trick: stroke at 2T under the fill.
FOREGROUND = [
    dict(d=pda_body, stroke=K, width=2 * T),
    dict(d=pda_body, fill=G),
    dict(d=pda_screen, fill=S),
    dict(d=pda_keys, fill=g),
    dict(d=bubble + " " + tail, stroke=K, width=2 * T),
    dict(d=bubble + " " + tail, fill=B),
    dict(d=bubble_dots, fill=W),
    dict(d=dot, stroke=K, width=2 * T),
    dict(d=dot, fill=R),
    dict(d=dot_hl, fill=r),
]
BACKGROUND_XML = f"""<?xml version="1.0" encoding="utf-8"?>
<!-- Launcher icon background: flat light grey, like the Palm icon's preview backdrop. -->
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="108dp"
    android:height="108dp"
    android:viewportWidth="108"
    android:viewportHeight="108">
    <path
        android:fillColor="{BG}"
        android:pathData="M0,0 H108 V108 H0 Z" />
</vector>
"""
# Monochrome: alpha only, so the details are holes (evenOdd) and the dot is cut free of the bubble by a
# notch. The tail is its own non-zero path: it overlaps the bubble rect, evenOdd would punch it out.
GAP = 2
MONO = [
    dict(d=pda_body + " " + pda_screen + " " + pda_keys, fill=K, evenodd=True),
    dict(d=tail, fill=K),
    dict(d=notched_bubble(DR + GAP) + " " + bubble_dots, fill=K, evenodd=True),
    dict(d=dot, fill=K),
]


def vector_xml(layers, comment):
    out = ['<?xml version="1.0" encoding="utf-8"?>',
           f"<!-- {comment} Content kept inside the 66dp safe circle. -->",
           '<vector xmlns:android="http://schemas.android.com/apk/res/android"',
           '    android:width="108dp"', '    android:height="108dp"',
           '    android:viewportWidth="108"', '    android:viewportHeight="108">']
    out.append(f'    <group android:pivotX="{f(C)}" android:pivotY="{f(C)}" android:scaleX="{f(SCALE)}" '
               f'android:scaleY="{f(SCALE)}" android:translateX="{f(SHIFT_X)}" android:translateY="{f(SHIFT_Y)}">')
    for L in layers:
        attrs = []
        if "fill" in L:
            attrs.append(f'android:fillColor="{L["fill"]}"')
        if "stroke" in L:
            attrs += [f'android:strokeColor="{L["stroke"]}"', f'android:strokeWidth="{f(L["width"])}"',
                      'android:strokeLineJoin="round"']
        if L.get("evenodd"):
            attrs.append('android:fillType="evenOdd"')
        out.append("        <path")
        out += [f"            {a}" for a in attrs]
        out.append(f'            android:pathData="{L["d"]}" />')
    out.append("    </group>")
    out.append("</vector>")
    return "\n".join(out) + "\n"


def svg_paths(layers):
    out = []
    for L in layers:
        a = [f'd="{L["d"]}"', f'fill="{L.get("fill", "none")}"']
        if "stroke" in L:
            a += [f'stroke="{L["stroke"]}"', f'stroke-width="{f(L["width"])}"', 'stroke-linejoin="round"']
        if L.get("evenodd"):
            a.append('fill-rule="evenodd"')
        out.append(f"<path {' '.join(a)}/>")
    return (f'<g transform="translate({f(C + SHIFT_X)} {f(C + SHIFT_Y)}) scale({f(SCALE)}) '
            f'translate({f(-C)} {f(-C)})">' + "\n".join(out) + "</g>")


def svg(body, view="0 0 108 108", defs=""):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="432" height="432" viewBox="{view}">'
            f"{defs}{body}</svg>\n")


def main():
    res, prev = sys.argv[1], sys.argv[2]
    def reach(x, y, p):  # distance from centre after the group transform
        return SCALE * (math.hypot(x - C + SHIFT_X / SCALE, y - C + SHIFT_Y / SCALE) + p)
    bad = [(x, y, p, reach(x, y, p)) for x, y, p in extremes if reach(x, y, p) > SAFE + 1e-6]
    for e in bad:
        print("outside safe zone: (%g,%g) pad %g -> %.2f" % e)
    worst = max(reach(x, y, p) for x, y, p in extremes)
    print(f"max extent from centre: {worst:.2f} (safe {SAFE})")

    os.makedirs(os.path.join(res, "drawable"), exist_ok=True)
    os.makedirs(os.path.join(res, "mipmap-anydpi-v26"), exist_ok=True)
    files = {
        "drawable/ic_launcher_foreground.xml": vector_xml(FOREGROUND, "Launcher icon foreground: bubble going to a PDA, palette of palm/tools/make_icon.py."),
        "drawable/ic_launcher_background.xml": BACKGROUND_XML,
        "drawable/ic_launcher_monochrome.xml": vector_xml(MONO, "Launcher icon, themed (monochrome) layer: alpha only, the launcher tints it. Details are holes (evenOdd)."),
        "mipmap-anydpi-v26/ic_launcher.xml": (
            '<?xml version="1.0" encoding="utf-8"?>\n'
            '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '    <background android:drawable="@drawable/ic_launcher_background" />\n'
            '    <foreground android:drawable="@drawable/ic_launcher_foreground" />\n'
            '    <monochrome android:drawable="@drawable/ic_launcher_monochrome" />\n'
            "</adaptive-icon>\n"),
    }
    for name, text in files.items():
        with open(os.path.join(res, name), "w") as fh:
            fh.write(text)
        print("wrote", name)

    os.makedirs(prev, exist_ok=True)
    fg, bg, mono = svg_paths(FOREGROUND), '<rect width="108" height="108" fill="%s"/>' % BG, svg_paths(MONO)
    guide = (f'<rect x="18" y="18" width="72" height="72" fill="none" stroke="#0a0" stroke-width="0.3"/>'
             f'<circle cx="54" cy="54" r="{SAFE}" fill="none" stroke="#f0f" stroke-width="0.3"/>')
    clip = '<defs><clipPath id="m"><circle cx="54" cy="54" r="36"/></clipPath></defs>'
    variants = {
        "square-108": svg(bg + fg),
        "circle-72": svg(f'<g clip-path="url(#m)">{bg}{fg}</g>', view="18 18 72 72", defs=clip),
        "monochrome-circle-72": svg(
            f'<g clip-path="url(#m)"><rect width="108" height="108" fill="#1d2b3a"/>'
            f'<g fill-opacity="1">{mono.replace("#000000", "#b8d4ff")}</g></g>',
            view="18 18 72 72", defs=clip),
        "debug-safezone": svg(bg + fg + guide),
    }
    for name, text in variants.items():
        sp = os.path.join(prev, name + ".svg")
        with open(sp, "w") as fh:
            fh.write(text)
        subprocess.run(["rsvg-convert", "-w", "432", "-h", "432", sp, "-o",
                        os.path.join(prev, name + ".png")], check=True)
        print("preview", name + ".png")
    for px in (48, 96):  # launcher-size check
        subprocess.run(["rsvg-convert", "-w", str(px), "-h", str(px),
                        os.path.join(prev, "circle-72.svg"), "-o",
                        os.path.join(prev, f"circle-72@{px}px.png")], check=True)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
