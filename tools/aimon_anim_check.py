"""Aimon animation quality gate (docs/ANIMATION.md 9).

Measures every clip of a species (assets/species/<line>/species.json) against the
standard in assets/species/clips.json and fails on the faults the owner keeps
seeing in playback: pops (one drawing jumps), sliding or jittering feet, a
different scale or colour between clips, ghosted in-betweens (a doubled face or
paws from frame interpolation), loop seams, cropped edges, and wrong timing.

  python tools/aimon_anim_check.py assets/species/<line>/species.json [--form ID] [--json report.json]
  python tools/aimon_anim_check.py --clip some.png [--as walk] [--body-height 72]
  python tools/aimon_anim_check.py --calibrate assets/tailmon/animations

Exit code 0 = every check passed, 1 = a failure, 2 = bad input. Warnings never fail.
"""

import argparse
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
CLIPS = ROOT / "assets" / "species" / "clips.json"
sys.path.insert(0, str(ROOT / "tools"))
SOLID = 100          # alpha at or above: part of the body (the bake tools use the same cut)
SOFT = (20, 235)     # alpha inside the body that reads as a see-through overlap


def load_standard():
    with open(CLIPS, encoding="utf-8") as f:
        std = json.load(f)
    return std, {c["id"]: c for c in std["clips"]}


def read_clip(path):
    """An APNG (or one PNG) -> (list of RGBA arrays, list of ms). Identical neighbours stay: they are holds."""
    path = Path(path)
    if path.is_dir():
        files = sorted(p for p in path.glob("*.png"))
        timing = json.loads((path / "timing.json").read_text(encoding="utf-8")) if (path / "timing.json").exists() else {}
        frames = [np.asarray(Image.open(p).convert("RGBA")) for p in files]
        ms = timing.get("ms") or [33] * len(frames)
        return frames, list(ms)
    frames, ms = [], []
    with Image.open(path) as im:
        n = getattr(im, "n_frames", 1)
        for i in range(n):
            im.seek(i)
            frames.append(np.asarray(im.convert("RGBA")).copy())
            ms.append(int(im.info.get("duration", 33) or 33))
    return frames, ms


def merge_holds(frames, ms):
    """Consecutive identical drawings become one drawing shown for the summed time."""
    out_f, out_ms = [], []
    for f, d in zip(frames, ms):
        if out_f and np.array_equal(out_f[-1], f):
            out_ms[-1] += d
        else:
            out_f.append(f)
            out_ms.append(d)
    return out_f, out_ms


def erode(mask, r):
    m = mask.copy()
    for _ in range(r):
        m = m & np.roll(m, 1, 0) & np.roll(m, -1, 0) & np.roll(m, 1, 1) & np.roll(m, -1, 1)
    return m


def paw_blur(rgba):
    """Share of the inked pixels in the lowest quarter of the body (the paws, 3 px of ground below) that are
    see-through (alpha 13-234). RIFE turns a paw it cannot follow into a faded smear without an outline: Nyamo's walk
    in-betweens 38-40 were 19-26 % against 4-5 % on the drawn keys (Kim 2026-12-03: "look at that blurred foot").
    The whole-body measures (ghost, soft_edge) hid it, because the paws are a small part of her."""
    return paw_blur_alpha(rgba[..., 3])


