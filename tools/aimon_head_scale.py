"""Hold every drawing of a form at one character size, measured on the head (docs/ANIMATION.md 2, 4.10).

  python tools/aimon_head_scale.py fit   assets/species/<line>/species.json <form>   # rescale the art in place
  python tools/aimon_head_scale.py check assets/species/<line>/species.json <form>   # report only, exit 1 on drift
  python tools/aimon_head_scale.py ruler assets/species/<line>/species.json <form>   # new form: find its eye colour
  python tools/aimon_head_scale.py place assets/species/<line>/species.json <form>   # after fit: lay every seam
  python tools/aimon_head_scale.py seams assets/species/<line>/species.json <form>   # report only, exit 1 if off

Why the head: every clip is a separate image generation, and the image tools do not keep pixel scale between
generations. Body area and height change with the pose (sitting is compact, sleeping curls, running stretches), so
fitting them "corrects" the wrong thing. Viewers judge size by the head, and the eye is its most rigid, best
defined part. The ruler is the height of the larger (near) eye, found by its iris colour (form `head_ruler`).
Head turns narrow an eye but keep its height; squints, blinks and looking up only lower it.

Scale factors are measured where they are exact:
  - the standing reference is the truth (eye height E);
  - hub drawings with open, neutral eyes (stand, sit, hang, the walk cycle) are fitted to E by eye;
  - hubs without neutral eyes (lie, always: closed; ready: a battle squint; `head_ruler.expression_hubs`) are fitted by
    silhouette to the matching end drawing of a neighbouring clip whose other end is measured by eye
    (silhouette is only compared between drawings of the same pose, where it is valid);
  - each clip gets a factor at each end: by eye where that end is a neutral hub and its end drawing shows the eyes
    (loops: the median over all drawings), otherwise by silhouette against the fitted hub drawing. Drawings in
    between ease (smoothstep) from the first factor to the last, so both ends meet their hubs exactly and a sheet
    that drifted in size from one end to the other is straightened too. Evolve and egg clips take one factor.
Every drawing is rescaled about the ground pivot (premultiplied Lanczos), at 4x, and the 1x files are rewritten
from it. Nothing is written if any rescaled drawing would leave the canvas margin.
"""

import argparse
import json
import math
import re
import sys
from collections import deque
from pathlib import Path

import numpy as np
from PIL import Image

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))

SCALE = 4
SOLID = 100
EYE_ALPHA = 200
UNCHANGED = 0.004           # factors closer to 1 than this are not resampled (idempotent re-runs)
AIRBORNE_HUBS = ("hang",)    # held poses: not on the ground pivot
CYCLE_HUBS = ("walk", "run")  # gaits: they travel, so they may grow about their own middle to stay on the canvas
DEFAULT_RULER = {"hue": [18, 37], "sat": 0.55, "val": 0.25, "min_fraction": 0.001, "expression_hubs": ["ready"]}


def ruler_of(form):
    if "head_ruler" not in form:
        raise SystemExit(f"form {form['id']} has no head_ruler (eye colour for the size ruler, docs/ANIMATION.md 2)")
    return {**DEFAULT_RULER, **form["head_ruler"]}


def hue_of(rgba):
    rgb = rgba[..., :3].astype(np.float32)
    mx, mn = rgb.max(axis=2), rgb.min(axis=2)
    span = np.maximum(mx - mn, 1e-6)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    return np.where(mx == r, (g - b) / span % 6, np.where(mx == g, (b - r) / span + 2, (r - g) / span + 4)) * 60


def eye_mask(rgba, ruler):
    rgb = rgba[..., :3].astype(np.float32)
    mx, mn = rgb.max(axis=2), rgb.min(axis=2)
    hue = hue_of(rgba)
    sat = np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-6), 0)
    lo, hi = ruler["hue"]
    return (rgba[..., 3] >= EYE_ALPHA) & (hue >= lo) & (hue <= hi) & (sat >= ruler["sat"]) & (mx / 255 >= ruler["val"])


def is_dropped_hue(rgba, ys, xs, ruler):
    """A region whose median hue lies in head_ruler `drop_hue` [lo, hi] is not an eye. Porong's irises are rainbow
    gradients, so her band takes every hue; the blossom on her ear (a yellow heart, green leaves) then forms a region
    as large as an eye and was measured as one in her hanging pose (58 px against her eye's 50). Her irises are mostly
    purple and blue, the blossom yellow-green."""
    drop = ruler.get("drop_hue")
    if not drop:
        return False
    h = float(np.median(hue_of(rgba[np.asarray(ys), np.asarray(xs)][None])))
    return drop[0] <= h <= drop[1]


def blobs(mask, min_px):
    """Connected 8-neighbour regions of a sparse mask -> [(height, width, pixels)], largest first."""
    return [(h, w, len(ys)) for h, w, ys, xs in blob_pixels(mask, min_px)]


