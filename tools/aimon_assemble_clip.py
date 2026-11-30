"""Turn an approved ChatGPT / Gemini sprite sheet into a form's clip (docs/ANIMATION.md 8).

  python tools/aimon_assemble_clip.py <sheet.png> <species.json> <form> <clip> --grid 4x2 --ms 100
        [--scale first|median] [--anchor front|contact|centroid] [--order 1,2,3...]
  python tools/aimon_assemble_clip.py --breath <species.json> <form> [--hub stand|sit|lie|ready] [--as CLIP]
        [--drawings 12 --ms-breath 200 --amount 0.015]
  python tools/aimon_assemble_clip.py --reverse SRC <species.json> <form> --as CLIP --ms 100,83,...
  python tools/aimon_assemble_clip.py --sway <species.json> <form> [--as hang_loop --drawings 10 --ms-breath 120]

Sheet mode: splits the sheet into its grid cells (gutters found from the alpha profile), scales every drawing by one
factor (`first`: the first cell is the form's stand, scaled to body_height; `median`: the cells' median height is
body_height), stands each on the ground line and holds it in place by `anchor` (`front`: the front toes stay where
the stand's are, for planted clips; `contact`: the feet's middle on the pivot; `centroid`: the body's centre fixed,
for walks in place), and writes
  art/<form>/clips/<clip>.png      APNG at 1x (the checker reads this one)
  art/<form>/clips/<clip>@4x.png   APNG at 4x (HiDPI)
and keeps the sheet unchanged as art/<form>/source/<clip>-sheet.png. Then run the checker on the clip.

Breath mode: the idle breath is a 1-2 % rise of the chest and shoulders. Separately generated drawings cannot hold
pixel-level consistency at that size (every redraw moves lines more than the breath itself), so it animates the
approved stand drawing (reference@4x.png) with a smooth vertical stretch of the body above the legs: no new drawing.
"""

import argparse
import json
import math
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
    small = np.asarray(Image.fromarray((pm * 255).round().clip(0, 255).astype(np.uint8), "RGBA")
                       .resize(size, Image.LANCZOS)).astype(np.float32) / 255.0
    alpha = small[..., 3:4]
    rgb = np.where(alpha > 0, small[..., :3] / np.maximum(alpha, 1e-6), 0)
    return Image.fromarray((np.dstack([rgb, alpha]) * 255).round().clip(0, 255).astype(np.uint8), "RGBA")


def gutters(profile, divisions):
    margin = len(profile) // (4 * divisions)
    bounds = [0]
    for i in range(1, divisions):
        center = len(profile) * i // divisions
        bounds.append(min(range(center - margin, center + margin + 1),
                          key=lambda at: (profile[at - 1] + profile[at], abs(at - center))))
    return [*bounds, len(profile)]


def split(sheet, cols, rows):
    """-> [(drawing cropped to its box, box inside its grid cell, row)]"""
    opaque = np.asarray(sheet)[..., 3] >= SOLID
    cells = []
    ys = gutters(opaque.sum(axis=1), rows)
    for row, (top, bottom) in enumerate(zip(ys, ys[1:])):
        xs = gutters(opaque[top:bottom].sum(axis=0), cols)
        for left, right in zip(xs, xs[1:]):
            cell = sheet.crop((left, top, right, bottom))
            box = cell.getchannel("A").point(lambda v: 255 if v >= SOLID else 0).getbbox()
            if box is None:
                sys.exit(f"cell {len(cells) + 1} is empty")
            if box[0] == 0 or box[1] == 0 or box[2] == cell.width or box[3] == cell.height:
                print(f"warning: cell {len(cells) + 1} touches its grid boundary (a drawing may be cut)")
            cells.append((cell.crop(box), box, row))
    return cells


