#!/usr/bin/env python3
"""make_assets.py <icon.png> <out dir>: the logo files an MSIX manifest names, resized from the ChatGPT icon
(assets/icon/aimon-icon.png). Only scaled and centred on a transparent canvas, never redrawn (CLAUDE.md: art comes
from ChatGPT / Gemini). Needs Pillow."""
import os
import sys

from PIL import Image

SIZES = {   # file name: (width, height)
    "StoreLogo.png": (50, 50),
    "Square44x44Logo.png": (44, 44),
    "Square150x150Logo.png": (150, 150),
    "Wide310x150Logo.png": (310, 150),
}


def main():
    src = Image.open(sys.argv[1]).convert("RGBA")
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    for name, (w, h) in SIZES.items():
        side = min(w, h)
        icon = src.resize((side, side), Image.LANCZOS)
        canvas = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        canvas.paste(icon, ((w - side) // 2, (h - side) // 2))
        canvas.save(os.path.join(out, name))
        print(name, w, h)


if __name__ == "__main__":
    main()
