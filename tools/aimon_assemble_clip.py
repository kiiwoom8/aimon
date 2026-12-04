"""Turn an approved ChatGPT / Gemini sprite sheet into a form's clip (docs/ANIMATION.md 8).

  python tools/aimon_assemble_clip.py <sheet.png> <species.json> <form> <clip> --grid 4x2 --ms 100
        [--scale ruler|first|median|area|last] [--anchor front|contact|centroid|sheet|gait|top] [--order 1,2,3...]
        [--hub-ends]
  python tools/aimon_assemble_clip.py --breath <species.json> <form> [--hub stand|sit|lie|ready] [--as CLIP]
        [--drawings 12 --ms-breath 200 --amount 0.015]
  python tools/aimon_assemble_clip.py --reverse SRC <species.json> <form> --as CLIP --ms 100,83,...   (or --ms same)
  python tools/aimon_assemble_clip.py --sway <species.json> <form> [--as hang_loop --drawings 10 --ms-breath 120]
  python tools/aimon_assemble_clip.py --refine CLIP <species.json> <form> [--max-step 0.045]

Refine: where the body moves more than max-step x body_height between two drawings (or one step is 2.5x the clip's
median), RIFE 4.6 (rife-ncnn-vulkan, $RIFE or %LOCALAPPDATA%/rife-ncnn-vulkan) draws in-betweens, sharing the earlier
drawing's time so the clip keeps its length. The checker's ghost test still rejects a doubled in-between.

Sheet mode: splits the sheet into its grid cells (gutters found from the alpha profile), scales every drawing by one
factor (`first`: the first cell is the form's stand, scaled to body_height; `median`: the cells' median height is
body_height), stands each on the ground line and holds it in place by `anchor` (`front`: the front toes stay where
the stand's are, for planted clips; `contact`: the feet's middle on the pivot; `centroid`: the body's centre fixed,
for walks in place), and writes
  art/<form>/clips/<clip>.png      APNG at 1x (the checker reads this one)
  art/<form>/clips/<clip>@4x.png   APNG at 4x (HiDPI)
and keeps the sheet unchanged as art/<form>/source/<clip>-sheet.png. Then run the checker on the clip.
--hub-ends: the clip starts and ends on the drawings of the hubs the clip standard names for it (a hub's approved
drawing, a cycle's first drawing, the last mirrored for turn), the drawings tools/aimon_head_scale.py place would
swap in; the image tool's copies of them stay next to them (Dambi 2026-12-04: two tries each at happy, stretch and
victory drew the stand's horn loops 5-9 % lower, a jump at every seam; the ends of look_around, turn, sit_down, yawn
and lie_down differed too much from the hubs for place to swap them, a 6-8 % pop in shape at every clip change). The drawn cells are eased in size from the first
copy's outline on the first hub to the last copy's on the last hub (what tools/aimon_head_scale.py fit does to a
clip's ends), each hub takes half its copy's time, and --refine bridges hub and copy.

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
    return {"h": bottom - top + 1, "top": top, "bottom": bottom, "front": bx.min(), "contact": float(np.median(bx)),
            "cx": float(xs.mean()), "cy": float(ys.mean()), "area": len(xs)}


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
    if args.first_hub in ("walk", "run"):   # a cycle: its drawings are the reference
        first_drawings = load_apng(out / f"clips/{args.first_hub}@4x.png")
    else:
        first_drawings = [Image.open(hub_image(out, args.first_hub)).convert("RGBA")]
    first_hub = first_drawings[0]
    if args.last_hub in ("walk", "run"):
        last_hub = load_apng(out / f"clips/{args.last_hub}@4x.png")[0]
    else:
        last_hub = Image.open(hub_image(out, args.last_hub)).convert("RGBA") if args.last_hub else None
    first = features(first_hub)
    last = features(last_hub) if last_hub is not None else None
    if args.scale == "first":
        k = first["h"] / feats[0]["h"]
    elif args.scale == "ruler":
        # Cell 1 of a ruler sheet (tools/aimon_sheet_canvas.py) is the approved first hub, redrawn by the image
        # tool: the same pose, so the outlines compare exactly. The whole sheet takes that one factor; afterwards
        # tools/aimon_head_scale.py fit puts both ends exactly on their hubs.
        k = math.sqrt(np.median([features(f)["area"] for f in first_drawings]) / feats[0]["area"])
    elif args.scale == "area":
        # Crouching or extending the legs changes height. Match the approved
        # state by silhouette area and give every source cell the same scale.
        target_area = np.median([features(f)["area"] for f in first_drawings])
        k = math.sqrt(target_area / np.median([f["area"] for f in feats]))
    elif args.scale == "last":
        if not last:
            sys.exit("--scale last needs --last-hub")
        k = last["h"] / feats[-1]["h"]
    else:
        k = form["body_height"] * SCALE / float(np.median([f["h"] for f in feats]))
    stand = first
    ground = {}
    for _, box, row in placed:   # each sheet row's ground line: its lowest drawing stands on it
        ground[row] = max(ground.get(row, 0), box[3])
    cw, ch = form["canvas"][0] * SCALE, form["canvas"][1] * SCALE
    px, py = form["pivot"][0] * SCALE, form["pivot"][1] * SCALE
    drawings = []
    box0 = placed[0][1]
    margin = 4 * SCALE
    for i, ((c, box, row), f) in enumerate(zip(placed, feats)):
        if args.anchor == "top" and last is not None:
            # Lift and landing meet their loops exactly at the shared hub drawings.
            if i == 0:
                drawings.append((first_hub, 0, 0))
                continue
            if i == len(placed) - 1:
                drawings.append((last_hub, 0, 0))
                continue
        scale = k
        if args.anchor == "top":
            t = i / max(1, len(placed) - 1)
            if last is not None:
                area = first["area"] + (last["area"] - first["area"]) * t
                scale = math.sqrt(area / f["area"])
            scale = min(scale, (cw - 2 * margin) / c.width, (ch - 2 * margin) / c.height)
        s = c.resize((max(1, round(c.width * scale)), max(1, round(c.height * scale))), Image.LANCZOS)
        if args.anchor == "top":
            # Place the full drawing before compositing so the tail and feet stay inside the canvas.
            end = last if last is not None else first
            travel = t + t * (1 - t) / 2
            x = first["cx"] + (end["cx"] - first["cx"]) * travel - f["cx"] * scale
            y = (first["cy"] + (end["cy"] - first["cy"]) * travel - f["cy"] * scale
                 if last is not None else first["top"] - f["top"] * scale)
            x = min(max(margin, x), cw - margin - s.width)
            y = min(max(margin, y), ch - margin - s.height)
        elif args.anchor in ("sheet", "gait"):
            # where the drawing is in its cell: hops stay in the air, lunges travel; cell 1's front toes on the hub's
            if args.anchor == "gait":
                x = stand["cx"] - f["cx"] * k   # in-place run, retaining the sheet's vertical motion
            else:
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
        drawings.append((s, round(x), round(y)))
    dx, dy = 0, 0
    if args.anchor in ("sheet", "centroid", "gait"):
        # Fit using the uncut sprites. Shifting already-composited cells
        # can hide the seam left by a tail or ear cut off at the canvas edge.
        left = min(x for _, x, _ in drawings)
        right = max(x + s.width for s, x, _ in drawings)
        top = min(y for _, _, y in drawings)
        bottom = max(y + s.height for s, _, y in drawings)
        dx = margin - left if left < margin else min(0, cw - margin - right)
        dy = margin - top if top < margin else min(0, ch - margin - bottom)
        if right - left > cw - 2 * margin or bottom - top > ch - 2 * margin:
            sys.exit(f"the clip is {(right - left) / SCALE:.1f}x{(bottom - top) / SCALE:.1f} px and does not fit the cell at this scale")
        if dx or dy:
            print(f"shifted the clip {dx // SCALE:+d},{dy // SCALE:+d} px to keep it inside the cell")
    frames = []
    for drawing, x, y in drawings:
        canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        canvas.alpha_composite(drawing, (x + dx, y + dy))
        frames.append(canvas)
    ms = [int(v) for v in args.ms.split(",")] if "," in args.ms else [int(args.ms)] * len(frames)
    if len(ms) != len(frames):
        sys.exit(f"{len(ms)} durations for {len(frames)} drawings")
    if args.hub_ends:
        frames, ms = hub_ends(frames, ms, *end_drawings(args.clip, out), (px, py))
        if dx or dy:
            print("warning: the drawn cells were shifted to fit the canvas; the hub drawings were not")
    (out / "source").mkdir(exist_ok=True)
    keep = out / "source" / f"{args.clip}-sheet.png"
    if Path(args.sheet).resolve() != keep.resolve():
        shutil.copyfile(args.sheet, keep)
    write_clip(frames, form, args.clip, out, ms)
    return f"art/{form['id']}/clips/{args.clip}.png"


def end_drawings(clip, out):
    """--hub-ends: the drawings a clip must start and end on, by the clip standard's hubs (as aimon_head_scale.py place
    lays them): a hub's approved drawing, a cycle's first drawing (walk, run), the last mirrored for a turn."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from aimon_anim_check import load_standard
    from aimon_head_scale import ends
    spec = load_standard()[1][clip]
    drawings = []
    for hub in ends(spec):
        if hub in ("walk", "run"):
            drawings.append(load_apng(out / f"clips/{hub}@4x.png")[0].convert("RGBA"))
        else:
            drawings.append(Image.open(hub_image(out, hub)).convert("RGBA"))
    if spec.get("mirror_end"):
        drawings[1] = drawings[1].transpose(Image.FLIP_LEFT_RIGHT)
    return drawings


