"""Add checked in-betweens to approved animation drawings using RIFE v4.6."""

import hashlib
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image

from aimon_anim_check import SOLID, measure
from aimon_assemble_clip import rife_paths

SUBDIVISIONS = 8
TARGET_MS = 20
MIN_MS = 16


def render_rife(frames, loop, exe, model, cache):
    """Run against both mattes so the same drawings can be used over any desktop."""
    keys = [*frames, frames[0]] if loop else frames
    digest = hashlib.sha256()
    for drawing in keys:
        digest.update(drawing.tobytes())
    # Cache only this exact input and interpolation configuration.
    cache = Path(cache) / f"{keys[0].shape[1]}-{SUBDIVISIONS}-{digest.hexdigest()}"
    count = len(keys) * SUBDIVISIONS   # RIFE samples directory mode at i * len(keys) / count
    outputs = []
    for bg in (0, 255):
        src, dest = cache / f"in-{bg}", cache / f"out-{bg}"
        src.mkdir(parents=True, exist_ok=True)
        dest.mkdir(parents=True, exist_ok=True)
        files = [dest / f"{i + 1:04}.png" for i in range(count)]
        if not (dest / "done").exists() or not all(p.exists() for p in files):
            for i, f in enumerate(keys):
                alpha = f[..., 3:4].astype(np.uint16)
                rgb = (f[..., :3].astype(np.uint16) * alpha + bg * (255 - alpha) + 127) // 255
                Image.fromarray(rgb.astype(np.uint8)).save(src / f"{i + 1:04}.png")
            cmd = [exe, "-i", str(src), "-o", str(dest), "-n", str(count), "-m", model, "-f", "%04d.png"]
            result = subprocess.run(cmd, capture_output=True, text=True)
            if result.returncode or not all(p.exists() for p in files):
                raise RuntimeError(f"RIFE did not render the complete clip: {result.stderr}")
            (dest / "done").touch()
        outputs.append(files)
    return outputs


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
    return stats


def acceptable(frame, first, last, canvas, limits, planted):
    m = profile(frame, canvas)
    if m is None or m["ghost"] > min(0.06, max(first["ghost"], last["ghost"]) + 0.025):
        return False
    if m["soft_edge"] > max(first["soft_edge"], last["soft_edge"]) + 0.012:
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
    if len(drawings) < 2 or spec["id"] == "blink" or spec["contact"] == "free":
        return drawings, ms
    model = rife_paths()
    black, white = render_rife(drawings, spec["loop"], *model, cache)
    landmarks = [profile(f, canvas) for f in drawings]
    output, timing = [], []
    for i, (drawing, duration) in enumerate(zip(drawings, ms)):
        nxt = i + 1 if i + 1 < len(drawings) else (0 if spec["loop"] else None)
        output.append(drawing)
        subdivisions = min(SUBDIVISIONS, round(duration / TARGET_MS))
        previous = 0
        for step in range(1, subdivisions if nxt is not None else 0):
            index = round(step * SUBDIVISIONS / subdivisions)
            at = round(duration * index / SUBDIVISIONS)
            if at - previous < MIN_MS or duration - at < MIN_MS:
                continue
            offset = i * SUBDIVISIONS + index
            mid = recover((black[offset], white[offset]))
            if not acceptable(mid, landmarks[i], landmarks[nxt], canvas, limits, spec["contact"] == "planted"):
                continue
            if np.array_equal(mid, output[-1]) or np.array_equal(mid, drawings[nxt]):
                continue
            timing.append(at - previous)
            output.append(mid)
            previous = at
        timing.append(duration - previous)
    assert sum(timing) == sum(ms) and len(output) == len(timing)
    return output, timing
