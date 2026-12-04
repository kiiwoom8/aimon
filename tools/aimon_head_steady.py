"""Keep the head one size from drawing to drawing inside every clip (docs/ANIMATION.md 4.10).

  python tools/aimon_head_steady.py fix   assets/species/<line>/species.json <form> [--only CLIP ...] [--force]
  python tools/aimon_head_steady.py check assets/species/<line>/species.json <form>   # exit 1 on a jump

Kim, 2026-12-02: "between frames, it's head suddenly gets bigger or small". Each cell of a generated sheet is drawn at
a slightly different scale and with slightly different proportions, so the head of one drawing can be 4-10 % larger
or smaller than in the next (groom +10 %, grab_start -10 %, stretch +9 % into the idle drawing). The body outline, the
eye height and the clip's single scale factor cannot see that.

Neighbouring drawings share their pose, so their head ratio is measured directly: the line art of drawing i's head
(the box around its eyes, from the ear tips to below the chin) is matched onto drawing i+1 over scales 0.90-1.10
(normalised cross-correlation, coarse then fine). Chained, these give the head size along the clip. The clip's first
and last drawings are the hub drawings (tools/aimon_head_scale.py place) and stay as they are; every drawing in
between is rescaled about the ground pivot so its head lies on the smooth line between the two ends. A step the
matcher is not sure of (closed eyes, a head turning: correlation below MIN_CONF) counts as no change. Nothing is
written for a clip whose art check (tools/aimon_anim_check.py) would get worse.
"""

import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))

from aimon_head_scale import (SCALE, art_fails, eye_mask_no_props, read_frames, rescale, ruler_of,  # noqa: E402
                              write_apng)

STEP = 2               # match at half the 4x size
MIN_CONF = 0.5         # correlation below this: the step is not measured
COARSE = np.arange(0.90, 1.101, 0.04)
SKIP = {"idle_breath", "idle_sit", "sleep_loop", "battle_idle", "hang_loop"}   # one drawing breathing or swaying


