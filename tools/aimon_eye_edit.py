"""Make an eyes-only clip (blink) from an image tool's edit of the hub drawing itself (docs/ANIMATION.md 8.5).

  python tools/aimon_eye_edit.py <edit sheet.png> <species.json> <form> --cells 2 [--hub stand] [--as blink]
        [--order hub,1,2,1,hub --ms 50,50,60,50,40]

A blink is the hub drawing with only the eyelids moving. Separately generated blink drawings differ from the idle
drawing in the whole body (Nyamo's old blink: 4 % narrower), so every blink changed her shape. The image tool is
asked to edit the hub drawing itself (one cell per eye state). Each cell is fitted onto the hub: scaled to its
outline area and shifted to the best outline overlap, since the pose is the same. Then only the eye region (the
hub's eyes in the head_ruler colour, grown 60 %, feathered) is taken from the edit; every other pixel stays the hub
drawing itself. The clip is written as art/<form>/clips/<as>.png and @4x.png, and listed in species.json.
"""

import argparse
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))

from aimon_assemble_clip import SOLID, split, write_clip   # noqa: E402
from aimon_head_scale import eye_mask, overlap, ruler_of     # noqa: E402

SCALE = 4


def fit_onto(cell, hub):
    """The cell scaled to the hub's outline area and moved to the best overlap with it, on the hub's canvas."""
    h, w = hub.shape[:2]
    area = np.count_nonzero(hub[..., 3] >= SOLID)
    k = math.sqrt(area / max(1, np.count_nonzero(np.asarray(cell)[..., 3] >= SOLID)))
    big = cell.resize((max(1, round(cell.width * k)), max(1, round(cell.height * k))), Image.LANCZOS)
    ys, xs = np.nonzero(hub[..., 3] >= SOLID)
    best, best_iou = None, -1.0
    x0 = int(xs.mean() - np.asarray(big)[..., 3].nonzero()[1].mean())
    y0 = int(ys.max() + 1 - (np.asarray(big)[..., 3] >= SOLID).nonzero()[0].max() - 1)
    for dy in range(-12, 13, 2):
        for dx in range(-24, 25, 2):
            canvas = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            canvas.alpha_composite(big, (x0 + dx, y0 + dy))
            arr = np.asarray(canvas)
            iou = overlap(arr, hub)
            if iou > best_iou:
                best, best_iou = arr, iou
    return best, best_iou


def eye_region(hub, ruler, grow=0.6):
    m = eye_mask(hub, ruler)
    ys, xs = np.nonzero(m)
    cy, cx = (ys.min() + ys.max()) / 2, (xs.min() + xs.max()) / 2
    hh, hw = (ys.max() - ys.min()) / 2 * (1 + grow), (xs.max() - xs.min()) / 2 * (1 + grow)
    mask = np.zeros(hub.shape[:2], np.uint8)
    mask[int(cy - hh):int(cy + hh), int(cx - hw):int(cx + hw)] = 255
    soft = Image.fromarray(mask).filter(ImageFilter.GaussianBlur(radius=float(max(2.0, hw * 0.08))))
    # only inside the hub's own outline, well clear of it: the head's contour always stays the hub's
    inside = Image.fromarray(((hub[..., 3] >= SOLID) * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(13))
    inside = inside.filter(ImageFilter.GaussianBlur(radius=3))
    return (np.asarray(soft).astype(np.float32) * np.asarray(inside).astype(np.float32) / 255 / 255)[..., None]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sheet")
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--cells", type=int, default=2, help="eye states side by side in the edit sheet")
    ap.add_argument("--hub", default="stand")
    ap.add_argument("--as", dest="as_clip", default="blink")
    ap.add_argument("--order", default="hub,1,2,1,hub", help="drawings in play order: hub or a cell number")
    ap.add_argument("--ms", default="50,50,60,50,40")
    ap.add_argument("--min-iou", type=float, default=0.9, help="same-pose gate; thin parts (Dambi's horn loops) lower the overlap")
    args = ap.parse_args()
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == args.form)
    out = sp_path.parent / "art" / form["id"]
    hub_path = out / ("reference@4x.png" if args.hub == "stand" else f"hubs/{args.hub}@4x.png")
    hub = np.asarray(Image.open(hub_path).convert("RGBA"))
    ruler = ruler_of(form)
    cells = [c for c, _, _ in split(Image.open(args.sheet).convert("RGBA"), args.cells, 1)]
    region = eye_region(hub, ruler)
    states = []
    for i, cell in enumerate(cells, start=1):
        fitted, iou = fit_onto(cell, hub)
        print(f"cell {i}: outline overlap with the hub {iou:.3f}")
        if iou < args.min_iou:
            sys.exit(f"cell {i} is not the hub drawing redrawn (IoU {iou:.2f} < {args.min_iou}): ask for an edit of the drawing")
        pm_hub = hub.astype(np.float32)
        mix = fitted.astype(np.float32) * region + pm_hub * (1 - region)
        states.append(mix.round().clip(0, 255).astype(np.uint8))
    frames = [Image.fromarray(hub if o == "hub" else states[int(o) - 1], "RGBA") for o in args.order.split(",")]
    ms = [int(v) for v in args.ms.split(",")]
    if len(ms) != len(frames):
        sys.exit(f"{len(ms)} durations for {len(frames)} drawings")
    (out / "source").mkdir(exist_ok=True)
    Image.open(args.sheet).save(out / "source" / f"{args.as_clip}-sheet.png")
    write_clip(frames, form, args.as_clip, out, ms)
    form["art"].setdefault("clips", {})[args.as_clip] = f"art/{form['id']}/clips/{args.as_clip}.png"
    sp_path.write_text(json.dumps(sp, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="")


if __name__ == "__main__":
    main()
