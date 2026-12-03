#!/usr/bin/env python3
"""Writes every Aimon app icon from one picture: assets/icon/aimon-icon.png, the ChatGPT design (Kim 2026-12-03:
"modify app icon with modern and stylish style. use chatgpt"), square, background to the edges, the mark in the
central 60 %. Nothing is drawn here; the picture is only scaled and, for the PC and the browser tab, cut to a rounded
square the way Android and iOS mask it themselves.

  Android  android/app/src/main/res/mipmap-*/ic_launcher_{foreground,background}.png (adaptive icon, 108 dp layers;
           the launcher shows the inner 72 dp) and mipmap-anydpi-v26/ic_launcher{,_round}.xml
  PC       vim.ico (16-256 px, rounded square; the .exe and its windows)
  web      web/static/: favicon.png, apple-touch-icon.png, icon-192.png, icon-512.png (rounded, "any"),
           icon-maskable-512.png (full square, "maskable"), manifest.webmanifest

    python tools/aimon_icons.py [source.png]      (needs Pillow)
"""
import json
import pathlib
import sys

from PIL import Image, ImageChops, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "assets" / "icon" / "aimon-icon.png"
RES = ROOT / "android" / "app" / "src" / "main" / "res"
DENSITIES = {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}
ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
RADIUS = 0.225        # corner radius of the rounded square, as a share of the side (iOS-like)
MARGIN = 0.03         # air around the rounded square in the PC and browser icons
FG_SCALE = 0.88       # the picture's share of the 108 dp foreground layer: its mark (measured 19-83 % of the side)
                      # then sits inside the round mask too, and its edges stay outside the visible 72 dp
ADAPTIVE_XML = """<?xml version="1.0" encoding="utf-8"?>
<!-- written by tools/aimon_icons.py from assets/icon/aimon-icon.png (ChatGPT, 2026-12-03): the picture at 88 % is the
     foreground, its edge colour the background (outside the visible 72 dp). No monochrome layer, so themed icons keep
     the colours. -->
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@mipmap/ic_launcher_background" />
    <foreground android:drawable="@mipmap/ic_launcher_foreground" />
</adaptive-icon>
"""


def rounded(src: Image.Image, size: int) -> Image.Image:
    """the picture as a rounded square with MARGIN of transparent air, size x size, mask drawn at 4x for smooth edges"""
    big = size * 4
    inner = round(big * (1 - 2 * MARGIN))
    off = (big - inner) // 2
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).rounded_rectangle((off, off, off + inner - 1, off + inner - 1), radius=round(inner * RADIUS), fill=255)
    pic = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    pic.paste(src.resize((inner, inner), Image.LANCZOS), (off, off))
    pic.putalpha(ImageChops.multiply(pic.getchannel("A"), mask))
    return pic.resize((size, size), Image.LANCZOS)


def edge_colour(src: Image.Image):
    """the average colour of the picture's outer 2 % ring (the adaptive icon's background layer)"""
    small = src.convert("RGB").resize((50, 50), Image.LANCZOS)
    px = [small.getpixel((x, y)) for x in range(50) for y in range(50) if x in (0, 49) or y in (0, 49)]
    return tuple(sum(c[i] for c in px) // len(px) for i in range(3))


def main(source: pathlib.Path) -> None:
    src = Image.open(source).convert("RGBA")
    w, h = src.size
    if w != h or w < 512:
        sys.exit("%s: need a square picture of at least 512 px, got %dx%d" % (source, w, h))
    bg = edge_colour(src)

    for name, k in DENSITIES.items():
        side = round(108 * k)
        d = RES / ("mipmap-" + name)
        d.mkdir(parents=True, exist_ok=True)
        fg = Image.new("RGBA", (side, side), (0, 0, 0, 0))
        inner = round(side * FG_SCALE)
        fg.paste(src.resize((inner, inner), Image.LANCZOS), ((side - inner) // 2, (side - inner) // 2))
        fg.save(d / "ic_launcher_foreground.png", optimize=True)
        Image.new("RGB", (side, side), bg).save(d / "ic_launcher_background.png", optimize=True)
    for xml in ("ic_launcher.xml", "ic_launcher_round.xml"):
        (RES / "mipmap-anydpi-v26" / xml).write_text(ADAPTIVE_XML, encoding="utf-8", newline="\n")

    ico = rounded(src, 256)
    ico.save(ROOT / "vim.ico", sizes=[(s, s) for s in ICO_SIZES])   # PNG entries (Windows Vista and later)

    web = ROOT / "web" / "static"
    web.mkdir(parents=True, exist_ok=True)
    rounded(src, 64).save(web / "favicon.png", optimize=True)
    src.convert("RGB").resize((180, 180), Image.LANCZOS).save(web / "apple-touch-icon.png", optimize=True)
    rounded(src, 192).save(web / "icon-192.png", optimize=True)
    rounded(src, 512).save(web / "icon-512.png", optimize=True)
    src.convert("RGB").resize((512, 512), Image.LANCZOS).save(web / "icon-maskable-512.png", optimize=True)
    manifest = {
        "name": "아이몬", "short_name": "아이몬", "lang": "ko", "start_url": "/", "scope": "/", "display": "standalone",
        "background_color": "#f4f5f7", "theme_color": "#%02x%02x%02x" % bg,
        "icons": [
            {"src": "/icon-192.png", "sizes": "192x192", "type": "image/png", "purpose": "any"},
            {"src": "/icon-512.png", "sizes": "512x512", "type": "image/png", "purpose": "any"},
            {"src": "/icon-maskable-512.png", "sizes": "512x512", "type": "image/png", "purpose": "maskable"},
        ],
    }
    (web / "manifest.webmanifest").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print("icons written from %s (edge colour #%02x%02x%02x)" % (source, *bg))


if __name__ == "__main__":
    main(pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else SRC)