def blob_pixels(mask, min_px):
    """Connected 8-neighbour regions of a sparse mask -> [(height, width, ys, xs)], largest first."""
    pts = set(zip(*np.nonzero(mask)))
    found = []
    while pts:
        seed = pts.pop()
        queue, ys, xs = deque([seed]), [], []
        while queue:
            y, x = queue.popleft()
            ys.append(y)
            xs.append(x)
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    p = (y + dy, x + dx)
                    if p in pts:
                        pts.remove(p)
                        queue.append(p)
        if len(ys) >= min_px:
            found.append((max(ys) - min(ys) + 1, max(xs) - min(xs) + 1, ys, xs))
    return sorted(found, key=lambda b: -len(b[2]))


def is_prop(bh, bw, shape, ruler):
    """A region in the iris colour that is a prop, not an eye (head_ruler `prop`): wider than `aspect` times its height
    and taller than `min_height` of the canvas. Nyamo's courier satchel is the iris's amber-brown and was measured as
    her eye (171 px against 148 in the render); her eyes are taller than wide, and a squint is short."""
    prop = ruler.get("prop")
    return bool(prop) and bw > prop["aspect"] * bh and bh >= prop["min_height"] * shape[0]


def eye_regions(rgba, ruler):
    """The eye mask's regions without the props, largest first: [(height, width, ys, xs)]."""
    h, w = rgba.shape[:2]
    found = blob_pixels(eye_mask(rgba, ruler), max(8, ruler["min_fraction"] * h * w))
    return [b for b in found if not is_prop(b[0], b[1], (h, w), ruler) and not is_dropped_hue(rgba, b[2], b[3], ruler)]


def eye_mask_no_props(rgba, ruler):
    """eye_mask with the props' and dropped-hue regions cleared (the same mask when the ruler names neither)."""
    m = eye_mask(rgba, ruler)
    if ruler.get("prop") or ruler.get("drop_hue"):
        h, w = m.shape
        for bh, bw, ys, xs in blob_pixels(m, max(8, ruler["min_fraction"] * h * w)):
            if is_prop(bh, bw, (h, w), ruler) or is_dropped_hue(rgba, ys, xs, ruler):
                m[ys, xs] = False
    return m


def eye_height(rgba, ruler):
    """Height of the larger eye in pixels, or None when no open eye is visible."""
    found = eye_regions(rgba, ruler)
    return float(found[0][0]) if found else None


def size(rgba):
    """Silhouette size as a length (square root of the solid area); only compared between drawings of one pose."""
    return math.sqrt(np.count_nonzero(rgba[..., 3] >= SOLID))


def ease(t):
    return t * t * (3 - 2 * t)


def read_frames(path):
    with Image.open(path) as im:
        frames, ms = [], []
        for i in range(getattr(im, "n_frames", 1)):
            im.seek(i)
            frames.append(np.asarray(im.convert("RGBA")).copy())
            ms.append(int(im.info.get("duration", 100) or 100))
    return frames, ms


def fit_limit(drawings, center, shape, margin):
    """The largest factor about center that keeps every solid pixel of the drawings inside the margin."""
    h, w = shape
    limit = math.inf
    for d in drawings:
        ys, xs = np.nonzero(d[..., 3] >= SOLID)
        for lo, hi, c, n in ((xs.min(), xs.max() + 1, center[0], w), (ys.min(), ys.max() + 1, center[1], h)):
            if lo < c - 0.5:
                limit = min(limit, (c - margin) / (c - lo))
            if hi > c + 0.5:
                limit = min(limit, (n - margin - c) / (hi - c))
    return limit


def as_list(drawing):
    return drawing if isinstance(drawing, list) else [drawing]


