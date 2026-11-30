"""Make an approved ChatGPT / Gemini render a form's reference (docs/ANIMATION.md 2, 8).

  python tools/aimon_fit_reference.py <render.png> assets/species/<line>/species.json <form> [--source-name NAME]

Keeps the render unchanged as art/<form>/source/<NAME>.png and writes
  art/<form>/reference@4x.png  the render scaled so the stand pose is body_height tall (x4), feet on the pivot
  art/<form>/reference.png     the same at 1x (premultiplied Lanczos)
The render must have a transparent background (ask the image tool for one). Code-drawn guides
(concept/draw.py) never overwrite a reference once art/<form>/source/ exists.
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SCALE = 4
SOLID = 100


def premultiplied_resize(im, size):
    a = np.asarray(im).astype(np.float32) / 255.0
    pm = np.dstack([a[..., :3] * a[..., 3:4], a[..., 3:4]])
    pm_img = Image.fromarray((pm * 255).round().clip(0, 255).astype(np.uint8), "RGBA")
    small = np.asarray(pm_img.resize(size, Image.LANCZOS)).astype(np.float32) / 255.0
    alpha = small[..., 3:4]
    rgb = np.where(alpha > 0, small[..., :3] / np.maximum(alpha, 1e-6), 0)
    return Image.fromarray((np.dstack([rgb, alpha]) * 255).round().clip(0, 255).astype(np.uint8), "RGBA")


def box_and_contact(im):
    a = np.asarray(im)[..., 3]
    ys, xs = np.nonzero(a >= SOLID)
    if not len(xs):
        sys.exit("the render has no solid pixels (is the background transparent?)")
    top, bottom = ys.min(), ys.max()
    band = a[bottom - max(3, (bottom - top) // 12):bottom + 1] >= SOLID
    _, bx = np.nonzero(band)
    return xs.min(), top, xs.max(), bottom, float(np.median(bx))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("render")
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--source-name", default="stand")
    args = ap.parse_args()
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next((f for f in sp["forms"] if f["id"] == args.form), None)
    if not form:
        sys.exit(f"no form {args.form} in {sp_path}")
    src = Image.open(args.render).convert("RGBA")
    if np.asarray(src)[..., 3].min() > 10:
        sys.exit("the render has no transparent background; ask the image tool for a transparent PNG")
    out = sp_path.parent / "art" / form["id"]
    (out / "source").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(args.render, out / "source" / f"{args.source_name}.png")

    cw, ch = form["canvas"][0] * SCALE, form["canvas"][1] * SCALE
    px, py = form["pivot"][0] * SCALE, form["pivot"][1] * SCALE
    left, top, right, bottom, contact = box_and_contact(src)
    k = form["body_height"] * SCALE / (bottom - top + 1)
    scaled = src.resize((max(1, round(src.width * k)), max(1, round(src.height * k))), Image.LANCZOS)
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    canvas.alpha_composite(scaled, (round(px - contact * k), round(py - (bottom + 1) * k)))
    l2, t2, r2, b2, c2 = box_and_contact(canvas)
    if l2 < 2 * SCALE or r2 >= cw - 2 * SCALE or t2 < 2 * SCALE:
        print(f"warning: the pose reaches the cell edge (box {l2},{t2}-{r2},{b2} in {cw}x{ch}); "
              f"its width does not fit this stage's canvas at body_height {form['body_height']}")
    canvas.save(out / "reference@4x.png")
    premultiplied_resize(canvas, tuple(form["canvas"])).save(out / "reference.png")
    print(f"{form['id']}: height {(b2 - t2 + 1) / SCALE:.1f} px (body_height {form['body_height']}), "
          f"feet at x {c2 / SCALE:.1f} (pivot {form['pivot'][0]}), box {l2 / SCALE:.0f},{t2 / SCALE:.0f}-"
          f"{r2 / SCALE:.0f},{b2 / SCALE:.0f} in {form['canvas'][0]}x{form['canvas'][1]}")


if __name__ == "__main__":
    main()