def hub_ends(frames, ms, first_hub, last_hub, pivot):
    """--hub-ends: the drawn cells eased in size onto the hubs' outlines, then the hub drawings themselves at the ends.
    first_hub / last_hub: canvas-size approved drawings (None: that end keeps the drawn cell)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from aimon_anim_check import measure
    from aimon_head_scale import ease, rescale, shifted, size
    cells = [np.asarray(f) for f in frames]
    k0 = size(np.asarray(first_hub)) / size(cells[0]) if first_hub is not None else 1.0
    k1 = size(np.asarray(last_hub)) / size(cells[-1]) if last_hub is not None else k0
    n = len(cells)
    lost = 0
    sized = []
    for i, c in enumerate(cells):
        img, gone = rescale(c, k0 + (k1 - k0) * ease(i / max(1, n - 1)), pivot)
        sized.append(img)
        lost += gone
    # and sideways onto the hubs' front hooves, the toes the checker keeps planted: the cut lays the cells by the
    # first hub's front, so Dambi's sit_down ended 5 px off the sit hub's and yawn sat 3 px off the sit hub's
    front = lambda rgba: measure(rgba)["front"][0]
    d0 = front(np.asarray(first_hub)) - front(sized[0]) if first_hub is not None else 0.0
    d1 = front(np.asarray(last_hub)) - front(sized[-1]) if last_hub is not None else d0
    out = []
    for i, img in enumerate(sized):
        img, gone = shifted(img, d0 + (d1 - d0) * ease(i / max(1, n - 1)))
        out.append(Image.fromarray(img, "RGBA"))
        lost += bool(gone)
    print(f"hub ends: cells eased {k0 - 1:+.1%} -> {k1 - 1:+.1%} in size, {d0 / SCALE:+.1f} -> {d1 / SCALE:+.1f} px "
          f"sideways" + (f"; {lost} drawings touch the canvas edge" if lost else ""))
    ms = list(ms)
    if first_hub is not None:
        half = max(17, ms[0] // 2)
        out, ms = [first_hub.copy()] + out, [half, ms[0] - half] + ms[1:]
    if last_hub is not None:
        half = max(17, ms[-1] // 2)
        out, ms = out + [last_hub.copy()], ms[:-1] + [ms[-1] - half, half]
    return out, ms


def load_apng_timed(path):
    im = Image.open(path)
    frames, ms = [], []
    for i in range(getattr(im, "n_frames", 1)):
        im.seek(i)
        frames.append(im.convert("RGBA").copy())
        ms.append(int(im.info.get("duration", 100) or 100))
    return frames, ms


def rife_paths():
    import glob
    import os
    root = os.environ.get("RIFE") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "rife-ncnn-vulkan")
    exes = glob.glob(os.path.join(root, "**", "rife-ncnn-vulkan.exe"), recursive=True) or         glob.glob(os.path.join(root, "**", "rife-ncnn-vulkan"), recursive=True)
    if not exes:
        sys.exit("RIFE (rife-ncnn-vulkan) not found: set RIFE to its folder")
    model = os.path.join(os.path.dirname(exes[0]), "rife-v4.6")
    return exes[0], model


def rife_between(a, b, t, work, exe, model):
    """The in-between at time t (0..1) of two RGBA drawings, alpha recovered from a black and a white run."""
    import subprocess
    out = {}
    for bg in (0, 255):
        paths = []
        for name, im in (("a", a), ("b", b)):
            arr = np.asarray(im).astype(np.float32)
            al = arr[..., 3:4] / 255.0
            rgb = arr[..., :3] * al + bg * (1 - al)
            path = work / f"{name}{bg}.png"
            Image.fromarray(rgb.round().clip(0, 255).astype(np.uint8), "RGB").save(path)
            paths.append(path)
        o = work / f"o{bg}.png"
        subprocess.run([exe, "-0", str(paths[0]), "-1", str(paths[1]), "-o", str(o), "-s", f"{t:.4f}", "-m", model],
                       check=True, capture_output=True)
        out[bg] = np.asarray(Image.open(o).convert("RGB")).astype(np.float32)
    alpha = 255 - np.median(out[255] - out[0], axis=2)
    alpha = np.where(alpha < 12, 0, np.where(alpha > 247, 255, np.clip(alpha, 0, 255)))
    rgb = np.where(alpha[..., None] > 0, out[0] * 255 / np.maximum(alpha[..., None], 1), 0)
    return Image.fromarray(np.dstack([rgb, alpha]).round().clip(0, 255).astype(np.uint8), "RGBA")


def ghost_of(im, size):
    """The checker's ghost measure at 1x (where it is judged; at 4x a double reads ~25 % lower)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from aimon_anim_check import measure
    m = measure(np.asarray(premultiplied_resize(im, size)))
    return m["ghost"] if m else 1.0


