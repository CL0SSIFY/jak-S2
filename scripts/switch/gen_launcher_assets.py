#!/usr/bin/env python3
"""Generate the multi-game launcher's built-in images (AI-assisted).

Writes PNGs to game/switch/launcher/ and the embedded-bytes header
game/switch/launcher/launcher_assets.h (both committed, so the Switch build needs no
Python/PIL). Re-run after changing the look:

    python3 scripts/switch/gen_launcher_assets.py

Cover art is NOT embedded: the launcher reads sdmc:/switch/opengoal/covers/<game>.jpg at
runtime (user-supplied) and falls back to the built-in tile_<game>.png made here.

Inputs: game/switch/gk-logo-jak{1,2,3}.jpg. Fonts: Noto Sans / DejaVu Sans (host only).
Layout constants must match game/switch/launcher_ui.cpp.
"""
import io
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SW = os.path.join(ROOT, "game", "switch")
OUT = os.path.join(SW, "launcher")
FONT_DIRS = ["/usr/share/fonts/truetype/noto", "/usr/share/fonts/truetype/dejavu"]

TILE_W, TILE_H = 456, 640  # == launcher_ui.cpp kTileW/kTileH
WHITE = (240, 243, 248)
MUTED = (150, 156, 170)
DARK = (20, 21, 24)

GAMES = [
    ("jak1", "Jak and Daxter: The Precursor Legacy", "Naughty Dog · 2001", (245, 130, 32)),
    ("jak2", "Jak II", "Naughty Dog · 2003", (150, 60, 200)),
    ("jak3", "Jak 3", "Naughty Dog · 2004", (45, 95, 225)),
]


def font(bold, size):
    names = ["NotoSans-Bold.ttf", "DejaVuSans-Bold.ttf"] if bold else ["NotoSans-Regular.ttf", "DejaVuSans.ttf"]
    for d in FONT_DIRS:
        for n in names:
            p = os.path.join(d, n)
            if os.path.exists(p):
                return ImageFont.truetype(p, size)
    sys.exit("no Noto Sans / DejaVu Sans font found")