def plan(hubs, clips, specs, ruler, pivot, margin, grow=1.0, pin=()):
    """The scale factors that put every drawing at the reference's head size.

    hubs:  {hub: RGBA drawing}, must contain "stand" (the truth); "walk" is the list of walk drawings
    clips: {clip id: [RGBA drawings]}; pivot (x, y) and margin in the drawings' pixels
    pin:   hubs kept exactly as drawn (not rescaled); their clips are scaled onto them instead. Use it for a hub
           whose drawing is the true size but whose clips were drawn at another generation's scale (a hub sheet and a
           separate clip sheet disagree), so the clip is corrected rather than the hub.
    -> ({hub: (wanted factor, factor, centre)}, {clip: (k first, k last, centre first, centre last, how)}, [warnings])
    """
    warns = []
    target = eye_height(hubs["stand"], ruler)
    if not target:
        raise SystemExit("the standing reference shows no eye in the head_ruler colour: fix head_ruler")
    target *= grow                       # --body-height: the whole form at a new size, in the same single resample
    # lie always has closed eyes: whatever matches the iris colour there is something else (Dambi's hooves)
    expression = set(ruler["expression_hubs"]) | {"lie"}
    shape = hubs["stand"].shape[:2]

    def eye_loop(drawings):
        vals = [v for v in (eye_height(d, ruler) for d in drawings) if v]
        return float(np.median(vals)) if vals else None

    hub_fit, hub_size = {"stand": (grow, grow, pivot)}, {"stand": size(hubs["stand"]) * grow}

    def settle(hub, wanted):
        """Grounded hubs scale about the ground pivot. A held pose (hang) may not fit the canvas at full size:
        it scales about its own middle and as large as the canvas allows; the shortfall is reported."""
        drawings = as_list(hubs[hub])
        centre, k = pivot, wanted
        if wanted > fit_limit(drawings, pivot, shape, margin) and hub in AIRBORNE_HUBS:
            ys = np.concatenate([np.nonzero(d[..., 3] >= SOLID)[0] for d in drawings])
            centre = (pivot[0], (ys.min() + ys.max() + 1) / 2)
            k = min(wanted, fit_limit(drawings, centre, shape, margin))
            if k < wanted:
                warns.append(f"hub {hub}: needs {wanted - 1:+.1%} but the canvas allows {k - 1:+.1%} "
                             f"({wanted / k - 1:.1%} short)")
        elif wanted > fit_limit(drawings, pivot, shape, margin) and hub in CYCLE_HUBS:
            # A gait travels (the window moves), so it has no planted foot on the pivot: it may grow about its own
            # horizontal middle, still on the ground line, and `place` lays its seams afterwards. Cogi's stand is
            # off-centre (his head and far ear 3 px from the left edge, the wheels on the pivot), and his walk, grown
            # 4 % about the pivot, left the canvas (2026-12-04).
            xs = np.concatenate([np.nonzero(d[..., 3] >= SOLID)[1] for d in drawings])
            centre = ((xs.min() + xs.max() + 1) / 2, pivot[1])
            k = min(wanted, fit_limit(drawings, centre, shape, margin))
            if k < wanted:
                warns.append(f"hub {hub}: needs {wanted - 1:+.1%} but the canvas allows {k - 1:+.1%} "
                             f"({wanted / k - 1:.1%} short)")
        hub_fit[hub] = (wanted, k, centre)
        # a cycle hub (walk, run) is joined at its first drawing: bridges start or end on exactly that drawing
        hub_size[hub] = size(drawings[0]) * k

    for hub in hubs:
        if hub == "stand" or hub in expression or hub in pin:
            continue
        eye = eye_loop(as_list(hubs[hub]))
        if eye:
            settle(hub, target / eye)
        elif hub == "walk":
            raise SystemExit("the walk cycle shows no eye in the head_ruler colour: fix head_ruler")

    def outline_k(hub, drawing):
        return hub_size[hub] / size(drawing) if hub in hub_size else None

    # hubs without neutral eyes (lie, ready): through clips that join them to a hub already fitted. Each such clip
    # is one generation at one scale, so its far end gets the factor its fitted end needs.
    for _ in range(len(hubs)):
        for hub in hubs:
            if hub in hub_fit or hub in pin:
                continue
            own = float(np.median([size(d) for d in as_list(hubs[hub])]))
            votes = []
            for cid, d in clips.items():
                spec = specs[cid]
                if spec["category"] in ("evolve", "egg") or spec["loop"]:
                    continue
                if spec["to"] == hub and spec["from"] != hub and (k := outline_k(spec["from"], d[0])):
                    votes.append(size(d[-1]) * k / own)
                if spec["from"] == hub and spec["to"] != hub and (k := outline_k(spec["to"], d[-1])):
                    votes.append(size(d[0]) * k / own)
            if votes:
                settle(hub, float(np.median(votes)))
    for hub in hubs:
        if hub not in hub_fit:
            settle(hub, 1.0)
            warns.append(f"hub {hub}: no clip joins it to a fitted hub; left at its size")
    for hub in pin:
        if hub in hubs and hub not in hub_fit:
            # kept exactly as drawn: its own clips are rescaled to it, not the other way round
            drawings = as_list(hubs[hub])
            hub_fit[hub] = (1.0, 1.0, pivot)
            hub_size[hub] = size(drawings[0])
            warns.append(f"hub {hub}: pinned at its drawn size; its clips are scaled onto it")

    def centre(hub):
        return hub_fit[hub][2] if hub in hub_fit else pivot

    clip_fit = {}
    for cid, drawings in clips.items():
        spec = specs[cid]
        c0, c1 = centre(spec["from"]), centre(spec["to"])
        if spec["category"] in ("evolve", "egg"):
            # growth clips change size on purpose (a glow, an egg): one factor from the end that shows the form
            eye = eye_height(drawings[0], ruler) or eye_height(drawings[-1], ruler)
            k = target / eye if eye and spec["from"] not in expression else 1.0
            clip_fit[cid] = (k, k, pivot, pivot, "one factor (growth clip)")
            continue
        if spec["loop"]:
            if cid in hub_fit and isinstance(hubs.get(cid), list):
                k, how = hub_fit[cid][1], "eye"   # a cycle that is a hub of its own (walk, run)
            elif not spec.get("own_pose") and spec["from"] in hub_size:
                # the hub's own cycle (breathing, sway): the same pose, matched to the fitted hub by outline
                k, how = float(np.median([outline_k(spec["from"], d) for d in drawings])), "hub outline"
            else:
                # a cycle with a pose of its own (run is not walk): measured by eye like a hub
                eye = eye_loop(drawings)
                k, how = (target / eye, "eye") if eye else (1.0, "no eye: unchanged")
            clip_fit[cid] = (k, k, c0, c0, f"cycle by {how}")
            continue
        # a transition's ends are the hub poses: compare them with the fitted hub drawing by outline
        f_hub, t_hub = ends(spec)
        k0, k1 = outline_k(f_hub, drawings[0]), outline_k(t_hub, drawings[-1])
        k0, k1 = k0 or k1 or 1.0, k1 or k0 or 1.0
        clip_fit[cid] = (k0, k1, c0, c1, "ends by outline")
    return hub_fit, clip_fit, warns