def refine_mode(args, form, out):
    import tempfile
    frames, ms = load_apng_timed(out / "clips" / f"{args.refine}@4x.png")
    H = form["body_height"] * SCALE
    feats = [features(f) for f in frames]
    steps = [math.hypot(b["cx"] - a["cx"], 0) for a, b in zip(feats, feats[1:])]
    cy = []
    for f in frames:
        al = np.asarray(f)[..., 3] >= SOLID
        ys, xs = np.nonzero(al)
        cy.append((xs.mean(), ys.mean()))
    steps = [math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(cy, cy[1:])]
    med = float(np.median(steps)) if steps else 0
    exe, model = rife_paths()
    new_f, new_ms, added = [frames[0]], [], 0
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for i, step in enumerate(steps):
            need = max(math.ceil(step / (args.max_step * H)) - 1, 1 if med and step > 2.5 * med else 0)
            need = min(need, 3)
            share = max(17, round(ms[i] / (need + 1)))
            new_ms.append(share)
            mids = [rife_between(frames[i], frames[i + 1], k / (need + 1), work, exe, model) for k in range(1, need + 1)]
            kept = [m for m in mids if ghost_of(m, tuple(form["canvas"])) <= 0.06]   # a double is worse than a bigger step
            share = max(17, round(ms[i] / (len(kept) + 1)))   # one 60 Hz refresh: the clip keeps its length
            new_ms[-1] = share
            for m in kept:
                new_f.append(m)
                new_ms.append(share)
                added += 1
            new_f.append(frames[i + 1])
        new_ms.append(ms[-1])
        if args.seam and len(frames) > 2:
            # a cycle plays its last drawing into its first: that gap gets in-betweens like any other step,
            # appended after the last drawing so the cycle still starts on its first (the hub of a gait)
            a, b = cy[-1], cy[0]
            step = math.hypot(b[0] - a[0], b[1] - a[1])
            need = min(max(math.ceil(step / (args.max_step * H)) - 1, 1), 3)   # asked for: at least one
            mids = [rife_between(frames[-1], frames[0], k / (need + 1), work, exe, model) for k in range(1, need + 1)]
            kept = [m for m in mids if ghost_of(m, tuple(form["canvas"])) <= 0.06]
            if kept:
                share = max(17, round(ms[-1] / (len(kept) + 1)))
                new_ms[-1] = share
                new_f.extend(kept)
                new_ms.extend([share] * len(kept))
                added += len(kept)
    print(f"{args.refine}: {added} in-between(s) added by RIFE")
    write_clip(new_f, form, args.refine, out, new_ms)
    return f"art/{form['id']}/clips/{args.refine}.png"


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
    """A clip played backwards (stand_up from sit_down): the same approved drawings, its own timing
    (--ms same: the source's durations reversed, which stay right when RIFE in-betweens change the drawing count)."""
    frames, src_ms = load_apng_timed(out / "clips" / f"{args.reverse}@4x.png")
    frames = frames[::-1]
    ms = (src_ms[::-1] if args.ms == "same" else
          [int(v) for v in args.ms.split(",")] if "," in args.ms else [int(args.ms)] * len(frames))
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
    angles = [2.5 * math.sin(2 * math.pi * i / n) for i in range(n)]
    frames = [hub if abs(angle) < 1e-9 else hub.rotate(angle, resample=Image.BICUBIC, center=pivot)
              for angle in angles]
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
    ap.add_argument("--scale", choices=["first", "median", "area", "last", "ruler"], default="median")
    ap.add_argument("--last-hub", help="the approved pose the last cell shows (--scale last, --anchor top)")
    ap.add_argument("--anchor", choices=["front", "contact", "centroid", "sheet", "gait", "top"], default="contact")
    ap.add_argument("--first-hub", default="stand", help="scale and contact reference: stand, sit, lie, hang, ready, walk")
    ap.add_argument("--order", help="cell numbers in play order, e.g. 1,2,3,4,3,2")
    ap.add_argument("--hub-ends", action="store_true",
                    help="sheet mode: start and end on the drawings of the clip's hubs (clips.json), the drawn copies eased onto them")
    ap.add_argument("--breath", action="store_true")
    ap.add_argument("--reverse", help="with --as: play this existing clip backwards")
    ap.add_argument("--sway", action="store_true")
    ap.add_argument("--refine", help="add RIFE in-betweens where this existing clip jumps")
    ap.add_argument("--max-step", type=float, default=0.045, help="--refine: largest body move per drawing (x body_height)")
    ap.add_argument("--seam", action="store_true",
                    help="--refine on a cycle (walk, run): also bridge the last drawing back to the first")
    ap.add_argument("--hub", default="stand", help="--breath: the hub drawing to breathe (stand, sit, lie, ready)")
    ap.add_argument("--as", dest="as_clip", help="the clip id written (--breath, --reverse, --sway)")
    ap.add_argument("--drawings", type=int, default=12)
    ap.add_argument("--ms-breath", type=int, default=200)
    ap.add_argument("--amount", type=float, default=0.015)
    args = ap.parse_args()
    derived = args.breath or args.sway or args.reverse or args.refine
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
    elif args.refine:
        rel = refine_mode(args, form, out)
        clip = args.refine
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
