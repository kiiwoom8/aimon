"""Turn an image tool's flat white background into transparency (docs/ANIMATION.md 8.5).

  python tools/aimon_key_white.py <sheet on white.png> <out.png> [--holes [FRACTION]]

Gemini returns sheets on a flat white background (asked for, because it otherwise paints a fake checkerboard).
Background is the near-white region connected to the image border (so cream fur inside the outline stays), grown
one pixel; the anti-aliased edge pixels next to it are unmixed against white: a pixel c = a*f + (1 - a)*white gets
alpha a from how far its darkest channel is from white, and its colour is recovered as f = (c - (1 - a)*white) / a.
--holes also keys near-white regions the outline encloses (the open loops of Dambi's ribbon horns) when one covers at
least FRACTION of the image (default 0.001: a sheet cell's loop is about 0.003, a highlight under 0.0001); white highlights and cream fur are far smaller or not near-white.
"""

import sys
from collections import deque

import numpy as np
from PIL import Image

NEAR_WHITE = 238      # every channel at or above: background candidate
EDGE_DARK = 60        # an edge pixel this dark (min channel) or darker is fully opaque


def key_white(rgb, holes=0.0):
    h, w, _ = rgb.shape
    light = (rgb >= NEAR_WHITE).all(axis=2)
    bg = np.zeros((h, w), bool)
    q = deque()
    for x in range(w):
        for y in (0, h - 1):
            if light[y, x] and not bg[y, x]:
                bg[y, x] = True
                q.append((y, x))
    for y in range(h):
        for x in (0, w - 1):
            if light[y, x] and not bg[y, x]:
                bg[y, x] = True
                q.append((y, x))
    while q:
        y, x = q.popleft()
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < h and 0 <= nx < w and light[ny, nx] and not bg[ny, nx]:
                bg[ny, nx] = True
                q.append((ny, nx))
    if holes > 0:
        from scipy import ndimage
        lab, n = ndimage.label(light & ~bg)
        if n:
            sizes = ndimage.sum(np.ones_like(lab), lab, range(1, n + 1))
            big = [i + 1 for i, s in enumerate(sizes) if s >= holes * h * w]
            bg |= np.isin(lab, big)
    alpha = np.where(bg, 0.0, 1.0)
    # the ring of foreground pixels touching the background: unmix against white
    ring = ~bg & (np.roll(bg, 1, 0) | np.roll(bg, -1, 0) | np.roll(bg, 1, 1) | np.roll(bg, -1, 1))
    dark = rgb.min(axis=2).astype(np.float32)
    a = np.clip((255 - dark) / (255 - EDGE_DARK), 0, 1)
    alpha = np.where(ring, a, alpha)
    f = rgb.astype(np.float32)
    a3 = np.maximum(alpha[..., None], 1e-3)
    colour = np.clip((f - (1 - a3) * 255) / a3, 0, 255)
    out = np.dstack([np.where(alpha[..., None] > 0, colour, 0), alpha * 255])
    return out.round().astype(np.uint8)


def main():
    args = sys.argv[1:]
    holes = 0.0
    if "--holes" in args:
        i = args.index("--holes")
        holes = 0.001
        if i + 1 < len(args) and not args[i + 1].endswith(".png"):
            holes = float(args.pop(i + 1))
        args.pop(i)
    if len(args) != 2:
        sys.exit(__doc__)
    rgb = np.asarray(Image.open(args[0]).convert("RGB"))
    Image.fromarray(key_white(rgb, holes), "RGBA").save(args[1])
    print(f"{args[1]}: background keyed out")


if __name__ == "__main__":
    main()
