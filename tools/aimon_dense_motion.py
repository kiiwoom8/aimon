"""Add checked in-betweens to approved animation drawings using RIFE v4.6, on the display's refresh grid.

Professional playback shows every drawing of a move for the same whole number of refreshes. Drawings timed 20, 25
or 37 ms on a 60 Hz screen are shown for 1, 2 or 3 refreshes in turn, and the motion stutters between 60 and
30 fps (measured on Nyamo's pack, 2026-12-02). So every clip is laid on a 60 Hz grid (REFRESH_MS).
- Each authored drawing keeps its time on the grid, rounded cumulatively so the clip keeps its length.
- Each gap of n refreshes between two different drawings (a loop's last drawing to its first included) is filled
  with RIFE in-betweens at exactly k/n, one refresh each, so motion is on ones.
- An in-between that fails the checks is dropped, and the drawing nearest to it in time (an accepted in-between or
  one of the gap's two drawings; the earlier on a tie) is shown one refresh longer; the count is returned for the
  pack report. Until 2026-12-03 the drawing before it always held, so a gap with every in-between dropped froze its
  whole length and then jumped.
Durations are written so the drawing boundaries fall on the grid (17, 17, 16 ms ...). The core samples at the
middle of each refresh (tailmon_core.c sp_frame_at), so timer jitter never moves a boundary.
"""

import hashlib
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image

from aimon_anim_check import SOLID, measure, paw_blur
from aimon_assemble_clip import rife_paths

REFRESH_MS = 1000 / 60


def grid_slots(ms):
    """Per-drawing refresh counts whose cumulative boundaries are the authored ones rounded to the grid (>= 1)."""
    slots, at, shown = [], 0.0, 0
    for d in ms:
        at += d
        n = max(1, round(at / REFRESH_MS) - shown)
        slots.append(n)
        shown += n
    return slots


def grid_ms(slots):
    """Refresh counts -> integer ms whose cumulative sums land on the 60 Hz grid."""
    out, shown = [], 0
    for n in slots:
        out.append(round((shown + n) * REFRESH_MS) - round(shown * REFRESH_MS))
        shown += n
    return out