def paw_blur_alpha(alpha):
    a = alpha.astype(np.int16)
    ys, _ = np.nonzero(a >= SOLID)
    if not len(ys):
        return 0.0
    top, bottom = int(ys.min()), int(ys.max())
    band = a[bottom - (bottom - top) // 4:bottom + 4]
    ink = band > 12
    return float((ink & (band < 235)).sum()) / max(int(ink.sum()), 1)


def measure(rgba):
    a = rgba[..., 3]
    mask = a >= SOLID
    ys, xs = np.nonzero(mask)
    if not len(xs):
        return None
    top, bottom, left, right = ys.min(), ys.max(), xs.min(), xs.max()
    band = mask[max(bottom - max(3, (bottom - top) // 12), 0):bottom + 1]
    by, bx = np.nonzero(band)
    inner = erode(mask, 2)
    soft = inner & (a >= SOFT[0]) & (a <= SOFT[1])
    rgb = rgba[..., :3][mask].astype(np.float32)
    hist = np.concatenate([np.histogram(rgb[:, c], bins=8, range=(0, 256))[0] for c in range(3)]).astype(np.float32)
    hist /= max(hist.sum() / 3, 1)
    return {
        "mask": mask,
        "alpha": a.astype(np.float32) / 255.0,
        "area": int(mask.sum()),
        "box": (int(left), int(top), int(right), int(bottom)),
        "height": int(bottom - top + 1),
        "centroid": (float(xs.mean()), float(ys.mean())),
        "contact": (float(np.median(bx)), float(bottom)),
        # the front toes (she faces left, so the leftmost ground pixels): the paws a planted clip must keep in place
        # even when another part (the hips sitting down) joins the ground
        "front": (float(bx.min()), float(bottom)),
        "ghost": float(soft.sum()) / max(int(inner.sum()), 1),
        "hist": hist,
    }


def dist(p, q):
    return math.hypot(p[0] - q[0], p[1] - q[1])


def change(m1, m2):
    """Mean alpha change over the union of both silhouettes: how far one drawing is from the next."""
    union = m1["mask"] | m2["mask"]
    return float(np.abs(m1["alpha"] - m2["alpha"])[union].mean()) if union.any() else 0.0


def palette(rgba):
    """The set of 4-bit-per-channel colour bins the reference's body uses (bins under 0.05 % of its pixels ignored)."""
    a = rgba[..., 3] >= 200
    q = (rgba[..., :3][a] >> 4).astype(np.int32)
    keys = q[:, 0] * 256 + q[:, 1] * 16 + q[:, 2]
    counts = np.bincount(keys, minlength=4096)
    present = counts > max(1, a.sum() * 0.0005)
    grid = present.reshape(16, 16, 16)
    near = grid.copy()   # +-1 bin in every channel counts as the same colour (shading, resampling)
    for dr in (-1, 0, 1):
        for dg in (-1, 0, 1):
            for db in (-1, 0, 1):
                near |= np.roll(np.roll(np.roll(grid, dr, 0), dg, 1), db, 2)
    return near.reshape(-1)


def off_palette(rgba, pal):
    """Share of a drawing's body pixels (alpha >= 200) whose colour the reference never uses: identity drift, not pose."""
    a = rgba[..., 3] >= 200
    if not a.any():
        return 0.0
    q = (rgba[..., :3][a] >> 4).astype(np.int32)
    keys = q[:, 0] * 256 + q[:, 1] * 16 + q[:, 2]
    return float((~pal[keys]).mean())


def drawing_sizes(frames):
    # Square root turns pixel area into a length, so uniform resizing by 10%
    # reads as 10% even when a pose changes the width or height of its box.
    return np.array([math.sqrt(np.count_nonzero(f[..., 3] >= SOLID)) for f in frames])


def scale_references(base, form, reference):
    art = form["art"]
    paths = dict(art.get("hubs", {}))
    if "walk" in art["clips"]:
        paths["walk"] = art["clips"]["walk"]
    sizes = {"stand": float(drawing_sizes([reference])[0])} if reference is not None else {}
    for hub, rel in paths.items():
        if hub != "stand" and (base / rel).exists():
            sizes[hub] = float(np.median(drawing_sizes(read_clip(base / rel)[0])))
    return {hub: size for hub, size in sizes.items() if size > 0}


def scale_failures(sizes, start, end, limits):
    low, high = sorted((start, end))
    drift = np.abs(sizes / np.clip(sizes, low, high) - 1)
    worst = int(np.argmax(drift))
    if drift[worst] > limits["scale_frame_drift"]:
        yield f"drawing {worst} differs in scale by {drift[worst]:.1%} from the hub range (limit {limits['scale_frame_drift']:.0%})"
    for i, target, label in ((0, start, "first"), (-1, end, "last")):
        diff = abs(sizes[i] / target - 1)
        if diff > limits["scale_endpoint_drift"]:
            yield f"{label} drawing differs in scale by {diff:.1%} from its hub (limit {limits['scale_endpoint_drift']:.0%})"


def check_clip(path, spec, form, limits, reference=None, cadence=None, hub_sizes=None):
    """Returns {clip, file, drawings, ms, fails: [...], warns: [...], metrics: {...}}."""
    frames, ms = read_clip(path)
    frames, ms = merge_holds(frames, ms)
    res = {"clip": spec["id"] if spec else None, "file": str(path), "drawings": len(frames), "ms": sum(ms),
           "fails": [], "warns": [], "metrics": {}}
    fail, warn = res["fails"].append, res["warns"].append
    ms_list = [measure(f) for f in frames]
    if any(m is None for m in ms_list):
        fail("an empty drawing")
        return res
    h0, w0 = frames[0].shape[:2]
    if any(f.shape[:2] != (h0, w0) for f in frames):
        fail("drawings differ in size")
        return res
    body = (form or {}).get("body_height") or max(m["height"] for m in ms_list)
    contact_mode = spec["contact"] if spec else "planted"

    # Timing (clips.json drawings / ms ranges, cadence holds)
    if spec:
        lo, hi = spec["drawings"]
        hi = max(hi, sum(ms) // 33)   # in-betweens may add drawings down to the 33 ms cadence
        if not lo <= len(frames) <= hi:
            fail(f"{len(frames)} drawings, standard {lo}-{hi}")
        lo, hi = spec["ms"]
        if not lo <= sum(ms) <= hi:
            fail(f"{sum(ms)} ms, standard {lo}-{hi}")
    if cadence:
        long_holds = [i for i, d in enumerate(ms) if d > cadence["max_hold_ms"]]
        if long_holds and len(long_holds) > max(1, len(ms) // 4):
            warn(f"{len(long_holds)} drawings held > {cadence['max_hold_ms']} ms (stepping): {long_holds[:6]}")

    # Edges: nothing solid within edge_px of the cell border (a cropped ear or tail)
    e = limits["edge_px"]
    for i, m in enumerate(ms_list):
        l, t, r, b = m["box"]
        if l < e or t < e or r >= w0 - e or b >= h0 - e:
            fail(f"drawing {i} touches the cell edge (box {m['box']} in {w0}x{h0})")
            break

    # Step metrics between neighbouring drawings
    steps = [change(a, b) for a, b in zip(ms_list, ms_list[1:])]
    med = float(np.median(steps)) if steps else 0.0
    if steps and med > 0:
        pop = max(steps) / med
        res["metrics"]["pop_ratio"] = round(pop, 2)
        if pop > limits["pop_ratio"]:
            fail(f"pop: drawing {int(np.argmax(steps)) + 1} changes {pop:.1f}x the clip's median step "
                 f"(limit {limits['pop_ratio']}): add an in-between or redraw it")
    area_steps = [abs(a["area"] - b["area"]) / max(a["area"], b["area"]) for a, b in zip(ms_list, ms_list[1:])]
    if area_steps:
        worst = max(area_steps)
        res["metrics"]["area_step"] = round(worst, 3)
        if worst > limits["area_step"] and contact_mode != "free":
            fail(f"silhouette area jumps {worst:.0%} at drawing {int(np.argmax(area_steps)) + 1} "
                 f"(limit {limits['area_step']:.0%}): scale or pose break")
    if contact_mode in ("planted", "settle", "airborne", "travel"):
        cs = [dist(a["centroid"], b["centroid"]) / body for a, b in zip(ms_list, ms_list[1:])]
        if cs:
            worst = max(cs)
            lim = (limits["centroid_step"] if contact_mode in ("planted", "settle")
                   else limits.get("centroid_step_moving", limits["centroid_step"]))
            res["metrics"]["centroid_step"] = round(worst, 3)
            if worst > lim:
                fail(f"body centre jumps {worst * body:.1f} px at drawing {int(np.argmax(cs)) + 1} "
                     f"(limit {lim * body:.1f} px)")
    if contact_mode == "settle":
        # lying down / getting up: the front paws reach forward or come back under the chest, but smoothly
        ps = [dist(a["front"], b["front"]) / body for a, b in zip(ms_list, ms_list[1:])]
        res["metrics"]["pivot_step"] = round(max(ps), 3) if ps else 0
        lim = limits.get("centroid_step_moving", limits["centroid_step"])   # the paws step, like a walking step
        if ps and max(ps) > lim:
            fail(f"feet move {max(ps) * body:.1f} px at drawing {int(np.argmax(ps)) + 1} "
                 f"(limit {lim * body:.1f} px per drawing while settling)")
    if contact_mode == "planted":
        ps = [dist(a["front"], b["front"]) / body for a, b in zip(ms_list, ms_list[1:])]
        total = max(dist(m["front"], ms_list[0]["front"]) for m in ms_list) / body
        res["metrics"]["pivot_step"] = round(max(ps), 3) if ps else 0
        res["metrics"]["pivot_total"] = round(total, 3)
        if ps and max(ps) > limits["pivot_step"]:
            fail(f"feet slide {max(ps) * body:.1f} px at drawing {int(np.argmax(ps)) + 1} "
                 f"(limit {limits['pivot_step'] * body:.1f} px): keep planted contacts on the pivot")
        if total > limits["pivot_total"]:
            fail(f"feet drift {total * body:.1f} px over the clip (limit {limits['pivot_total'] * body:.1f} px)")
        if form and form.get("pivot") and (not spec or spec["from"] == "stand"):   # other hubs stand elsewhere
            px, py = form["pivot"]
            first = ms_list[0]["contact"]
            if dist(first, (px, py)) > max(2.0, limits["pivot_total"] * body):
                fail(f"starts with its feet at {first[0]:.0f},{first[1]:.0f}, the form's pivot is {px},{py}")

    # Ghosting: see-through pixels inside the body (interpolated doubles)
    gh = [m["ghost"] for m in ms_list]
    res["metrics"]["ghost"] = round(max(gh), 3)
    if max(gh) > limits["ghost_fraction"] and contact_mode != "free":
        fail(f"drawing {int(np.argmax(gh))} is {max(gh):.0%} see-through inside the body "
             f"(limit {limits['ghost_fraction']:.0%}): an interpolated double; draw that in-between")

    # Loop seam
    if spec and spec.get("loop") and len(ms_list) > 2 and med > 0:
        seam = change(ms_list[-1], ms_list[0]) / med
        res["metrics"]["loop_seam"] = round(seam, 2)
        if seam > limits["loop_seam_ratio"]:
            fail(f"loop seam: last -> first changes {seam:.1f}x the median step (limit {limits['loop_seam_ratio']})")

    # Identity against the form's reference: colours (off-palette pixels) and scale (stand clips)
    if reference is not None:
        ref = measure(reference)
        if ref and contact_mode != "free":   # evolution glows away from her colours on purpose
            pal = palette(reference)
            offs = [off_palette(f, pal) for f in frames]
            res["metrics"]["off_palette"] = round(max(offs), 3)
            if max(offs) > limits["off_palette"]:
                fail(f"{max(offs):.0%} of drawing {int(np.argmax(offs))}'s body uses colours the reference does not "
                     f"(limit {limits['off_palette']:.0%}): off-model colours")
            if spec and contact_mode != "free":
                for end, m in (("from", ms_list[0]), ("to", ms_list[-1])):
                    if spec[end] == "stand" and not spec.get("mirror_end"):
                        drift = abs(m["height"] - ref["height"]) / ref["height"]
                        if drift > limits["height_drift"]:
                            fail(f"{'first' if end == 'from' else 'last'} drawing is {drift:.0%} off the reference "
                                 f"height (limit {limits['height_drift']:.0%}): wrong scale")
    # A cycle with a pose of its own (run is not walk) cannot match its hub by outline; the head check
    # (tools/aimon_head_scale.py) measures it by eye instead.
    if (hub_sizes and spec and contact_mode != "free" and not spec.get("own_pose")
            and spec["from"] in hub_sizes and spec["to"] in hub_sizes):
        start, end = hub_sizes[spec["from"]], hub_sizes[spec["to"]]
        for msg in scale_failures(drawing_sizes(frames), start, end, limits):
            fail(msg)
        # The released packs prefer the high-resolution drawings. A corrected
        # preview alone must not let stale high-resolution art ship.
        hi = Path(path).with_name(Path(path).stem + "@4x.png")
        if hi.exists():
            hi_frames, _ = read_clip(hi)
            if any(f.shape[:2] != (4 * h0, 4 * w0) for f in hi_frames):
                fail("4x art does not match the clip canvas")
            else:
                for msg in scale_failures(drawing_sizes(hi_frames) / 4, start, end, limits):
                    fail(f"4x art: {msg}")
    return res


def check_species(path, only_form=None):
    std, clips = load_standard()
    limits, cadence = std["checks"], std["cadence"]
    path = Path(path)
    sp = json.loads(path.read_text(encoding="utf-8"))
    base = path.parent
    report = {"species": sp.get("id"), "status": sp.get("status", "concept"), "forms": []}
    if sp.get("original") is not True:
        report["error"] = "species.json must say original: true (public roster rule, docs/SPECIES.md 1)"
        return report
    ids = {f["id"] for f in sp["forms"]}
    evolves_into = {e["to"] for f in sp["forms"] for e in f.get("evolves", [])}
    stages = std["stages"]
    have = {f["stage"] for f in sp["forms"]}
    if sp.get("starter") and not {0, 1, 2} <= have:
        report["error"] = "a starter line needs its egg (stage 0), baby (1) and partner (2) forms"
        return report
    released = report["status"] == "released"
    for form in sp["forms"]:
        if only_form and form["id"] != only_form:
            continue
        fr = {"form": form["id"], "missing": [], "clips": [], "errors": []}
        for e in form.get("evolves", []):
            if e["to"] not in ids:
                fr["errors"].append(f"evolves to unknown form {e['to']}")
        st = stages.get(str(form["stage"]))
        if not st:
            fr["errors"].append(f"stage {form['stage']} is not in clips.json stages")
            report["forms"].append(fr)
            continue
        if list(form["canvas"]) != st["canvas"] or list(form["pivot"]) != st["pivot"]:
            fr["errors"].append(f"stage {form['stage']} ({st['name']}) uses canvas {st['canvas']} and pivot {st['pivot']}")
        lo, hi = st["body_height"]
        if not lo <= form["body_height"] <= hi:
            fr["errors"].append(f"body_height {form['body_height']} is outside stage {form['stage']}'s {lo}-{hi}")
        if form["stage"] >= 2 and not all(k in form for k in ("base", "growth", "moves")):
            fr["errors"].append("a form that battles (stage >= 2) needs base, growth and moves")
        ref_path = base / form["art"]["reference"]
        reference = np.asarray(Image.open(ref_path).convert("RGBA")) if ref_path.exists() else None
        if reference is None:
            # A form whose art is not made yet has no reference (code-drawn stand-ins were removed 2026-12-03):
            # to do for a concept line, an error once the line is released or the form has clips.
            if released or form["art"].get("clips"):
                fr["errors"].append(f"no reference drawing at {ref_path}")
            else:
                fr["missing"].append("reference")
        elif tuple(reference.shape[1::-1]) != tuple(form["canvas"]):
            fr["errors"].append(f"reference is {reference.shape[1]}x{reference.shape[0]}, canvas {form['canvas']}")
        hub_sizes = scale_references(base, form, reference)
        if "stand" in hub_sizes:
            for hub, size in hub_sizes.items():
                drift = abs(size / hub_sizes["stand"] - 1)
                if drift > limits["scale_hub_drift"]:
                    fr["errors"].append(f"{hub} hub differs in scale by {drift:.1%} from stand (limit {limits['scale_hub_drift']:.0%})")
        roles = set(st["roles"])
        if "evolve" in roles and not (form.get("evolves") or form["id"] in evolves_into):
            roles.discard("evolve")
        # the stage's roles, plus an optional clip the form has drawn (the parcel's bag_on / bag_off): shipped, so checked
        needed = [c for c in std["clips"] if c["category"] in roles or c["id"] in form["art"].get("clips", {})]
        plan_path = base / "art" / form["id"] / "clips.plan.json"
        video = json.loads(plan_path.read_text(encoding="utf-8")).get("video_clips", {}) if plan_path.exists() else {}
        vrule = std.get("video", {})
        for spec in needed:
            rel = form["art"]["clips"].get(spec["id"])
            if not rel or not (base / rel).exists():
                fr["missing"].append(spec["id"])
                continue
            if spec["id"] in video and spec["id"] not in vrule.get("one_cycle", []):
                # a clip from a generated video: every frame is a drawing, so it may run long (clips.json "video")
                spec = dict(spec, ms=[spec["ms"][0], max(spec["ms"][1], vrule.get("ms_max", spec["ms"][1]))])
            fr["clips"].append(check_clip(base / rel, spec, form, limits, reference, cadence, hub_sizes))
        if form["art"].get("clips") and form.get("stage", 0) > 0:
            # One character size across every pose, measured on the head (docs/ANIMATION.md 4.10). An egg has no head:
            # its clips are cut from ruler sheets at the reference's scale and judged by the height check.
            if "head_ruler" not in form:
                fr["errors"].append("form has clips but no head_ruler (its eye colour, docs/ANIMATION.md 2)")
            else:
                from aimon_head_scale import head_failures, seam_failures
                fails, _ = head_failures(path, form["id"], limits["head_scale_drift"])
                fr["errors"].extend(fails)
                # every clip meets the hub drawings it joins in the same place (no pop at a state change)
                fr["errors"].extend(seam_failures(path, form["id"], limits["seam_drift"]))
        report["forms"].append(fr)
    return report


def print_result(r):
    mark = "FAIL" if r["fails"] else "ok  "
    metrics = " ".join(f"{k}={v}" for k, v in r["metrics"].items())
    print(f"  {mark} {r['clip'] or Path(r['file']).stem:<16} {r['drawings']:>3} drawings {r['ms']:>5} ms  {metrics}")
    for f in r["fails"]:
        print(f"         - {f}")
    for w in r["warns"]:
        print(f"         ~ {w}")


def calibrate(folder):
    std, _ = load_standard()
    rows = []
    for p in sorted(Path(folder).glob("*.png")):
        r = check_clip(p, None, None, std["checks"])
        rows.append((p.stem, r))
        print_result(r)
    keys = sorted({k for _, r in rows for k in r["metrics"]})
    print("\npercentiles over", len(rows), "clips (p50 / p90 / max):")
    for k in keys:
        v = np.array([r["metrics"][k] for _, r in rows if k in r["metrics"]])
        print(f"  {k:<14} {np.percentile(v, 50):.3f} / {np.percentile(v, 90):.3f} / {v.max():.3f}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species", nargs="?", help="assets/species/<line>/species.json")
    ap.add_argument("--form")
    ap.add_argument("--json", help="write the full report here")
    ap.add_argument("--clip", help="check one APNG (or a folder of PNGs with timing.json)")
    ap.add_argument("--as", dest="as_id", help="with --clip: the clip id in clips.json to check it as")
    ap.add_argument("--body-height", type=int)
    ap.add_argument("--calibrate", help="print the metrics of every APNG in a folder")
    args = ap.parse_args()
    if args.calibrate:
        return calibrate(args.calibrate)
    std, clips = load_standard()
    if args.clip:
        spec = clips.get(args.as_id) if args.as_id else None
        if args.as_id and not spec:
            print(f"unknown clip id {args.as_id}", file=sys.stderr)
            return 2
        form = {"body_height": args.body_height} if args.body_height else None
        r = check_clip(args.clip, spec, form, std["checks"], None, std["cadence"])
        print_result(r)
        return 1 if r["fails"] else 0
    if not args.species:
        ap.print_help()
        return 2
    report = check_species(args.species, args.form)
    if args.json:
        Path(args.json).write_text(json.dumps(report, indent=1), encoding="utf-8")
    if report.get("error"):
        print(report["error"])
        return 1
    failed = False
    released = report.get("status") == "released"
    for fr in report["forms"]:
        print(f"{report['species']} / {fr['form']}")
        for e in fr["errors"]:
            print(f"  ERROR {e}")
        for r in fr["clips"]:
            print_result(r)
        if fr["missing"]:
            print(f"  {'MISSING' if released else 'to do'} {len(fr['missing'])}: {', '.join(fr['missing'])}")
        failed |= bool(fr["errors"] or (released and fr["missing"]) or any(r["fails"] for r in fr["clips"]))
    if not released:
        print(f"(status {report.get('status')}: missing clips are listed, not failed; a released line needs them all)")
    print("FAILED" if failed else "PASSED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
