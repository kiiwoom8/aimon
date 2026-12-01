"""Turn an image tool's flat white background into transparency (docs/ANIMATION.md 8.5).

  python tools/aimon_key_white.py <sheet on white.png> <out.png>

Gemini returns sheets on a flat white background (asked for, because it otherwise paints a fake checkerboard).
Background is the near-white region connected to the image border (so cream fur inside the outline stays), grown
one pixel; the anti-aliased edge pixels next to it are unmixed against white: a pixel c = a*f + (1 - a)*white gets
alpha a from how far its darkest channel is from white, and its colour is recovered as f = (c - (1 - a)*white) / a.
"""

import sys
from collections import deque

import numpy as np
from PIL import Image

NEAR_WHITE = 238      # every channel at or above: background candidate
EDGE_DARK = 60        # an edge pixel this dark (min channel) or darker is fully opaque


def key_white(rgb):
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
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rgb = np.asarray(Image.open(sys.argv[1]).convert("RGB"))
    Image.fromarray(key_white(rgb), "RGBA").save(sys.argv[2])
    print(f"{sys.argv[2]}: background keyed out")


if __name__ == "__main__":
    main()