def matte(drawing, bg):
    alpha = drawing[..., 3:4].astype(np.uint16)
    return ((drawing[..., :3].astype(np.uint16) * alpha + bg * (255 - alpha) + 127) // 255).astype(np.uint8)


def rife_pair(a, b, n, exe, model, cache):
    """The n - 1 in-betweens of a and b at k/n (k = 1 .. n-1), on both mattes -> [(black path, white path)]."""
    digest = hashlib.sha256(a.tobytes() + b.tobytes()).hexdigest()
    root = Path(cache) / f"pair-{a.shape[1]}-{n}-{digest}"
    outputs = []
    for bg in (0, 255):
        src, dest = root / f"in-{bg}", root / f"out-{bg}"
        files = [dest / f"{k + 1:04}.png" for k in range(1, n)]
        if not (dest / "done").exists():
            src.mkdir(parents=True, exist_ok=True)
            dest.mkdir(parents=True, exist_ok=True)
            Image.fromarray(matte(a, bg)).save(src / "0001.png")
            Image.fromarray(matte(b, bg)).save(src / "0002.png")
            # directory mode samples output i at i * inputs / outputs = i / n with 2 inputs and 2n outputs
            cmd = [exe, "-i", str(src), "-o", str(dest), "-n", str(2 * n), "-m", model, "-f", "%04d.png"]
            result = subprocess.run(cmd, capture_output=True, text=True)
            if result.returncode or not all(p.exists() for p in files):
                raise RuntimeError(f"RIFE did not render the pair: {result.stderr}")
            (dest / "done").touch()
        outputs.append(files)
    return list(zip(*outputs))


def recover(mattes):
    with Image.open(mattes[0]) as black, Image.open(mattes[1]) as white:
        a = np.asarray(black.convert("RGB"), dtype=np.float32)
        b = np.asarray(white.convert("RGB"), dtype=np.float32)
    alpha = np.clip(255 - np.median(b - a, axis=-1, keepdims=True), 0, 255)
    alpha = np.where(alpha < 12, 0, np.where(alpha > 247, 255, alpha))
    rgb = np.clip(a * 255 / np.maximum(alpha, 1), 0, 255)
    return np.concatenate((rgb, alpha), axis=-1).round().astype(np.uint8)


def profile(drawing, canvas):
    im = Image.fromarray(drawing).resize(tuple(canvas), Image.Resampling.LANCZOS)
    data = np.asarray(im)
    stats = measure(data)
    if stats is not None:
        alpha = data[..., 3]
        stats["soft_edge"] = float(alpha[(alpha > 0) & (alpha < SOLID)].sum()) / (255 * stats["area"])
        stats["paw_blur"] = paw_blur(drawing)   # at the pack's resolution: 1x hides the smear
    return stats


def acceptable(frame, first, last, canvas, limits, planted, crisp=None):
    m = profile(frame, canvas)
    if m is None or m["ghost"] > min(0.06, max(first["ghost"], last["ghost"]) + 0.025):
        return False
    if m["soft_edge"] > max(first["soft_edge"], last["soft_edge"]) + 0.012:
        return False
    # a paw RIFE could not follow comes out as a faded smear; soft_edge, averaged over the whole body, let it through
    if m["paw_blur"] > max(first["paw_blur"], last["paw_blur"]) + limits["paw_blur_margin"]:
        return False
    # ... and against the clip's own crisp paws (aimon_playback_check.blurred_paws, the Studio's paw check): two keys
    # that are themselves a little soft let a smear through the neighbour rule above (Nyamo grab_start 4: 33 % vs 13 %)
    if crisp is not None and m["paw_blur"] > crisp + limits["paw_blur_margin"]:
        return False
    area_lo, area_hi = sorted((first["area"], last["area"]))
    if not 0.96 * area_lo <= m["area"] <= 1.04 * area_hi:
        return False
    left, top, right, bottom = m["box"]
    edge = limits["edge_px"]
    if left < edge or top < edge or right >= canvas[0] - edge or bottom >= canvas[1] - edge:
        return False
    for value, start, end in zip(m["centroid"], first["centroid"], last["centroid"]):
        if not min(start, end) - 1.5 <= value <= max(start, end) + 1.5:
            return False
    if planted and not min(first["front"][1], last["front"][1]) - 1 <= bottom <= max(first["front"][1], last["front"][1]) + 1:
        return False
    return True


def densify(drawings, ms, spec, canvas, limits, cache):
    """-> (drawings, ms, rejected in-betweens). Every clip comes back on the refresh grid."""
    slots = grid_slots(ms)
    if len(drawings) < 2 or spec["id"] == "blink" or spec["contact"] == "free":
        # blinks are never interpolated (docs/ANIMATION.md 4.7), growth clips are drawn: retimed only
        return drawings, grid_ms(slots), 0
    exe, model = rife_paths()
    landmarks = [profile(f, canvas) for f in drawings]
    crisp = float(np.percentile([m["paw_blur"] for m in landmarks if m is not None], 25))
    output, out_slots, rejected = [], [], 0
    for i, (drawing, n) in enumerate(zip(drawings, slots)):
        nxt = i + 1 if i + 1 < len(drawings) else (0 if spec["loop"] else None)
        if nxt is None or n < 2 or np.array_equal(drawing, drawings[nxt]):
            output.append(drawing)
            out_slots.append(n)
            continue
        shown = {0: drawing, n: drawings[nxt]}   # position k of the gap's n refreshes -> its drawing
        for k, mattes in enumerate(rife_pair(drawing, drawings[nxt], n, exe, model, cache), start=1):
            mid = recover(mattes)
            if acceptable(mid, landmarks[i], landmarks[nxt], canvas, limits, spec["contact"] in ("planted", "settle"), crisp):
                shown[k] = mid
            else:
                rejected += 1
        # A dropped in-between shows the drawing nearest in time (the earlier on a tie), so a move RIFE cannot follow
        # changes pose at its middle instead of after its whole length, and a loop's last gap ends on its first
        # drawing: Nyamo's walk lost all five in-betweens from key 7 to key 0, and holding key 7 for the whole gap
        # made walk -> walk_stop pop 2.3 % with a 2.1 % size change (2026-12-03).
        for k in range(n):
            output.append(shown[min(shown, key=lambda p: (abs(p - k), p))])
            out_slots.append(1)
    # identical neighbours become one drawing shown longer
    merged, merged_slots = [], []
    for d, n in zip(output, out_slots):
        if merged and np.array_equal(merged[-1], d):
            merged_slots[-1] += n
        else:
            merged.append(d)
            merged_slots.append(n)
    assert sum(merged_slots) == sum(slots)
    return merged, grid_ms(merged_slots), rejected
