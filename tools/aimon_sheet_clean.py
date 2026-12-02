"""Remove the glow and specks an image tool leaves around the drawings of a sprite sheet (docs/ANIMATION.md 8.5).

  python tools/aimon_sheet_clean.py <sheet.png> <out.png> [--reach 3] [--min-part 0.02]

ChatGPT's image tool paints a soft pink cloud (alpha 1-99) around a character when it is asked for a transparent
background, and now and then a few stray opaque specks. Neither belongs to the drawing, and the 4x pack would show
them as a halo. This only deletes pixels, it draws nothing:
  - the drawing is the set of pixels with alpha >= SOLID (the checker's own threshold), grown by `--reach` px so the
    anti-aliased edge stays;
  - a part of it smaller than `--min-part` of the largest part (a speck) goes too;
  - every other pixel gets alpha 0.
The drawings, their size and their position are not changed. Prints how much was removed per sheet.
"""

import argparse

import numpy as np
from PIL import Image
from scipy import ndimage

SOLID = 100


def clean(rgba, reach, min_part):
    alpha = rgba[..., 3]
    solid = alpha >= SOLID
    lab, n = ndimage.label(ndimage.binary_dilation(solid, iterations=2))
    if not n:
        return rgba, 0, 0
    sizes = ndimage.sum(solid, lab, range(1, n + 1))
    keep_ids = [i + 1 for i, s in enumerate(sizes) if s >= min_part * sizes.max()]
    body = np.isin(lab, keep_ids) & solid
    allowed = ndimage.binary_dilation(body, iterations=reach)
    out = rgba.copy()
    removed = (alpha > 0) & ~allowed
    out[~allowed, 3] = 0
    out[~allowed, :3] = 0
    return out, int(removed.sum()), n - len(keep_ids)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sheet")
    ap.add_argument("out")
    ap.add_argument("--reach", type=int, default=3)
    ap.add_argument("--min-part", type=float, default=0.02)
    args = ap.parse_args()
    rgba = np.array(Image.open(args.sheet).convert("RGBA"))
    out, removed, specks = clean(rgba, args.reach, args.min_part)
    Image.fromarray(out, "RGBA").save(args.out)
    print(f"{args.sheet}: removed {removed} glow pixels and {specks} specks -> {args.out}")


if __name__ == "__main__":
    main()