def text_img(text, f, fill, pad=4):
    tmp = ImageDraw.Draw(Image.new("RGBA", (1, 1)))
    l, t, r, b = tmp.textbbox((0, 0), text, font=f)
    asc, desc = f.getmetrics()
    im = Image.new("RGBA", (int(r - l) + 2 * pad, asc + desc + 2 * pad), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((pad - l, pad), text, font=f, fill=fill)
    return im


def logo_rgba(game_id, size):
    """The logo JPEG has a white background and white eye holes: key white out to alpha."""
    im = Image.open(os.path.join(SW, f"gk-logo-{game_id}.jpg")).convert("RGB").resize((size, size), Image.LANCZOS)
    out = Image.new("RGBA", im.size)
    px, opx = im.load(), out.load()
    for y in range(size):
        for x in range(size):
            r, g, b = px[x, y]
            a = 1.0 - max(0.0, (min(r, g, b) / 255.0 - 0.78) / 0.22)
            a = max(0.0, min(1.0, a))
            if a > 0:
                c = [int(max(0, min(255, (v - 255 * (1 - a)) / a))) for v in (r, g, b)]
                opx[x, y] = (c[0], c[1], c[2], int(a * 255))
    return out


def fallback_tile(gid, title, accent):
    """Shown when no cover image is on the SD card: accent gradient + logo + title."""
    im = Image.new("RGBA", (TILE_W, TILE_H))
    d = ImageDraw.Draw(im)
    for y in range(TILE_H):
        t = y / (TILE_H - 1)
        top = tuple(int(c * 0.55) for c in accent)
        bot = tuple(int(c * 0.18) for c in accent)
        d.line([(0, y), (TILE_W, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(top, bot)) + (255,))
    lg = logo_rgba(gid, 300)
    im.alpha_composite(lg, ((TILE_W - 300) // 2, 120))
    short = title.split(":")[0]
    ti = text_img(short, font(True, 46), WHITE)
    im.alpha_composite(ti, ((TILE_W - ti.width) // 2, 470))
    return im


def button(label, text):
    f = font(False, 34)
    r = 22
    t = text_img(text, f, WHITE)
    im = Image.new("RGBA", (2 * r + 14 + t.width, max(2 * r, t.height)), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    cy = im.height // 2
    d.ellipse([0, cy - r, 2 * r, cy + r], fill=WHITE)
    bf = font(True, 26)
    w = d.textlength(label, font=bf)
    d.text((r - w / 2, cy - 18), label, font=bf, fill=DARK)
    im.alpha_composite(t, (2 * r + 14, cy - t.height // 2))
    return im


def hints():
    a, p = button("A", "Start"), button("+", "Exit")
    im = Image.new("RGBA", (a.width + 44 + p.width, max(a.height, p.height)), (0, 0, 0, 0))
    im.alpha_composite(a, (0, 0))
    im.alpha_composite(p, (a.width + 44, 0))
    return im


def pill(text):
    t = text_img(text, font(True, 28), WHITE)
    im = Image.new("RGBA", (t.width + 44, t.height + 14), (0, 0, 0, 0))
    ImageDraw.Draw(im).rounded_rectangle([0, 0, im.width - 1, im.height - 1], im.height // 2, fill=(0, 0, 0, 190))
    im.alpha_composite(t, (22, 7))
    return im


def avatar():
    s = 88
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    ImageDraw.Draw(im).ellipse([0, 0, s - 1, s - 1], fill=(240, 243, 248, 255))
    lg = logo_rgba("jak1", 66)
    im.alpha_composite(lg, ((s - 66) // 2, (s - 66) // 2 + 2))
    return im


def hbmenu_icon():
    size = 256
    im = Image.new("RGBA", (size, size))
    d = ImageDraw.Draw(im)
    for y in range(size):
        t = y / (size - 1)
        d.line([(0, y), (size, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip((44, 45, 50), (22, 23, 26))) + (255,))
    for gid, (dx, dy, s) in zip(["jak1", "jak3", "jak2"], [(-60, 4, 124), (60, 4, 124), (0, -20, 146)]):
        im.alpha_composite(logo_rgba(gid, s), ((size - s) // 2 + dx, (size - s) // 2 + dy))
    t = text_img("OpenGOAL", font(True, 30), WHITE)
    im.alpha_composite(t, ((size - t.width) // 2, size - t.height - 12))
    return im.convert("RGB")


def png_bytes(im):
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return b.getvalue()


def main():
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):
        if f.endswith(".png"):
            os.remove(os.path.join(OUT, f))
    assets = {}
    for gid, title, sub, accent in GAMES:
        assets[f"tile_{gid}"] = fallback_tile(gid, title, accent)
        assets[f"title_{gid}"] = text_img(title, font(True, 52), WHITE)
        assets[f"sub_{gid}"] = text_img(sub, font(False, 30), MUTED)
        assets[f"loading_{gid}"] = text_img("Starting " + title.split(":")[0] + "…", font(False, 40), WHITE)
    assets["hints"] = hints()
    assets["not_installed"] = pill("Not installed")
    assets["avatar"] = avatar()
    assets["credit"] = text_img("OpenGOAL · Switch 2 port", font(False, 26), MUTED)

    lines = ["// Generated by scripts/switch/gen_launcher_assets.py -- do not edit. (AI-assisted)",
             "#pragma once", ""]
    total = 0
    for name, im in assets.items():
        data = png_bytes(im)
        im.save(os.path.join(OUT, name + ".png"))
        total += len(data)
        lines.append(f"// {name}.png {im.size[0]}x{im.size[1]}")
        lines.append(f"static const unsigned char k_launcher_{name}[] = {{")
        for i in range(0, len(data), 24):
            lines.append("  " + ",".join(str(v) for v in data[i:i + 24]) + ",")
        lines.append("};")
        lines.append("")
    with open(os.path.join(OUT, "launcher_assets.h"), "w") as f:
        f.write("\n".join(lines))
    hbmenu_icon().save(os.path.join(SW, "gk-icon-opengoal.jpg"), "JPEG", quality=92)
    print(f"{len(assets)} images, {total // 1024} KiB embedded; icon -> game/switch/gk-icon-opengoal.jpg")


if __name__ == "__main__":
    main()
