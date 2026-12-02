"""Cut an effect sprite sheet (docs/ANIMATION.md 6) into the strip the apps draw over the pet.

The sheet comes from ChatGPT or Gemini: glowing light on pure black, a grid of square cells read left to right,
top to bottom. Each cell becomes one drawing whose alpha is its brightness (max of R, G, B after a small black
level), so drawing it "over" the pet adds light the way additive blending would, on every platform. All cells keep
one scale and one placement: the grid is cut evenly, the union of every cell's lit box decides one crop shared by
all, and the crop is padded to a square standing on its bottom edge (the apps stand it on the cell's bottom edge).

    python tools/aimon_fx_sheet.py <sheet.png> <out.png> --grid 4x3 [--size 256] [--black 10]

Writes <out.png>: a horizontal strip of N square drawings (RGBA), and prints each drawing's lit share.
"""
import argparse
import sys

import numpy as np
from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sheet")
    ap.add_argument("out")
    ap.add_argument("--grid", default="4x3")
    ap.add_argument("--size", type=int, default=256)
    ap.add_argument("--black", type=int, default=10, help="brightness at or below this is transparent")
    a = ap.parse_args()
    cols, rows = (int(v) for v in a.grid.lower().split("x"))
    im = np.asarray(Image.open(a.sheet).convert("RGB")).astype(np.float32)
    h, w = im.shape[:2]
    cw, ch = w // cols, h // rows
    cells = [im[r * ch:(r + 1) * ch, c * cw:(c + 1) * cw] for r in range(rows) for c in range(cols)]
    # one shared crop: the union of every cell's lit pixels, with a margin
    lit = np.zeros((ch, cw), bool)
    for cell in cells:
        lit |= cell.max(axis=2) > a.black * 2
    ys, xs = np.nonzero(lit)
    if not len(ys):
        sys.exit("the sheet is empty")
    m = max(2, cw // 40)
    top, bottom = max(0, ys.min() - m), min(ch, ys.max() + 1 + m)
    # horizontally centred on the cell (the effect is centred on the pet), as wide as the widest lit part needs
    half = max(cw // 2 - xs.min(), xs.max() + 1 - cw // 2) + m
    side = max(bottom - top, 2 * half)
    out = Image.new("RGBA", (a.size * len(cells), a.size), (0, 0, 0, 0))
    for i, cell in enumerate(cells):
        sq = np.zeros((side, side, 3), np.float32)
        x0 = cw // 2 - side // 2
        src_x0, src_x1 = max(0, x0), min(cw, x0 + side)
        src_y0 = max(0, bottom - side)
        part = cell[src_y0:bottom, src_x0:src_x1]
        sq[side - part.shape[0]:, src_x0 - x0:src_x0 - x0 + part.shape[1]] = part
        v = np.clip((sq - a.black) * 255.0 / (255.0 - a.black), 0, 255)
        alpha = v.max(axis=2)
        rgb = np.where(alpha[..., None] > 0, v * 255.0 / np.maximum(alpha[..., None], 1), 0)
        rgba = np.dstack([rgb, alpha]).round().astype(np.uint8)
        tile = Image.fromarray(rgba, "RGBA").resize((a.size, a.size), Image.LANCZOS)
        out.paste(tile, (i * a.size, 0))
        print(f"drawing {i + 1:2d}: lit {100.0 * (alpha > 8).mean():5.1f} %")
    out.save(a.out, optimize=True)
    print(f"{a.out}: {len(cells)} drawings of {a.size} px (crop {side} px of a {cw}x{ch} cell)")


if __name__ == "__main__":
    main()