def premultiplied(img):
    a = img.astype(np.float32) / 255.0
    return np.dstack([a[..., :3] * a[..., 3:4], a[..., 3:4]])


def unpremultiplied(pm):
    alpha = pm[..., 3:4]
    rgb = np.where(alpha > 0, pm[..., :3] / np.maximum(alpha, 1e-6), 0)
    return (np.dstack([rgb, alpha]) * 255).round().clip(0, 255).astype(np.uint8)


def rescale(rgba, k, pivot):
    """The drawing scaled by k about pivot (x, y) on the same canvas, placed to the sub-pixel (no rounding, so
    neighbouring drawings with nearly equal factors never shift against each other); premultiplied bicubic.
    -> (RGBA, solid pixels lost at the edge)"""
    if abs(k - 1) < UNCHANGED:
        return rgba, 0
    h, w = rgba.shape[:2]
    pm = premultiplied(rgba)
    inv = 1 / k
    coeffs = (inv, 0, pivot[0] * (1 - inv), 0, inv, pivot[1] * (1 - inv))
    big = [Image.fromarray(pm[..., c], "F") for c in range(4)]
    out = np.dstack([np.asarray(p.transform((w, h), Image.Transform.AFFINE, coeffs, Image.Resampling.BICUBIC))
                     for p in big])
    out = np.clip(out, 0, 1)
    ys, xs = np.nonzero(rgba[..., 3] >= SOLID)
    inside = (pivot[0] + (xs.min() - pivot[0]) * k >= 0 and pivot[0] + (xs.max() + 1 - pivot[0]) * k <= w and
              pivot[1] + (ys.min() - pivot[1]) * k >= 0 and pivot[1] + (ys.max() + 1 - pivot[1]) * k <= h)
    return unpremultiplied(out), 0 if inside else 1


def cycle_ids(clips, specs):
    """Cycles that are hubs of their own: the walk, and every looping clip with a pose of its own (run)."""
    return [c for c in clips if c in specs and specs[c]["loop"] and (c == "walk" or specs[c].get("own_pose"))]


def ends(spec):
    """The hubs a clip really starts and ends on: a bridge into or out of a cycle names it (run_start, run_stop)."""
    return spec.get("from_cycle", spec["from"]), spec.get("to_cycle", spec["to"])


def form_art(base, form):
    art = form["art"]
    hubs = {"stand": base / art["reference"].replace(".png", "@4x.png")}
    hubs.update({hub: base / rel.replace(".png", "@4x.png") for hub, rel in art.get("hubs", {}).items()})
    clips = {cid: base / rel.replace(".png", "@4x.png") for cid, rel in art.get("clips", {}).items()}
    return hubs, clips


def measure_form(sp_path, form_id, body_height=None, pin=None):
    from aimon_anim_check import load_standard
    sp_path = Path(sp_path)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == form_id)
    std, specs = load_standard()
    ruler = ruler_of(form)
    if pin is None:
        pin = tuple(ruler.get("pin", ()))   # hubs kept as drawn (the form's own clip sheet was drawn at another scale)
    hub_paths, clip_paths = form_art(sp_path.parent, form)
    hubs = {hub: np.asarray(Image.open(p).convert("RGBA")) for hub, p in hub_paths.items() if p.exists()}
    clips = {cid: read_frames(p) for cid, p in clip_paths.items() if p.exists() and cid in specs}
    for cid in cycle_ids(clips, specs):
        hubs[cid] = clips[cid][0]
    pivot = (form["pivot"][0] * SCALE, form["pivot"][1] * SCALE)
    margin = std["checks"]["edge_px"] * SCALE + 1   # the checker's edge rule, one 4x pixel inside
    grow = body_height / form["body_height"] if body_height else 1.0
    hub_fit, clip_fit, warns = plan(hubs, {c: f for c, (f, _) in clips.items()}, specs, ruler, pivot, margin, grow,
                                    pin=pin)
    return form, std, hubs, hub_paths, clips, clip_paths, hub_fit, clip_fit, warns


def residuals(hub_fit, clip_fit):
    """How far each hub and clip still is from the reference's head size, as (name, relative change).
    A hub held back by the canvas counts with the size it wanted."""
    out = [(f"hub {h}", abs(wanted - 1)) for h, (wanted, _, _) in hub_fit.items()
           if h != "stand" and h not in clip_fit]   # a cycle hub (walk, run) is reported as its clip
    out += [(c, max(abs(k0 - 1), abs(k1 - 1))) for c, (k0, k1, *_) in clip_fit.items()]
    return out


