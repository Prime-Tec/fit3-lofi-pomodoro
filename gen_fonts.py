# SPDX-License-Identifier: Apache-2.0
"""gen_fonts.py: generates lofi_fonts.h using an open-source sans TTF (Rubik/Roboto/DejaVu)
for text/digits and clean procedural vector-drawn 2-bpp glyphs for the 8 UI icons (zero proprietary fonts)."""
import argparse, math, os, shutil, subprocess, sys
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))


def find_toolkit():
    root = os.path.dirname(HERE)
    for c in (
        os.environ.get("FIT3_TOOLKIT", ""),
        os.path.join(root, "fit3-toolkit"),
        os.path.join(root, "toolkit"),
        os.path.join(os.path.dirname(root), "fit3-toolkit"),
        os.path.join(os.path.dirname(root), "toolkit"),
    ):
        if c and os.path.isdir(os.path.join(c, "src", "assets")):
            return c
    raise SystemExit("Cannot locate fit3-toolkit. Set FIT3_TOOLKIT=/path/to/fit3-toolkit")


sys.path.insert(0, os.path.join(find_toolkit(), "src", "assets"))
import mkfont


def find_ttf(user_path=None):
    if user_path and os.path.isfile(user_path):
        return user_path
    for name in ("Rubik:style=Regular", "Roboto:style=Regular", "DejaVu Sans:style=Book"):
        if shutil.which("fc-match"):
            r = subprocess.run(["fc-match", "-f", "%{file}", name], capture_output=True, text=True)
            if r.returncode == 0 and os.path.isfile(r.stdout.strip()):
                return r.stdout.strip()
    for path in (
        r"C:\Windows\Fonts\Rubik-Regular.ttf",
        r"C:\Windows\Fonts\Roboto-Regular.ttf",
        r"C:\Windows\Fonts\NotoSans-Regular.ttf",
        r"C:\Windows\Fonts\DejaVuSans.ttf",
        "/usr/share/fonts/truetype/roboto/unhinted/RobotoTTF/Roboto-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    ):
        if os.path.isfile(path):
            return path
    raise SystemExit("No open-source sans TTF found. Pass --font /path/to/Rubik-Regular.ttf")


def render_ttf(ttf, size, chars, name, fixed=False):
    cps = sorted({ord(c) for c in chars})
    have = mkfont.ttf_codepoints(ttf)
    missing = [chr(c) for c in cps if c not in have]
    assert not missing, f"Missing glyphs in {ttf}: {missing}"
    asc, desc, gl = mkfont.render(ttf, size, cps, 2)
    bm = bytearray(b"\0")
    ix = [0]
    for g in gl[1:]:
        b = mkfont.pack(g["px"], 2)
        ix.append(len(bm) if b else 0)
        bm += b
    if fixed:
        adv = max(g["adv"] for g in gl[1:] if chr(g["cp"]).isdigit())
        for g in gl[1:]:
            if chr(g["cp"]).isdigit():
                g["x"] += (adv - g["adv"]) // 32
                g["adv"] = adv
    f = dict(size=size, bpp=2, ascent=asc, descent=desc, cps=cps, glyphs=gl, bitmap_index=ix, bitmap=bytes(bm), cmaps=mkfont.plan_cmaps(cps))
    print(f"{name}: {len(cps)} glyphs, {len(bm) + 16 * len(gl)} B, line_height={asc + desc}")
    return mkfont.emit(f, name)


def draw_icon_glyph(cp, size=30):
    """Draw one procedural UI icon at 8x supersampling and downsample to size x size L image."""
    S = 8
    N = size * S
    im = Image.new("L", (N, N), 0)
    d = ImageDraw.Draw(im)
    c = N / 2.0
    sw = max(2, int(round(1.9 * S)))

    def pt(x, y):
        return (x * S, y * S)

    if cp == 0xF5B0:  # Play (filled triangle, optically centered)
        d.polygon([pt(8.5, 4.0), pt(8.5, 26.0), pt(25.5, 15.0)], fill=255)
    elif cp == 0xF8AE:  # Pause (two crisp vertical bars)
        d.rounded_rectangle([pt(6.8, 4.5), pt(12.6, 25.5)], radius=2.2 * S, fill=255)
        d.rounded_rectangle([pt(17.4, 4.5), pt(23.2, 25.5)], radius=2.2 * S, fill=255)
    elif cp == 0xE893:  # Skip next (clean outlined triangle + vertical bar)
        tri = [pt(6.0, 6.8), pt(6.0, 23.2), pt(18.5, 15.0), pt(6.0, 6.8)]
        d.line(tri, fill=255, width=sw, joint="curve")
        d.line([pt(22.5, 6.8), pt(22.5, 23.2)], fill=255, width=sw)
        for px, py in ((6.0, 6.8), (6.0, 23.2), (18.5, 15.0), (22.5, 6.8), (22.5, 23.2)):
            r = sw / 2.0
            d.ellipse([px * S - r, py * S - r, px * S + r, py * S + r], fill=255)
    elif cp == 0xE72C:  # Reset (clockwise circular arrow with crisp chevron head)
        R = 9.8 * S
        pts = []
        for deg in range(25, 325, 4):
            a = math.radians(deg)
            pts.append((c + R * math.cos(a), c + R * math.sin(a)))
        d.line(pts, fill=255, width=sw, joint="curve")
        for ex, ey in (pts[0], pts[-1]):
            r = sw / 2.0
            d.ellipse([ex - r, ey - r, ex + r, ey + r], fill=255)
        # Arrowhead at pts[-1] (321 deg, top-right) pointing clockwise along tangent (+51 deg)
        ax, ay = pts[-1]
        back = math.radians(321 + 90 + 180)
        hl = 5.4 * S
        for delta in (-0.68, 0.68):
            bx = ax + hl * math.cos(back + delta)
            by = ay + hl * math.sin(back + delta)
            d.line([(bx, by), (ax, ay)], fill=255, width=sw)
            r = sw / 2.0
            d.ellipse([bx - r, by - r, bx + r, by + r], fill=255)
    elif cp == 0xE713:  # Settings gear (8 teeth + inner ring)
        R_in, R_out = 7.4 * S, 11.2 * S
        poly = []
        for k in range(8):
            a0 = k * math.pi / 4.0
            for da, r in ((-0.26, R_in), (-0.15, R_out), (0.15, R_out), (0.26, R_in)):
                poly.append((c + r * math.cos(a0 + da), c + r * math.sin(a0 + da)))
        poly.append(poly[0])
        d.line(poly, fill=255, width=int(round(1.6 * S)), joint="curve")
        r_mid = 3.8 * S
        d.ellipse([c - r_mid, c - r_mid, c + r_mid, c + r_mid], outline=255, width=int(round(1.6 * S)))
    elif cp == 0xEC4F:  # Music note (outlined eighth note)
        w = int(round(1.6 * S))
        # Notehead (oval bottom-left)
        d.ellipse([pt(6.5, 17.5), pt(15.5, 24.5)], outline=255, width=w)
        # Stem
        d.line([pt(15.0, 20.5), pt(15.0, 6.0)], fill=255, width=w)
        # Flag
        flag = [pt(15.0, 6.0), pt(22.0, 8.8), pt(23.2, 13.5), pt(20.0, 16.0)]
        d.line(flag, fill=255, width=w, joint="curve")
    elif cp == 0xE710:  # Plus
        w = int(round(2.3 * S))
        d.line([pt(7.5, 15.0), pt(22.5, 15.0)], fill=255, width=w)
        d.line([pt(15.0, 7.5), pt(15.0, 22.5)], fill=255, width=w)
        for px, py in ((7.5, 15.0), (22.5, 15.0), (15.0, 7.5), (15.0, 22.5)):
            r = w / 2.0
            d.ellipse([px * S - r, py * S - r, px * S + r, py * S + r], fill=255)
    elif cp == 0xE738:  # Minus
        w = int(round(2.3 * S))
        d.line([pt(7.5, 15.0), pt(22.5, 15.0)], fill=255, width=w)
        for px, py in ((7.5, 15.0), (22.5, 15.0)):
            r = w / 2.0
            d.ellipse([px * S - r, py * S - r, px * S + r, py * S + r], fill=255)
    else:
        raise ValueError(f"Unknown icon codepoint {cp:#x}")

    return im.resize((size, size), Image.LANCZOS)


def render_icons(size=30, name="LOFI_ICO"):
    cps = sorted([0xF5B0, 0xF8AE, 0xE893, 0xE72C, 0xE713, 0xEC4F, 0xE710, 0xE738])
    bpp = 2
    mx = (1 << bpp) - 1
    asc, desc = size, 0
    gl = [dict(cp=0, adv=0, w=0, h=0, x=0, y=0, px=[])]
    bm = bytearray(b"\0")
    ix = [0]
    for cp in cps:
        im = draw_icon_glyph(cp, size)
        bb = im.getbbox()
        crop = im.crop(bb)
        w, h = crop.size
        px = [(v * mx + 127) // 255 for v in crop.tobytes()]
        g = dict(cp=cp, adv=size * 16, w=w, h=h, x=bb[0], y=size - bb[3], px=px)
        gl.append(g)
        b = mkfont.pack(px, bpp)
        ix.append(len(bm) if b else 0)
        bm += b
    f = dict(size=size, bpp=bpp, ascent=asc, descent=desc, cps=cps, glyphs=gl, bitmap_index=ix, bitmap=bytes(bm), cmaps=mkfont.plan_cmaps(cps))
    print(f"{name}: {len(cps)} procedural icons, {len(bm) + 16 * len(gl)} B, line_height={asc + desc}")
    return mkfont.emit(f, name)


def main():
    ap = argparse.ArgumentParser(description="Generate lofi_fonts.h from open-source sans TTF + procedural icons.")
    ap.add_argument("--font", help="Path to open-source TTF (e.g. Rubik-Regular.ttf or Roboto-Regular.ttf)")
    args = ap.parse_args()

    ttf = find_ttf(args.font)
    txt = "".join(map(chr, range(0x20, 0x7f)))
    out = "/* SPDX-License-Identifier: Apache-2.0 */\n/* Generated by gen_fonts.py from %s + procedural icons */\n" % os.path.basename(ttf)
    out += render_ttf(ttf, 22, txt, "LOFI_TXT")
    out += render_ttf(ttf, 66, "0123456789:", "LOFI_NUM", fixed=True)
    out += render_icons(30, "LOFI_ICO")
    open(os.path.join(HERE, "lofi_fonts.h"), "w", encoding="utf-8", newline="\n").write(out)


if __name__ == "__main__":
    main()