def ink(rgba):
    """Line art (dark, opaque) at the matching size."""
    small = np.asarray(Image.fromarray(rgba).resize((rgba.shape[1] // STEP, rgba.shape[0] // STEP), Image.LANCZOS))
    lum = small[..., :3].astype(np.float32).mean(axis=2)
    return ((small[..., 3] > 128) & (lum < 90)).astype(np.float32)


def head_box(rgba, ruler, fallback):
    m = eye_mask_no_props(rgba, ruler)   # a prop in the iris colour (Nyamo's satchel) is not part of the head
    ys, xs = np.nonzero(m)
    if xs.size < 300:
        return fallback
    solid = rgba[..., 3] >= 100
    top = int(np.nonzero(solid.any(axis=1))[0].min())
    eh, span = ys.max() - ys.min(), xs.max() - xs.min()
    return top, int(ys.max() + 1.2 * eh), int(xs.min() - 0.9 * span), int(xs.max() + 0.9 * span)


def ncc(img, tpl):
    """Best normalised cross-correlation of tpl anywhere in img."""
    th, tw = tpl.shape
    H, W = img.shape
    if th >= H or tw >= W:
        return -1.0
    t = tpl - tpl.mean()
    tn = np.sqrt((t ** 2).sum()) or 1.0
    shape = (H + th, W + tw)
    fi = np.fft.rfft2(img, shape)
    corr = np.fft.irfft2(fi * np.fft.rfft2(t[::-1, ::-1], shape), shape)[th - 1:H, tw - 1:W]
    box = np.fft.rfft2(np.ones_like(tpl), shape)
    s1 = np.fft.irfft2(fi * box, shape)[th - 1:H, tw - 1:W]
    s2 = np.fft.irfft2(np.fft.rfft2(img ** 2, shape) * box, shape)[th - 1:H, tw - 1:W]
    var = np.maximum(s2 - s1 ** 2 / (th * tw), 1e-6)
    return float((corr / (np.sqrt(var) * tn)).max())


def step_ratio(a, b, box):
    """Head of b over head of a, and the match's confidence."""
    t, bt, l, r = (v // STEP for v in box)
    la, lb = ink(a), ink(b)
    h, w = la.shape
    tpl = la[max(0, t):min(h, bt), max(0, l):min(w, r)]
    if tpl.shape[0] < 12 or tpl.shape[1] < 12 or tpl.sum() < 50:
        return 1.0, 0.0
    # search b near the same place: the head moves little between neighbouring drawings
    m = max(tpl.shape) // 3
    area = lb[max(0, t - m):min(h, bt + m), max(0, l - m):min(w, r + m)]

    def score(s):
        th, tw = tpl.shape
        ts = np.asarray(Image.fromarray((tpl * 255).astype(np.uint8)).resize(
            (max(8, round(tw * s)), max(8, round(th * s))), Image.BILINEAR)).astype(np.float32) / 255
        return ncc(area, ts)

    best = max(COARSE, key=score)
    fine = np.arange(best - 0.03, best + 0.031, 0.01)
    scores = [score(s) for s in fine]
    i = int(np.argmax(scores))
    s = fine[i]
    if 0 < i < len(fine) - 1:   # parabola through the peak
        l_, c_, r_ = scores[i - 1], scores[i], scores[i + 1]
        if l_ - 2 * c_ + r_:
            s += 0.01 * 0.5 * (l_ - r_) / (l_ - 2 * c_ + r_)
    return float(s), float(scores[i])


def head_track(frames, ruler):
    """Per drawing: head size relative to drawing 0, and each step's (ratio, confidence)."""
    box, sizes, steps = None, [1.0], []
    for a, b in zip(frames, frames[1:]):
        box = head_box(a, ruler, box)
        r, c = step_ratio(a, b, box) if box else (1.0, 0.0)
        steps.append((r, c))
        sizes.append(sizes[-1] * (r if c >= MIN_CONF else 1.0))
    return np.array(sizes), steps


def corrections(sizes):
    """Factors that put every drawing's head on the straight line between the clip's two ends."""
    n = len(sizes)
    t = np.linspace(0, 1, n)
    target = sizes[0] + (sizes[-1] - sizes[0]) * t
    return target / sizes


def smoothed(sizes, half):
    """Factors that spread the head's real changes over their neighbours (a triangular average of the measured sizes,
    both ends kept): a stretch whose head really shrinks 3.7 % between two drawings comes out as three steps of 1.3 %
    instead of one. The straight line between the ends is the first choice; this is for a clip it does not fix."""
    n = len(sizes)
    out = np.array(sizes, dtype=float)
    kernel = np.concatenate([np.arange(1, half + 2), np.arange(half, 0, -1)]).astype(float)
    kernel /= kernel.sum()
    padded = np.concatenate([np.full(half, sizes[0]), sizes, np.full(half, sizes[-1])])
    out = np.convolve(padded, kernel, mode="valid")
    out[0], out[-1] = sizes[0], sizes[-1]
    return out / sizes


def polish(frames, ruler, pivot, limit):
    """Last resort for a clip whose measured steps still fail after the line and the smoothing: nudge the drawings
    next to each failing step by up to 4 % in total (a sub-pixel to 2 px change about the pivot) until every measured
    step is within 70 % of the limit. The matcher reads some head moves (a stretch lowering its head, a turn) a few
    percent small although the head is the same size, and every nudge is judged by the matcher itself."""
    cur, factor = list(frames), np.ones(len(frames))

    def step(i):
        box = head_box(cur[i], ruler, None)
        if not box:
            return 1.0, 0.0
        r, c = step_ratio(cur[i], cur[i + 1], box)
        return r, c

    def bad(i):
        r, c = step(i)
        return abs(r - 1) if c >= MIN_CONF else 0.0

    for _ in range(3 * len(frames)):
        worst = max(((bad(i), i) for i in range(len(frames) - 1)), default=(0.0, 0))
        if worst[0] <= 0.7 * limit:
            break
        i = worst[1]
        r, _c = step(i)
        done = False
        # the end drawings are the hubs and stay; move the inner neighbour of the failing step
        for j, aim in ((i + 1, 1.0 / r), (i, r)):
            if j in (0, len(frames) - 1):
                continue
            for part in (0.5, 0.35, 0.7):
                f = aim ** part
                nf = factor[j] * f
                if not 0.96 <= nf <= 1.04:
                    continue
                trial = rescale(frames[j], float(nf), pivot)[0]
                old = cur[j]
                cur[j] = trial
                lo, hi = max(0, j - 1), min(len(frames) - 2, j)
                after = max(bad(t) for t in range(lo, hi + 1))
                if after < worst[0] and after <= limit:
                    factor[j] = nf
                    done = True
                    break
                cur[j] = old
            if done:
                break
        if not done:
            break
    return cur, factor


def clip_paths(sp_path, form):
    base = Path(sp_path).parent
    return {cid: base / rel.replace(".png", "@4x.png") for cid, rel in form["art"].get("clips", {}).items()}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["fix", "check"])
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--only", nargs="+")
    ap.add_argument("--force", action="store_true", help="fix: write a steadied clip whose only new art-check failure "
                    "is a planted foot a pixel off (follow with tools/aimon_align_front.py <clip>)")
    args = ap.parse_args()
    from aimon_anim_check import load_standard
    std, specs = load_standard()
    limit = std["checks"]["head_step_drift"]
    sp = json.loads(Path(args.species).read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == args.form)
    ruler = ruler_of(form)
    pivot = (form["pivot"][0] * SCALE, form["pivot"][1] * SCALE)
    bad = 0
    for cid, path in clip_paths(args.species, form).items():
        if cid not in specs or cid in SKIP or specs[cid]["category"] in ("evolve", "egg") or not path.exists():
            continue
        if args.only and cid not in args.only:
            continue
        frames, ms = read_frames(path)
        if len(frames) < 3 and not specs[cid]["loop"]:
            continue
        sizes, steps = head_track(frames, ruler)
        worst = max(((abs(r - 1), i) for i, (r, c) in enumerate(steps) if c >= MIN_CONF), default=(0.0, 0))
        if args.mode == "check":
            ok = worst[0] <= limit
            bad += not ok
            print(f"{'ok  ' if ok else 'FAIL'} {cid:14} worst head step {worst[0]:.1%} at {worst[1]}->{worst[1] + 1}")
            continue
        k = corrections(sizes)
        if np.max(np.abs(k - 1)) < 0.006:
            print(f"     {cid:14} steady (worst step {worst[0]:.1%})")
            continue
        before = art_fails(frames, ms, specs[cid], form, std)
        best = None
        # the straight line between the ends first; where it does not help, the same changes spread over neighbours
        for how, kk in [("line", k)] + [(f"smooth {h}", smoothed(sizes, h)) for h in (1, 2, 3, 4)]:
            if np.max(np.abs(kk - 1)) < 0.006:
                continue
            cand = [rescale(f, float(v), pivot)[0] for f, v in zip(frames, kk)]
            after = art_fails(cand, ms, specs[cid], form, std)
            if len(after) > len(before) and not (args.force and all(x.startswith("feet slide") for x in after)):
                note = f"steadying it would fail the art check: {sorted(after)[0]}"
                continue
            _, cand_steps = head_track(cand, ruler)
            cand_worst = max((abs(r - 1) for r, c in cand_steps if c >= MIN_CONF), default=0)
            if best is None or cand_worst < best[0]:
                best = (cand_worst, how, kk, cand, after)
            if cand_worst <= limit:
                break
        if best is None or best[0] > limit:
            # still over the limit: nudge the drawings next to the failing steps
            cand, kk = polish(frames if best is None else best[3], ruler, pivot, limit)
            after = art_fails(cand, ms, specs[cid], form, std)
            if len(after) <= len(before) or (args.force and all(x.startswith("feet slide") for x in after)):
                _, cand_steps = head_track(cand, ruler)
                cand_worst = max((abs(r - 1) for r, c in cand_steps if c >= MIN_CONF), default=0)
                if best is None or cand_worst < best[0]:
                    best = (cand_worst, "nudged", kk, cand, after)
        if best is None:
            print(f"kept {cid:14} (worst step {worst[0]:.1%}): nothing steadied it without failing the art check")
            continue
        new_worst, how, k, fixed, after = best
        if new_worst >= worst[0]:
            print(f"kept {cid:14} (worst step {worst[0]:.1%}; steadied {new_worst:.1%} is no better)")
            continue
        if len(after) > len(before):
            print(f"forced {cid:14} {sorted(after)[0]} (run tools/aimon_align_front.py {cid} next)")
        write_apng(fixed, ms, path, form["canvas"])
        print(f"fix  {cid:14} worst head step {worst[0]:.1%} -> {new_worst:.1%} ({how}); factors "
              + " ".join(f"{v:.3f}" for v in k))
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
