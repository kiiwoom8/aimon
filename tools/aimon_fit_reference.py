"""Make an approved ChatGPT / Gemini render a form's reference (docs/ANIMATION.md 2, 8).

  python tools/aimon_fit_reference.py <render.png> assets/species/<line>/species.json <form> [--source-name NAME]
  python tools/aimon_fit_reference.py <render.png> <species.json> <form> --hub sit|lie|hang|ready|bag [--stand NAME]
                                     [--like OLD_HUB@4x.png | --k FACTOR]

Keeps the render unchanged as art/<form>/source/<NAME>.png and writes
  art/<form>/reference@4x.png  the render scaled so the stand pose is body_height tall (x4), feet on the pivot
  art/<form>/reference.png     the same at 1x (premultiplied Lanczos)
A hub pose (--hub) keeps the stand's scale (the factor that fits art/<form>/source/<stand>.png to body_height), so
the character stays one size; it stands on the pivot (hang: its top at the stand's top, centred on the pivot) and is
written to art/<form>/hubs/<hub>@4x.png and <hub>.png.
--like fits a hub whose eyes do not measure (lie: closed) by an earlier approved drawing of the same pose that the
render is an edit of: the width of the lowest third of the silhouette (body, folded legs, tail) is matched.
--k FACTOR scales the render by that factor as given: a hub drawn in the same image as an already fitted hub takes
that hub's factor (one image, one scale; Nyamong's lie took the sit's x1.076, 2026-12-14).
The render must have a transparent background (ask the image tool for one).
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


def low_width(im):
    """Width of the lowest third of the solid silhouette (an edit that turns the head keeps this part)."""
    a = np.asarray(im)[..., 3] >= SOLID
    ys, _ = np.nonzero(a)
    band = a[ys.max() - (ys.max() - ys.min()) // 3:ys.max() + 1]
    _, bx = np.nonzero(band)
    return float(bx.max() - bx.min() + 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("render")
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--source-name", default="stand")
    ap.add_argument("--hub", choices=["sit", "lie", "hang", "ready", "bag"])
    ap.add_argument("--stand", default=None, help="the stand render's name in source/ (default: the only *stand*.png)")
    ap.add_argument("--like", default=None, help="an earlier approved 4x drawing of this hub that the render edits")
    ap.add_argument("--k", type=float, default=None, help="scale factor to use as is (a hub drawn in the same image as an already fitted hub: that hub's factor)")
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
    cw, ch = form["canvas"][0] * SCALE, form["canvas"][1] * SCALE
    px, py = form["pivot"][0] * SCALE, form["pivot"][1] * SCALE
    left, top, right, bottom, contact = box_and_contact(src)
    if args.hub:
        stands = [p for p in (out / "source").glob("*.png") if (args.stand or "stand") in p.stem]
        if len(stands) != 1:
            sys.exit(f"--hub needs exactly one approved stand render in {out / 'source'} (found {len(stands)})")
        _, s_top, _, s_bottom, _ = box_and_contact(Image.open(stands[0]).convert("RGBA"))
        k = form["body_height"] * SCALE / (s_bottom - s_top + 1)
        # A separate generation is drawn at its own scale: a hub with open, neutral eyes is fitted by the
        # head instead (eye height = the reference's, docs/ANIMATION.md 4.10). Lie and ready (closed or squinting
        # eyes) keep the stand's factor until tools/aimon_head_scale.py fit chains them through their clips.
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from aimon_head_scale import eye_height, ruler_of
        ruler = ruler_of(form)
        ref_eye = eye_height(np.asarray(Image.open(out / "reference@4x.png").convert("RGBA")), ruler)
        eye = eye_height(np.asarray(src), ruler)
        if args.k:
            k = args.k
            print(f"{args.hub}: scaled by x{k:.3f} as given")
        elif args.like:
            k = low_width(Image.open(args.like).convert("RGBA")) / low_width(src)
            print(f"{args.hub}: fitted by its lower body to {args.like} (x{k:.3f})")
        elif ref_eye and eye and args.hub not in ruler["expression_hubs"] and args.hub != "lie":
            # lie sleeps: its closed lids are a line in the iris colour, not an eye height
            k = ref_eye / eye
            print(f"{args.hub}: fitted by eye height ({eye:.0f} px in the render -> {ref_eye:.0f} px)")
        else:
            print(f"{args.hub}: no neutral eye; stand's scale for now, then run tools/aimon_head_scale.py fit")
        shutil.copyfile(args.render, out / "source" / f"{args.hub}.png")
        x = round(px - (contact if args.hub != "hang" else (left + right) / 2) * k)
        if args.hub == "hang":   # top at the stand's top, lifted if the dangling feet would leave the cell
            y = min(round(py - form["body_height"] * SCALE - top * k), round(ch - 4 * SCALE - (bottom + 1) * k))
        else:
            y = round(py - (bottom + 1) * k)
    else:
        shutil.copyfile(args.render, out / "source" / f"{args.source_name}.png")
        k = form["body_height"] * SCALE / (bottom - top + 1)
        x, y = round(px - contact * k), round(py - (bottom + 1) * k)
    scaled = src.resize((max(1, round(src.width * k)), max(1, round(src.height * k))), Image.LANCZOS)
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    canvas.alpha_composite(scaled, (x, y))
    l2, t2, r2, b2, c2 = box_and_contact(canvas)
    if l2 < 2 * SCALE or r2 >= cw - 2 * SCALE or t2 < 2 * SCALE or b2 >= ch - 2 * SCALE:
        print(f"warning: the pose reaches the cell edge (box {l2},{t2}-{r2},{b2} in {cw}x{ch}); "
              f"its width does not fit this stage's canvas at body_height {form['body_height']}")
    if args.hub:
        (out / "hubs").mkdir(exist_ok=True)
        canvas.save(out / "hubs" / f"{args.hub}@4x.png")
        premultiplied_resize(canvas, tuple(form["canvas"])).save(out / "hubs" / f"{args.hub}.png")
    else:
        canvas.save(out / "reference@4x.png")
        premultiplied_resize(canvas, tuple(form["canvas"])).save(out / "reference.png")
    print(f"{form['id']}{' ' + args.hub if args.hub else ''}: height {(b2 - t2 + 1) / SCALE:.1f} px (body_height {form['body_height']}), "
          f"feet at x {c2 / SCALE:.1f} (pivot {form['pivot'][0]}), box {l2 / SCALE:.0f},{t2 / SCALE:.0f}-"
          f"{r2 / SCALE:.0f},{b2 / SCALE:.0f} in {form['canvas'][0]}x{form['canvas'][1]}")


if __name__ == "__main__":
    main()