def head_failures(sp_path, form_id, limit):
    """For the checker: what still differs from the reference's head size by more than limit."""
    *_, hub_fit, clip_fit, warns = measure_form(sp_path, form_id)
    fails = [f"{name}: head size off by {d:.1%} (limit {limit:.0%}); run tools/aimon_head_scale.py fit"
             for name, d in residuals(hub_fit, clip_fit) if d > limit]
    return fails, warns


def write_png(rgba4, path, canvas):
    from aimon_assemble_clip import premultiplied_resize
    Image.fromarray(rgba4, "RGBA").save(path)
    premultiplied_resize(Image.fromarray(rgba4, "RGBA"), tuple(canvas)).save(path.with_name(path.name.replace("@4x", "")))


def write_apng(frames4, ms, path, canvas):
    from aimon_assemble_clip import premultiplied_resize, save_apng
    big = [Image.fromarray(f, "RGBA") for f in frames4]
    save_apng(big, ms, path)
    save_apng([premultiplied_resize(f, tuple(canvas)) for f in big], ms, path.with_name(path.name.replace("@4x", "")))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["fit", "check", "ruler", "place", "seams"])
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--body-height", type=int, help="fit: also resize the whole form to this body_height (1x px)")
    ap.add_argument("--only", nargs="+", help="fit: rewrite only these clips (after one was rebuilt from its sheet)")
    ap.add_argument("--pin", nargs="+", default=[], help="fit: keep these hubs exactly as drawn and scale their clips "
                    "onto them (a hub sheet and a clip sheet disagree on scale)")
    ap.add_argument("--force-ends", nargs="+", default=[], metavar="CLIP:first|last",
                    help="place: put the hub drawing at this end even if the art check then complains (run "
                    "aimon_align_front.py on the clip afterwards)")
    args = ap.parse_args()
    if args.mode == "ruler":
        return find_ruler(args.species, args.form)
    if args.mode in ("place", "seams"):
        return place_main(args)
    form, std, hubs, hub_paths, clips, clip_paths, hub_fit, clip_fit, warns = measure_form(
        args.species, args.form, args.body_height if args.mode == "fit" else None,
        pin=tuple(args.pin) if args.pin else None)
    limit = std["checks"]["head_scale_drift"]
    for w in warns:
        print(f"warning: {w}")
    for hub, (wanted, k, _) in hub_fit.items():
        if hub not in ("stand", "walk"):
            print(f"hub {hub:12} {k - 1:+6.1%}" + (f"  (wanted {wanted - 1:+.1%})" if abs(wanted - k) > 1e-6 else ""))
    for cid, (k0, k1, _, _, how) in clip_fit.items():
        print(f"{cid:16} {k0 - 1:+6.1%} -> {k1 - 1:+6.1%}  ({how})")
    if args.mode == "check":
        bad = [(n, d) for n, d in residuals(hub_fit, clip_fit) if d > limit]
        for n, d in bad:
            print(f"FAIL {n}: head size off by {d:.1%} (limit {limit:.0%})")
        print("OK: every drawing within the head-size limit" if not bad else f"{len(bad)} over the limit")
        return 1 if bad else 0
    margin = std["checks"]["edge_px"] * SCALE
    pending, problems = [], []
    for hub, (_, k, centre) in hub_fit.items():
        if hub not in hub_paths or abs(k - 1) < UNCHANGED or args.only:
            continue
        img, lost = rescale(hubs[hub], k, centre)
        pending.append(("png", hub_paths[hub], img, None))
        problems += [f"hub {hub}"] if lost or edge_hit(img, margin) else []
    for cid, (k0, k1, c0, c1, _) in clip_fit.items():
        if max(abs(k0 - 1), abs(k1 - 1)) < UNCHANGED or args.only and cid not in args.only:
            continue
        frames, ms = clips[cid]
        out = []
        for i, f in enumerate(frames):
            t = ease(i / max(1, len(frames) - 1))
            centre = (c0[0] + (c1[0] - c0[0]) * t, c0[1] + (c1[1] - c0[1]) * t)
            img, lost = rescale(f, k0 + (k1 - k0) * t, centre)
            if lost or edge_hit(img, margin):
                problems.append(f"{cid} drawing {i + 1}")
            out.append(img)
        pending.append(("apng", clip_paths[cid], out, ms))
    if problems:
        print("nothing written: at this size these drawings leave the canvas margin (redraw the pose more compact, "
              "or change the stage canvas): " + ", ".join(problems))
        return 1
    for kind, path, data, ms in pending:
        (write_png(data, path, form["canvas"]) if kind == "png" else write_apng(data, ms, path, form["canvas"]))
    if args.body_height and args.body_height != form["body_height"]:
        sp_path = Path(args.species)
        sp = json.loads(sp_path.read_text(encoding="utf-8"))
        next(f for f in sp["forms"] if f["id"] == args.form)["body_height"] = args.body_height
        sp_path.write_text(json.dumps(sp, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="")
        print(f"body_height {form['body_height']} -> {args.body_height}")
    print(f"rescaled {len(pending)} files; run check to confirm")
    return 0


def find_ruler(sp_path, form_id):
    """Saturated colour regions of the reference, by hue band: the eyes are the two upper regions of one hue with
    similar heights. Put that band in the form's head_ruler and check that the cheek or body markings are outside."""
    sp_path = Path(sp_path)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == form_id)
    ref = np.asarray(Image.open(sp_path.parent / form["art"]["reference"].replace(".png", "@4x.png")).convert("RGBA"))
    h, w = ref.shape[:2]
    for lo in range(0, 360, 15):
        ruler = {**DEFAULT_RULER, "hue": [lo, lo + 15]}
        found = blobs(eye_mask(ref, ruler), 0.0005 * h * w)
        if found:
            print(f"hue {lo:3}-{lo + 15:3}: " + ", ".join(f"{bh}x{bw} px ({n} px)" for bh, bw, n in found[:4]))
    print("Choose the band (widen it to cover the iris, keep markings out) and confirm: ruler measures the larger eye.")
    return 0