def features(im):
    a = np.asarray(im)[..., 3] >= SOLID
    ys, xs = np.nonzero(a)
    bottom, top = ys.max(), ys.min()
    band = a[bottom - max(3, (bottom - top) // 12):bottom + 1]
    _, bx = np.nonzero(band)
    return {"h": bottom - top + 1, "bottom": bottom, "front": bx.min(), "contact": float(np.median(bx)),
            "cx": float(xs.mean())}


def save_apng(frames, ms, path):
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=ms, loop=0, disposal=1, blend=0)


def write_clip(frames4, form, clip, out, ms):
    clips = out / "clips"
    clips.mkdir(exist_ok=True)
    small = [premultiplied_resize(f, tuple(form["canvas"])) for f in frames4]
    save_apng(small, ms, clips / f"{clip}.png")
    save_apng(frames4, ms, clips / f"{clip}@4x.png")
    print(f"{clip}: {len(frames4)} drawings, {sum(ms)} ms -> {clips / (clip + '.png')}")


def sheet_mode(args, sp_path, form, out):
    sheet = Image.open(args.sheet).convert("RGBA")
    cols, rows = (int(v) for v in args.grid.lower().split("x"))
    placed = split(sheet, cols, rows)
    if args.order:
        placed = [placed[int(i) - 1] for i in args.order.split(",")]
    cells = [c for c, _, _ in placed]
    feats = [features(c) for c in cells]
    first = features(Image.open(hub_image(out, args.first_hub)).convert("RGBA"))   # the pose cell 1 shows
    if args.scale == "first":
        k = first["h"] / feats[0]["h"]
    else:
        k = form["body_height"] * SCALE / float(np.median([f["h"] for f in feats]))
    stand = first
    ground = {}
    for _, box, row in placed:   # each sheet row's ground line: its lowest drawing stands on it
        ground[row] = max(ground.get(row, 0), box[3])
    cw, ch = form["canvas"][0] * SCALE, form["canvas"][1] * SCALE
    px, py = form["pivot"][0] * SCALE, form["pivot"][1] * SCALE
    frames = []
    box0 = placed[0][1]
    for (c, box, row), f in zip(placed, feats):
        s = c.resize((max(1, round(c.width * k)), max(1, round(c.height * k))), Image.LANCZOS)
        if args.anchor == "sheet":
            # where the drawing is in its cell: hops stay in the air, lunges travel; cell 1's front toes on the hub's
            x = stand["front"] - feats[0]["front"] * k + (box[0] - box0[0]) * k
            y = py - (ground[row] - box[1]) * k
        else:
            if args.anchor == "front":
                x = stand["front"] - f["front"] * k
            elif args.anchor == "centroid":
                x = stand["cx"] - f["cx"] * k
            else:
                x = px - f["contact"] * k
            y = py - (f["bottom"] + 1) * k
        canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        canvas.alpha_composite(s, (round(x), round(y)))
        frames.append(canvas)
    ms = [int(v) for v in args.ms.split(",")] if "," in args.ms else [int(args.ms)] * len(frames)
    if len(ms) != len(frames):
        sys.exit(f"{len(ms)} durations for {len(frames)} drawings")
    (out / "source").mkdir(exist_ok=True)
    shutil.copyfile(args.sheet, out / "source" / f"{args.clip}-sheet.png")
    write_clip(frames, form, args.clip, out, ms)
    return f"art/{form['id']}/clips/{args.clip}.png"


def load_apng(path):
    im = Image.open(path)
    frames = []
    for i in range(getattr(im, "n_frames", 1)):
        im.seek(i)
        frames.append(im.convert("RGBA").copy())
    return frames


def hub_image(out, hub):
    return out / ("reference@4x.png" if hub == "stand" else f"hubs/{hub}@4x.png")


def reverse_mode(args, form, out):
    """A clip played backwards (stand_up from sit_down): the same approved drawings, its own timing."""
    frames = load_apng(out / "clips" / f"{args.reverse}@4x.png")[::-1]
    ms = [int(v) for v in args.ms.split(",")] if "," in args.ms else [int(args.ms)] * len(frames)
    if len(ms) != len(frames):
        sys.exit(f"{len(ms)} durations for {len(frames)} drawings")
    write_clip(frames, form, args.as_clip, out, ms)
    return f"art/{form['id']}/clips/{args.as_clip}.png"


def sway_mode(args, form, out):
    """hang_loop: the held drawing swings gently (+-2.5 degrees, cosine) about the hold point; no redraw."""
    hub = Image.open(hub_image(out, "hang")).convert("RGBA")
    a = np.asarray(hub)[..., 3] >= 100
    ys, xs = np.nonzero(a)
    pivot = (float(xs.mean()), float(ys.min()) + (ys.max() - ys.min()) * 0.12)   # the scruff, near the top
    n = args.drawings
    frames = [hub.rotate(2.5 * math.sin(2 * math.pi * i / n), resample=Image.BICUBIC, center=pivot) for i in range(n)]
    write_clip(frames, form, args.as_clip or "hang_loop", out, [args.ms_breath] * n)
    return f"art/{form['id']}/clips/{args.as_clip or 'hang_loop'}.png"


def breath_mode(args, form, out):
    ref = np.asarray(Image.open(hub_image(out, args.hub)).convert("RGBA")).astype(np.float32) / 255.0
    pm = np.dstack([ref[..., :3] * ref[..., 3:4], ref[..., 3:4]])
    h, w = pm.shape[:2]
    ground = form["pivot"][1] * SCALE
    H = form["body_height"] * SCALE
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    height = ground - yy                                   # px above the ground
    h1, h2 = 0.2 * H, 0.6 * H                              # leg tops -> shoulders: the part that stretches
    t = np.clip((height - h1) / (h2 - h1), 0, 1)
    ramp = t * t * (3 - 2 * t)                             # 0 on the legs, 1 from the shoulders up (head rides along)
    frames = []
    n = args.drawings
    for i in range(n):
        lift = args.amount * H * (1 - math.cos(2 * math.pi * i / n)) / 2
        sy = yy + lift * ramp                              # sample lower: the body above the legs rises by `lift`
        y0 = np.clip(np.floor(sy).astype(int), 0, h - 1)
        y1 = np.clip(y0 + 1, 0, h - 1)
        fy = (sy - np.floor(sy))[..., None]
        xi = xx.astype(int)
        img = pm[y0, xi] * (1 - fy) + pm[y1, xi] * fy
        alpha = img[..., 3:4]
        rgb = np.where(alpha > 0, img[..., :3] / np.maximum(alpha, 1e-6), 0)
        frames.append(Image.fromarray((np.dstack([rgb, alpha]) * 255).round().clip(0, 255).astype(np.uint8), "RGBA"))
    clip = args.as_clip or "idle_breath"
    write_clip(frames, form, clip, out, [args.ms_breath] * n)
    return f"art/{form['id']}/clips/{clip}.png"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sheet", nargs="?")
    ap.add_argument("species", nargs="?")
    ap.add_argument("form", nargs="?")
    ap.add_argument("clip", nargs="?")
    ap.add_argument("--grid", default="2x2")
    ap.add_argument("--ms", default="100", help="one duration for every drawing, or a comma list")
    ap.add_argument("--scale", choices=["first", "median"], default="median")
    ap.add_argument("--anchor", choices=["front", "contact", "centroid", "sheet"], default="contact")
    ap.add_argument("--first-hub", default="stand", help="the approved pose cell 1 shows (scale and toes): stand, sit, lie, hang, ready")
    ap.add_argument("--order", help="cell numbers in play order, e.g. 1,2,3,4,3,2")
    ap.add_argument("--breath", action="store_true")
    ap.add_argument("--reverse", help="with --as: play this existing clip backwards")
    ap.add_argument("--sway", action="store_true")
    ap.add_argument("--hub", default="stand", help="--breath: the hub drawing to breathe (stand, sit, lie, ready)")
    ap.add_argument("--as", dest="as_clip", help="the clip id written (--breath, --reverse, --sway)")
    ap.add_argument("--drawings", type=int, default=12)
    ap.add_argument("--ms-breath", type=int, default=200)
    ap.add_argument("--amount", type=float, default=0.015)
    args = ap.parse_args()
    derived = args.breath or args.sway or args.reverse
    if derived:   # positional: species form
        args.species, args.form = args.sheet, args.species
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next((f for f in sp["forms"] if f["id"] == args.form), None)
    if not form:
        sys.exit(f"no form {args.form}")
    out = sp_path.parent / "art" / form["id"]
    if args.breath:
        rel = breath_mode(args, form, out)
        clip = args.as_clip or "idle_breath"
    elif args.sway:
        rel = sway_mode(args, form, out)
        clip = args.as_clip or "hang_loop"
    elif args.reverse:
        if not args.as_clip:
            sys.exit("--reverse needs --as CLIP")
        rel = reverse_mode(args, form, out)
        clip = args.as_clip
    else:
        rel = sheet_mode(args, sp_path, form, out)
        clip = args.clip
    form["art"].setdefault("clips", {})[clip] = rel
    sp_path.write_text(json.dumps(sp, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="")


if __name__ == "__main__":
    main()