# ---- seams: every clip meets its hub drawing in the same place (docs/ANIMATION.md 4.10) ----

HUB_LOOPS = {"stand": "idle_breath", "sit": "idle_sit", "lie": "sleep_loop", "hang": "hang_loop", "ready": "battle_idle"}
PLANTED_WEIGHT, TRAVEL_WEIGHT = 1.0, 0.05
SAME_POSE = 0.75             # silhouette IoU for "the same pose drawn again"; art_fails() is the real guard


def mask_of(rgba, step=2):
    return (rgba[::step, ::step, 3] >= SOLID).astype(np.float32)


def offset_to(drawing, target, reach):
    """Horizontal shift (pixels of the drawing) that best lays drawing over target: the peak of the outline
    cross-correlation within +-reach, refined to the sub-pixel by a parabola."""
    step = 2
    a, b = mask_of(drawing, step), mask_of(target, step)
    w = a.shape[1]
    fa, fb = np.fft.rfft(a, 2 * w, axis=1), np.fft.rfft(b, 2 * w, axis=1)
    corr = np.fft.irfft((np.conj(fa) * fb).sum(axis=0), 2 * w)    # corr[s]: a moved right by s, over b
    shifts = np.arange(-w + 1, w)
    values = np.concatenate([corr[-w + 1:], corr[:w]])
    keep = np.abs(shifts) <= reach / step
    shifts, values = shifts[keep], values[keep]
    i = int(np.argmax(values))
    frac = 0.0
    if 0 < i < len(values) - 1:
        l, c, r = values[i - 1], values[i], values[i + 1]
        frac = 0.5 * (l - r) / (l - 2 * c + r) if l - 2 * c + r else 0.0
    return (shifts[i] + frac) * step


def overlap(a, b):
    """Silhouette IoU of two drawings on the same canvas."""
    sa, sb = a[..., 3] >= SOLID, b[..., 3] >= SOLID
    return float((sa & sb).sum() / max(1, (sa | sb).sum()))


def art_fails(frames4, ms, spec, form, std):
    """The art check's failures for these 4x drawings as a clip (judged at 1x, as the release does)."""
    import tempfile
    from aimon_anim_check import check_clip
    from aimon_assemble_clip import premultiplied_resize, save_apng
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "clip.png"
        save_apng([premultiplied_resize(Image.fromarray(f, "RGBA"), tuple(form["canvas"])) for f in frames4], ms, path)
        result = check_clip(path, spec, form, std["checks"], None, std["cadence"], None)
    return set(result["fails"])


def same_pose(drawing, hub, ruler):
    """A clip's end drawing meant as the hub pose itself: the same outline (IoU >= SAME_POSE) and the same eyes
    (both open, the iris within 25 % in height: a drawing of the pose with the lids a little low is still the pose, so
    damkong's sit_down, stand_up, turn and stretch ends popped 3.6-7.6 % in width against the stand drawing; or both
    closed). A blink's half-open last drawing is not its hub."""
    if overlap(drawing, hub) < SAME_POSE:
        return False
    a, b = eye_height(drawing, ruler), eye_height(hub, ruler)
    if not a or not b:
        return not a and not b
    return 0.75 <= a / b <= 1.33


def shifted(rgba, dx):
    """The drawing moved dx whole pixels sideways (lossless); -> (RGBA, solid pixels lost)."""
    dx = int(round(dx))
    if not dx:
        return rgba, 0
    out = np.zeros_like(rgba)
    if dx > 0:
        out[:, dx:] = rgba[:, :-dx]
        lost = rgba[:, -dx:]
    else:
        out[:, :dx] = rgba[:, -dx:]
        lost = rgba[:, :-dx]
    return out, int(np.count_nonzero(lost[..., 3] >= SOLID))


def seam_plan(hubs, clips, specs, body):
    """-> ({hub: shift}, {clip: (shift of first drawing, shift of last drawing)}, report rows).

    The hub drawings get one shift each (stand stays), solved by least squares so that a clip whose feet are
    planted needs as little correction inside it as possible; each clip then eases from the shift that lays its
    first drawing on its first hub to the one that lays its last drawing on its last hub."""
    reach = 0.25 * body
    canon = {h: (d[0] if isinstance(d, list) else d) for h, d in hubs.items()}
    meas = {}
    for cid, d in clips.items():
        spec = specs[cid]
        if spec["category"] in ("evolve", "egg") or cid in HUB_LOOPS.values() or cid in canon:
            continue
        f_hub, t_hub = ends(spec)
        end = canon.get(t_hub)
        if end is not None and spec.get("mirror_end"):
            end = end[:, ::-1]
        o_s = offset_to(d[0], canon[f_hub], reach) if f_hub in canon else None
        o_e = offset_to(d[-1], end, reach) if end is not None else None
        meas[cid] = (o_s, o_e)
    names = [h for h in canon if h != "stand"]
    index = {h: i for i, h in enumerate(names)}
    rows, rhs = [], []
    for cid, (o_s, o_e) in meas.items():
        spec = specs[cid]
        f, to = ends(spec)
        if o_s is None or o_e is None or f == to or spec.get("mirror_end"):
            continue
        w = PLANTED_WEIGHT if spec["contact"] == "planted" else TRAVEL_WEIGHT
        row = np.zeros(len(names))
        if to in index:
            row[index[to]] += 1
        if f in index:
            row[index[f]] -= 1
        rows.append(w * row)
        rhs.append(w * (o_s - o_e))    # p_to - p_from = o_s - o_e: the clip needs no shift inside
    p = {"stand": 0.0}
    if rows:
        sol, *_ = np.linalg.lstsq(np.array(rows), np.array(rhs), rcond=None)
        p.update({h: float(sol[index[h]]) for h in names})
    clip_shift, report = {}, []
    for cid, (o_s, o_e) in meas.items():
        spec = specs[cid]
        f_hub, t_hub = ends(spec)
        p_to = -p.get(t_hub, 0.0) if spec.get("mirror_end") else p.get(t_hub, 0.0)
        a = p.get(f_hub, 0.0) + o_s if o_s is not None else None
        b = p_to + o_e if o_e is not None else None
        a = a if a is not None else (b or 0.0)
        b = b if b is not None else a
        if spec["contact"] == "planted" and f_hub == t_hub and not spec.get("mirror_end"):
            # planted on one hub (guard, groom): one shift, so the planted feet stay put. Easing between the two
            # ends' shifts slid Dambi's guard 2 px, more on every run (2026-12-04)
            a = b = (a + b) / 2
        clip_shift[cid] = (a, b)
        report.append((cid, a, b, spec["contact"]))
    for hub, loop in HUB_LOOPS.items():
        if loop in clips and hub in canon:
            # A hub's own loop (breath, sway, sleep) rides on its hub drawing: it moves with the hub, and it is laid on
            # the hub drawing first, because a loop made apart from the hub (sleep_loop of damkong sat 12.8 % of body
            # height to the left of its lie hub, idle_sit 5.7 %) would pop at every clip that joins the hub.
            o = offset_to(clips[loop][0], canon[hub], reach)
            clip_shift[loop] = (p.get(hub, 0.0) + o, p.get(hub, 0.0) + o)
            report.append((loop, p.get(hub, 0.0) + o, p.get(hub, 0.0) + o, "loop"))
        elif loop in clips:
            clip_shift[loop] = (p.get(hub, 0.0), p.get(hub, 0.0))
    for cycle in canon:
        if cycle in clips:   # a cycle hub moves as one (walk, run)
            clip_shift[cycle] = (p.get(cycle, 0.0), p.get(cycle, 0.0))
    return p, clip_shift, report


def seam_failures(sp_path, form_id, limit):
    """For the checker: hubs and clips whose seams are further than limit (share of body height) apart."""
    from aimon_anim_check import load_standard
    form, std, hubs, hub_paths, clips, clip_paths, *_ = measure_form(sp_path, form_id)
    _, specs = load_standard()
    body = form["body_height"] * SCALE
    p, _, report = seam_plan(hubs, {c: f for c, (f, _) in clips.items()}, specs, body)
    out = [f"hub {h}: its clips meet it {abs(v) / body:.1%} of body height off (limit {limit:.0%}); "
           f"run tools/aimon_head_scale.py place" for h, v in p.items() if h != "stand" and abs(v) / body > limit]
    out += [f"{c}: meets its hubs {max(abs(x), abs(y)) / body:.1%} of body height off (limit {limit:.0%}); "
            f"run tools/aimon_head_scale.py place" for c, x, y, _ in report if max(abs(x), abs(y)) / body > limit]
    return out


def place_main(args):
    from aimon_anim_check import load_standard
    form, std, hubs, hub_paths, clips, clip_paths, *_ = measure_form(args.species, args.form)
    _, specs = load_standard()
    body = form["body_height"] * SCALE
    p, shifts, report = seam_plan(hubs, {c: f for c, (f, _) in clips.items()}, specs, body)
    limit = std["checks"]["seam_drift"]
    for h, v in p.items():
        if h != "stand":
            print(f"hub {h:14} {v / body:+.3f} body heights")
    for cid, a, b, contact in report:
        print(f"{cid:16} first {a / body:+.3f}  last {b / body:+.3f}  ({contact})")
    bad = [(c, max(abs(a), abs(b)) / body) for c, a, b, _ in report if max(abs(a), abs(b)) / body > limit]
    bad += [(f"hub {h}", abs(v) / body) for h, v in p.items() if h != "stand" and abs(v) / body > limit]
    if args.mode == "seams":
        for n, d in bad:
            print(f"FAIL {n}: meets its hub {d:.1%} of body height off (limit {limit:.1%})")
        print("OK: every clip meets its hubs" if not bad else f"{len(bad)} seams off")
        return 1 if bad else 0
    margin = std["checks"]["edge_px"] * SCALE
    ruler = ruler_of(form)
    pending, problems = [], []
    for hub, v in p.items():
        if hub == "stand" or hub not in hub_paths or abs(v) < 0.5:
            continue
        img, lost = shifted(hubs[hub], v)
        problems += [f"hub {hub}"] if lost or edge_hit(img, margin) else []
        pending.append(("png", hub_paths[hub], img, None))
    # A bridge into or out of a cycle starts or ends on the cycle's first drawing itself (docs/ANIMATION.md 5.1):
    # its own drawing of that pose differs a little (walk_stop's first drawing sat 2.5 % of body height lower than
    # walk's), and with the cycle's drawing in its place the pack's in-betweens morph over the drawn gap instead.
    final = {h: shifted(d[0] if isinstance(d, list) else d, p.get(h, 0.0))[0] for h, d in hubs.items()}
    for cid, (a, b) in shifts.items():
        spec = specs[cid]
        frames, ms = clips[cid]
        joins = not spec["loop"] and spec["category"] not in ("evolve", "egg") and len(frames) > 2
        # Every clip starts and ends on the hub's own drawing (Kim 2026-12-02: switching back to the idle image
        # "stuttering (size is different)": the clips' own drawings of the standing pose matched it in outline area
        # but were 4-7 % wider and 1-4 % taller, with a 3-8 % smaller head).
        f_hub, t_hub = ends(spec)
        first = final.get(f_hub) if joins else None
        last = final.get(t_hub) if joins else None
        if last is not None and spec.get("mirror_end"):
            last = np.ascontiguousarray(last[:, ::-1])
        same = ((first is None or np.array_equal(frames[0], first)) and
                (last is None or np.array_equal(frames[-1], last)))
        if max(abs(a), abs(b)) < 0.5 and same:
            continue
        out = []
        for i, f in enumerate(frames):
            img, lost = shifted(f, a + (b - a) * ease(i / max(1, len(frames) - 1)))
            if lost or edge_hit(img, margin):
                problems.append(f"{cid} drawing {i + 1}")
            out.append(img)
        # only the same pose drawn again: a very different drawing would move the jump inside the clip
        # keep a swap only if the clip still passes the art check it passed without it (a planted foot that would
        # slide, a body that would jump): those ends stay the clip's own drawing, laid on the hub by placement
        allowed = None
        for which, hub_drawing in ((0, first), (-1, last)):
            named = f"{cid}:{'first' if which == 0 else 'last'}" in args.force_ends
            if hub_drawing is None or not (named or same_pose(out[which], hub_drawing, ruler)):
                continue
            trial = list(out)
            trial[which] = hub_drawing
            if allowed is None:
                before = art_fails(out, ms, spec, form, std)
                allowed = len(before)
                kinds = {re.sub(r"[\d.]+", "#", x) for x in before}
            after = art_fails(trial, ms, spec, form, std)
            # no more failures, and no new kind of failure (a swap that trades one failure for another is refused)
            if len(after) <= allowed and {re.sub(r"[\d.]+", "#", x) for x in after} <= kinds:
                out = trial
            elif named:
                # asked for by name: the hub drawing at the end whatever the art check says (a planted foot a pixel
                # off is put right by tools/aimon_align_front.py, which runs next)
                print(f"forced: {cid} {'first' if which == 0 else 'last'} drawing = the hub drawing "
                      f"(art check now: {', '.join(sorted(after)) or 'clean'})")
                out = trial
        pending.append(("apng", clip_paths[cid], out, ms))
    if problems:
        print("nothing written: shifted drawings would leave the canvas margin: " + ", ".join(problems))
        return 1
    for kind, path, data, ms in pending:
        (write_png(data, path, form["canvas"]) if kind == "png" else write_apng(data, ms, path, form["canvas"]))
    print(f"placed {len(pending)} files; run seams to confirm")
    return 0


def edge_hit(rgba, margin):
    solid = rgba[..., 3] >= SOLID
    return bool(solid[:margin].any() or solid[-margin:].any() or solid[:, :margin].any() or solid[:, -margin:].any())


if __name__ == "__main__":
    raise SystemExit(main())
