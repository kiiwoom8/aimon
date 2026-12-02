"""Build an Aimon rig from the approved reference drawing and a ChatGPT parts sheet (docs/RIG.md).

  python -X utf8 tools/aimon_rig_build.py <species.json> <form> [--sheet parts-sheet.png] [--debug DIR]

Reads   assets/species/<line>/art/<form>/reference@4x.png      the approved stand drawing (4x canvas)
        assets/species/<line>/rig/<form>/source/parts-sheet.png  ChatGPT: every part apart, hidden areas drawn
Writes  assets/species/<line>/rig/<form>/rig.json, atlas.png, <form>.airg

Steps
1. Cut the sheet (flat white keyed out) into its parts, in the order the prompt asked for (PARTS).
2. Register every part onto the reference: scale, rotation and position that best overlay its colours on the
   reference's colours (palette classes, FFT correlation over a scale/rotation grid, then a local refine).
3. Give every reference pixel to the front-most part that covers it, snapped to the drawing's own outlines
   (a part's region grows through fill, never across a dark line), so a part carries its own outline and
   nothing of its neighbours.
4. Each part image = the reference's pixels where it is visible + the registered ChatGPT pixels where the
   reference hides it. The closed-eye face = the reference head with only the eye area from ChatGPT.
5. Bones from the part geometry (body plan quad_small), a skinned grid mesh per part, clips from
   tools/aimon_rig_motion.py, an atlas at 2x canvas; write rig.json and the AIRG binary.
"""

import argparse
import json
import math
import os
import struct
import sys

import numpy as np
from PIL import Image
from scipy import ndimage, signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aimon_key_white import key_white  # noqa: E402
import aimon_rig_motion  # noqa: E402

# Sheet order = the prompt's order (rig/<form>/source/prompt.txt).
PARTS = ["head", "head_closed", "ear_near", "ear_far", "ruff", "torso",
         "leg_fn", "leg_ff", "leg_hn", "leg_hf", "tail"]
# Back to front. A reference pixel belongs to the front-most part that covers it.
ORDER = ["tail", "leg_hf", "leg_ff", "torso", "leg_hn", "leg_fn", "ruff", "ear_far", "ear_near", "head"]
ATLAS_SCALE = 2          # atlas px per canvas px
WORK = 4                 # the reference@4x scale
OUTLINE_LUM = 90         # darker = an outline stroke


def load_rgba(path):
    return np.asarray(Image.open(path).convert("RGBA")).astype(np.float32)


def palette_classes(rgba, palette):
    """Index of the nearest palette colour per pixel, -1 where transparent."""
    rgb = rgba[..., :3]
    d = ((rgb[..., None, :] - palette[None, None, :, :]) ** 2).sum(-1)
    cls = d.argmin(-1)
    cls[rgba[..., 3] < 128] = -1
    return cls


def cut_sheet(path):
    sheet = np.asarray(Image.open(path).convert("RGB"))
    rgba = key_white(sheet).astype(np.float32)
    alpha = rgba[..., 3] > 16
    lab, n = ndimage.label(alpha)
    sizes = ndimage.sum(alpha, lab, range(1, n + 1))
    big = [i + 1 for i, s in enumerate(sizes) if s > alpha.size * 0.002]
    boxes = ndimage.find_objects(lab)
    comps = []
    for i in big:
        sl = boxes[i - 1]
        cy, cx = (sl[0].start + sl[0].stop) / 2, (sl[1].start + sl[1].stop) / 2
        comps.append([i, cy, cx])
    # small specks (a whisker end, a star) join the nearest big part
    for i in range(1, n + 1):
        if i in big:
            continue
        sl = boxes[i - 1]
        cy, cx = (sl[0].start + sl[0].stop) / 2, (sl[1].start + sl[1].stop) / 2
        j = min(comps, key=lambda c: (c[1] - cy) ** 2 + (c[2] - cx) ** 2)[0]
        lab[lab == i] = j
    # rows: cluster by centre y, then left to right
    comps.sort(key=lambda c: c[1])
    rows, cur = [], [comps[0]]
    for c in comps[1:]:
        if c[1] - cur[-1][1] > sheet.shape[0] * 0.12:
            rows.append(cur)
            cur = [c]
        else:
            cur.append(c)
    rows.append(cur)
    ordered = [c for r in rows for c in sorted(r, key=lambda c: c[2])]
    if len(ordered) != len(PARTS):
        raise SystemExit(f"sheet has {len(ordered)} parts, expected {len(PARTS)}")
    parts = {}
    for name, (i, _, _) in zip(PARTS, ordered):
        m = lab == i
        ys, xs = np.nonzero(m)
        y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
        img = rgba[y0:y1, x0:x1].copy()
        img[~m[y0:y1, x0:x1]] = 0
        parts[name] = img
    return parts


def warp(img, s, theta_deg, tx, ty, shape):
    """Place img (h, w, C) into an array of `shape` (H, W): scale s and rotate theta about the image centre,
    centre landing on (tx, ty). Bilinear."""
    h, w = img.shape[:2]
    th = math.radians(theta_deg)
    c, si = math.cos(th), math.sin(th)
    # output -> input: p_in = R^-1 (p_out - t) / s + centre_in
    H, W = shape
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    dx, dy = xx - tx, yy - ty
    ux = (c * dx + si * dy) / s + w / 2.0
    uy = (-si * dx + c * dy) / s + h / 2.0
    out = np.zeros((H, W, img.shape[2]), np.float32)
    for ch in range(img.shape[2]):
        out[..., ch] = ndimage.map_coordinates(img[..., ch], [uy, ux], order=1, mode="constant", cval=0.0)
    return out


def class_planes(cls, k):
    return np.stack([(cls == i).astype(np.float32) for i in range(k)])


# Where each part's centre may sit, as fractions of the character's bounding box (x from the left, y from the
# top), for quad_small drawn facing left. Keeps the search from matching blue to the wrong blue.
WINDOWS = {
    "head": (0.0, 0.0, 0.7, 0.62), "ear_near": (0.0, 0.0, 0.45, 0.38), "ear_far": (0.35, 0.0, 0.85, 0.42),
    "ruff": (0.1, 0.45, 0.6, 0.78), "torso": (0.2, 0.5, 0.85, 0.92), "leg_fn": (0.0, 0.62, 0.38, 1.0),
    "leg_ff": (0.25, 0.62, 0.6, 1.0), "leg_hn": (0.6, 0.62, 0.95, 1.0), "leg_hf": (0.45, 0.62, 0.75, 1.0),
    "tail": (0.55, 0.15, 1.0, 0.9),
}
# The end of a part that joins the body: its extension there (asked for in the prompt) is not part of the
# visible part in the reference. Legs: the top; tail: the end nearest the hips. Fraction of the part's length.
TRIM = {"leg_fn": 0.30, "leg_ff": 0.30, "leg_hn": 0.30, "leg_hf": 0.30, "tail": 0.10}
# The parts each part joins and lies under (body plan quad_small). Its hidden fill and colour extension go only
# under these, so a part that moves never shows its fill from under an unrelated part (a tail-coloured speck
# behind the ear), and every joint has the part behind under the front part's edge (no see-through crack).
JOINS = {"tail": ("torso", "leg_hn"), "leg_hf": ("torso", "leg_hn"), "leg_ff": ("torso", "leg_fn", "ruff"),
         "torso": ("ruff", "head", "leg_fn", "leg_hn"), "ear_far": ("head",), "ear_near": ("head",),
         "ruff": ("head",)}
LIMBS = {"leg_fn": True, "leg_hn": True, "leg_ff": False, "leg_hf": False}  # True: in front of the torso
EXTEND = 40              # 4x px a part's own colour reaches under the parts it joins
FEATHER = 5              # 4x px: soft edge where a part is cut through flat fill (no outline)


EDGE_W = 1.0             # weight of outline alignment against colour agreement
OCC_W = 1.0              # penalty for covering a part already placed (two legs on one leg)


def part_outline(p):
    lum = p[..., :3].mean(-1)
    return ((lum < OUTLINE_LUM) & (p[..., 3] > 128)).astype(np.float32)


def outline_proximity(ref_rgba, sigma=3.0):
    """1 on the reference's outlines, falling off over ~sigma 4x px: where a registered part's outline should lie."""
    d = ndimage.distance_transform_edt(~outline_mask(ref_rgba))
    return np.exp(-(d ** 2) / (2 * sigma ** 2)).astype(np.float32)


def register(part, ref_cls, ref_alpha, palette, s_range, theta_range, window, prox, occ, down=4):
    """Best (s, theta, cx, cy) in reference@4x px (part centre). Coarse FFT search at 1/down, centre limited to
    `window` (x0, y0, x1, y1 in 4x px). Score per part pixel: colour agreement, minus background covered,
    minus parts already placed (occ), plus how well the part's outline lies on the reference's outlines."""
    k = len(palette)
    ref_planes = class_planes(ref_cls[::down, ::down], k)
    bg = (ref_alpha[::down, ::down] < 0.5).astype(np.float32)
    prox_s = ndimage.zoom(prox, 1.0 / down, order=1)[:bg.shape[0], :bg.shape[1]]
    occ_s = occ[::down, ::down].astype(np.float32)
    best = None
    for s in s_range:
        for th in theta_range:
            ps = s / down
            hh, ww = part.shape[:2]
            size = int(max(hh, ww) * ps * 1.5) + 4
            p = warp(part, ps, th, size / 2.0, size / 2.0, (size, size))
            pplanes = class_planes(palette_classes(p, palette), k)
            palpha = (p[..., 3] > 128).astype(np.float32)
            pline = part_outline(p)
            area, nline = palpha.sum(), max(pline.sum(), 1.0)
            if area < 4:
                continue
            score = np.zeros((ref_planes.shape[1] + size - 1, ref_planes.shape[2] + size - 1), np.float32)
            for i in range(k):
                if pplanes[i].any():
                    score += signal.fftconvolve(ref_planes[i], pplanes[i][::-1, ::-1], mode="full")
            score -= 1.5 * signal.fftconvolve(bg, palpha[::-1, ::-1], mode="full")
            if occ_s.any():
                score -= OCC_W * signal.fftconvolve(occ_s, palpha[::-1, ::-1], mode="full")
            score /= area
            score += EDGE_W * signal.fftconvolve(prox_s, pline[::-1, ::-1], mode="full") / nline
            iy_c = (np.arange(score.shape[0]) - size + 1 + size / 2.0) * down
            ix_c = (np.arange(score.shape[1]) - size + 1 + size / 2.0) * down
            score[~((iy_c >= window[1]) & (iy_c <= window[3])), :] = -1e9
            score[:, ~((ix_c >= window[0]) & (ix_c <= window[2]))] = -1e9
            iy, ix = np.unravel_index(score.argmax(), score.shape)
            if best is None or score[iy, ix] > best[0]:
                best = (score[iy, ix], s, th, ix_c[ix], iy_c[iy])
    return best


def refine(part, ref_rgba, ref_cls, palette, start, prox, occ, steps=40, down=2):
    """Local refine at 1/down of the same score as register."""
    small_cls = ref_cls[::down, ::down]
    bg = ref_rgba[::down, ::down, 3] < 128
    prox_s = prox[::down, ::down]
    occ_s = occ[::down, ::down]

    def score(prm):
        s, th, tx, ty = prm
        p = warp(part, s / down, th, tx / down, ty / down, small_cls.shape)
        pa = p[..., 3] > 128
        n = pa.sum()
        if n < 10:
            return -1e9
        pc = palette_classes(p, palette)
        agree = ((pc == small_cls) & pa).sum()
        spill = (pa & bg).sum()
        over = (pa & occ_s).sum()
        pline = part_outline(p) > 0
        edge = prox_s[pline].mean() if pline.any() else 0.0
        return (agree - 1.5 * spill - OCC_W * over) / n + EDGE_W * edge

    cur = list(start)
    cur_s = score(cur)
    deltas = [0.03, 2.0, 4.0, 4.0]
    for _ in range(steps):
        improved = False
        for i in range(4):
            for sign in (1, -1):
                cand = list(cur)
                cand[i] += sign * deltas[i]
                v = score(cand)
                if v > cur_s:
                    cur, cur_s, improved = cand, v, True
        if not improved:
            deltas = [d * 0.5 for d in deltas]
            if deltas[2] < 0.5:
                break
    return cur, cur_s


def outline_mask(ref_rgba):
    lum = ref_rgba[..., :3].mean(-1)
    return (lum < OUTLINE_LUM) & (ref_rgba[..., 3] > 128)


def snap_region(claim, ref_rgba, band=6):
    """Grow the claimed area through fill only (never across an outline), inside claim dilated by `band`;
    then add the outline pixels that border it."""
    outline = outline_mask(ref_rgba)
    seed = ndimage.binary_erosion(claim, iterations=band)
    limit = ndimage.binary_dilation(claim, iterations=band) & ~outline & (ref_rgba[..., 3] > 8)
    grown = ndimage.binary_propagation(seed & limit, mask=limit) | seed
    edge = ndimage.binary_dilation(grown, iterations=5) & outline & ndimage.binary_dilation(claim, iterations=band)
    return grown | edge


def trim_joint(name, m, hips_xy):
    """Drop the extension at the end of `m` that joins the body (TRIM)."""
    if name not in TRIM or not m.any():
        return m
    ys, xs = np.nonzero(m)
    if name.startswith("leg"):
        top, bot = ys.min(), ys.max()
        cut = top + (bot - top) * TRIM[name]
        out = m.copy()
        out[: int(cut), :] = False
        return out
    # tail: geodesic distance from the end nearest the hips
    geo = geodesic(m, hips_xy)
    return m & (geo > np.nanmax(np.where(m, geo, np.nan)) * TRIM[name])


def geodesic(m, near_xy):
    from collections import deque
    ys, xs = np.nonzero(m)
    i = np.argmin(np.hypot(xs - near_xy[0], ys - near_xy[1]))
    base = (ys[i], xs[i])
    geo = np.full(m.shape, np.inf)
    geo[base] = 0
    q = deque([base])
    H, W = m.shape
    while q:
        y, x = q.popleft()
        g = geo[y, x]
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                ny, nx = y + dy, x + dx
                if 0 <= ny < H and 0 <= nx < W and m[ny, nx] and geo[ny, nx] == np.inf:
                    geo[ny, nx] = g + (1.4142 if dx and dy else 1.0)
                    q.append((ny, nx))
    return geo


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--sheet")
    ap.add_argument("--debug")
    a = ap.parse_args()

    root = os.path.dirname(os.path.abspath(a.species))
    spec = json.load(open(a.species, encoding="utf8"))
    form = next(f for f in spec["forms"] if f["id"] == a.form)
    palette = np.array([[int(c[i:i + 2], 16) for i in (1, 3, 5)] for c in form["palette"]], np.float32)
    canvas_w, canvas_h = form["canvas"]
    pivot = form["pivot"]
    rig_dir = os.path.join(root, "rig", a.form)
    sheet = a.sheet or os.path.join(rig_dir, "source", "parts-sheet.png")
    ref = load_rgba(os.path.join(root, "art", a.form, "reference@4x.png"))
    H, W = ref.shape[:2]
    ref_cls = palette_classes(ref, palette)
    ref_alpha = ref[..., 3] / 255.0
    ref_on = ref[..., 3] > 8
    dbg = a.debug
    if dbg:
        os.makedirs(dbg, exist_ok=True)

    parts = cut_sheet(sheet)
    ys, xs = np.nonzero(ref[..., 3] > 128)
    cb = (xs.min(), ys.min(), xs.max(), ys.max())

    def window(n):
        f0, g0, f1, g1 = WINDOWS[n]
        return (cb[0] + (cb[2] - cb[0]) * f0, cb[1] + (cb[3] - cb[1]) * g0,
                cb[0] + (cb[2] - cb[0]) * f1, cb[1] + (cb[3] - cb[1]) * g1)

    # 1. register: the head sets the sheet-to-reference scale, every part searches near it
    prox = outline_proximity(ref)
    occ = np.zeros((H, W), bool)
    head_fit = register(parts["head"], ref_cls, ref_alpha, palette, np.linspace(0.3, 1.2, 19), [0.0], window("head"),
                        prox, occ)
    s0 = head_fit[1]
    placed = {}
    for name in PARTS:
        if name == "head_closed":
            continue
        thetas = [0.0] if name in ("head", "torso", "ruff") else list(range(-24, 25, 6))
        fit = register(parts[name], ref_cls, ref_alpha, palette, np.linspace(s0 * 0.6, s0 * 1.3, 15), thetas,
                       window(name), prox, occ)
        prm, sc = refine(parts[name], ref, ref_cls, palette, fit[1:], prox, occ)
        placed[name] = prm
        if name.startswith("leg"):  # legs must not stack on one leg
            occ |= trim_joint(name, warp(parts[name], *prm, (H, W))[..., 3] > 100, (0, 0))
        print(f"  {name:10s} s={prm[0]:.3f} rot={prm[1]:+.1f} at ({prm[2]:.0f},{prm[3]:.0f}) score {sc:.2f}")
    placed["head_closed"] = list(placed["head"])
    warped = {n: warp(parts[n], *placed[n], (H, W)) for n in PARTS}
    wm = {n: warped[n][..., 3] > 100 for n in PARTS}

    # 2. regions of the reference, front part first. The torso is what is left of the body.
    tb = np.nonzero(wm["torso"])
    hips_guess = (np.percentile(tb[1], 80), np.percentile(tb[0], 40)) if tb[0].size else (cb[2], cb[3])
    taken = np.zeros((H, W), bool)
    region = {}
    # Ears claim before the head (they are drawn behind it), but only outside the head's own shape, so the
    # ear's outline at its base stays with the ear instead of being left on the head when the ear moves.
    head_core = ndimage.binary_erosion(wm["head"], iterations=8)
    for name in ["ear_near", "ear_far", "head", "ruff", "leg_fn", "leg_hn", "leg_ff", "leg_hf", "tail"]:
        claim = trim_joint(name, wm[name], hips_guess) & ref_on & ~taken
        if name.startswith("ear"):
            claim &= ~head_core
        reg = snap_region(claim, ref) & ~taken
        region[name] = reg
        taken |= reg
    region["torso"] = ref_on & ~taken
    # specks the torso got that are not connected to its main body go to their nearest neighbour part
    lab, n = ndimage.label(region["torso"])
    if n > 1:
        sizes = ndimage.sum(region["torso"], lab, range(1, n + 1))
        keep = 1 + int(np.argmax(sizes))
        stray = region["torso"] & (lab != keep)
        region["torso"] &= lab == keep
        idx = np.full((H, W), -1, np.int32)
        for i, nm in enumerate(ORDER):
            idx[region[nm]] = i
        _, (iy, ix) = ndimage.distance_transform_edt(idx < 0, return_indices=True)
        near = idx[iy, ix]
        for i, nm in enumerate(ORDER):
            region[nm] |= stray & (near == i)

    # 3. part images on the 4x canvas. Hidden fill (ChatGPT pixels) only where a part in front covers it at
    # rest, so the rest pose is the reference exactly; outside the ChatGPT part, the part's own fill colour is
    # extended a short way under the parts in front so a small move never opens a hole.
    outline = outline_mask(ref)
    layers = {}
    for i, name in enumerate(ORDER):
        front = np.zeros((H, W), bool)       # the parts this one joins and lies under (JOINS)
        for nm in JOINS.get(name, ()):
            front |= region[nm]
        w = warped[name]
        ov = region[name] & wm[name] & ~outline
        gain = np.ones(3, np.float32)
        if ov.sum() > 50:
            gain = np.clip((ref[ov][:, :3].mean(0) + 1) / (w[ov][:, :3].mean(0) + 1), 0.85, 1.15)
        fill = w.copy()
        fill[..., :3] = np.clip(fill[..., :3] * gain, 0, 255)
        img = np.zeros((H, W, 4), np.float32)
        if name in LIMBS:
            # limbs overlap each other in the reference, so cut from it they would carry their neighbours:
            # take the clean ChatGPT drawing, fitted in place. A limb in front of the torso fades in from the
            # top of its joint extension, so its rounded top never draws an outline across the body.
            img = fill * (w[..., 3:4] > 0)
            if LIMBS[name]:
                ys_, xs_ = np.nonzero(wm[name])
                top, bot = ys_.min(), ys_.max()
                t = (np.arange(H, dtype=np.float32)[:, None] - top) / max(bot - top, 1)
                fade = np.clip((t - 0.06) / (TRIM[name] - 0.06), 0, 1)
                fade = fade * fade * (3 - 2 * fade)
                img[..., 3] *= np.broadcast_to(fade, (H, W))
            layers[name] = img
            continue
        hidden = wm[name] & front & ~region[name]
        img[hidden] = fill[hidden]
        img[hidden, 3] = 255
        # extension of the part's own non-outline colour (nearest visible pixel), 24 px under the front parts
        own = region[name] & ~outline
        if own.any():
            ext = ndimage.binary_dilation(region[name], iterations=EXTEND) & front & ~region[name] & ~hidden
            _, (iy, ix) = ndimage.distance_transform_edt(~own, return_indices=True)
            img[ext] = ref[iy[ext], ix[ext]]
            img[ext, 3] = 255
        img[region[name]] = ref[region[name]]
        # soft edge where this part meets a part behind it through flat fill (no outline): the part behind
        # has the same colour there, so the cut never shows as a hard line when the part moves
        behind = np.zeros((H, W), bool)
        for nm in ORDER[:i]:
            behind |= region[nm]
        cut = region[name] & ndimage.binary_dilation(behind, iterations=1) & ~outline
        if cut.any():
            d = ndimage.distance_transform_edt(~cut)
            soft = region[name] & (d < FEATHER) & ~outline
            ramp = np.clip((d[soft] + 1.0) / (FEATHER + 1.0), 0, 1)
            img[soft, 3] = img[soft, 3] * ramp
        layers[name] = img
    # closed eyes: the reference head, the eye area from ChatGPT's closed head
    amber = list(form["palette"]).index("#e8a33d")
    eyes = (ref_cls == amber) & region["head"]
    eyes = ndimage.binary_dilation(ndimage.binary_closing(eyes, iterations=4), iterations=10) & region["head"]
    closed = layers["head"].copy()
    wc = warped["head_closed"]
    ok = eyes & (wc[..., 3] > 128)
    closed[ok] = wc[ok]
    layers["head_closed"] = closed

    if dbg:
        cols = [(230, 25, 75), (60, 180, 75), (255, 225, 25), (0, 130, 200), (245, 130, 48), (145, 30, 180),
                (70, 240, 240), (240, 50, 230), (210, 245, 60), (250, 190, 212)]
        vis = np.full((H, W, 3), 255.0)
        for nm, c in zip(ORDER, cols):
            vis[region[nm]] = np.array(c) * 0.6 + ref[region[nm]][:, :3] * 0.4
        Image.fromarray(vis.astype(np.uint8)).save(os.path.join(dbg, "regions.png"))
        for nm, img in layers.items():
            Image.fromarray(img.astype(np.uint8)).save(os.path.join(dbg, f"part_{nm}.png"))
        # rest composite must equal the reference
        comp = np.zeros((H, W, 4), np.float32)
        for nm in ORDER:
            L = layers[nm]
            al = L[..., 3:4] / 255.0
            comp[..., :3] = L[..., :3] * al + comp[..., :3] * (1 - al)
            comp[..., 3:4] = 255 * al + comp[..., 3:4] * (1 - al)
        err = np.abs(comp[..., :3] - ref[..., :3])[ref[..., 3] > 200].mean()
        print(f"  rest composite vs reference: mean colour error {err:.2f}/255")
        Image.fromarray(comp.astype(np.uint8)).save(os.path.join(dbg, "rest.png"))

    # 4. bones (world positions in 4x px)
    def bbox(m):
        ys, xs = np.nonzero(m)
        return xs.min(), ys.min(), xs.max(), ys.max()

    def mask(n):
        return layers[n][..., 3] > 100

    tor = bbox(region["torso"] | region["leg_fn"] | region["leg_hn"])
    tx0, ty0, tx1, ty1 = bbox(mask("torso"))
    b = {}
    b["root"] = (pivot[0] * WORK, pivot[1] * WORK)
    ty_mid = ty0 + (ty1 - ty0) * 0.45
    b["hips"] = (tx0 + (tx1 - tx0) * 0.75, ty_mid)
    b["spine"] = (tx0 + (tx1 - tx0) * 0.5, ty_mid)
    b["chest"] = (tx0 + (tx1 - tx0) * 0.25, ty_mid)
    rx0, ry0, rx1, ry1 = bbox(mask("ruff"))
    b["neck"] = ((rx0 + rx1) / 2, (ry0 + ry1) / 2)
    hx0, hy0, hx1, hy1 = bbox(region["head"])
    b["head"] = ((hx0 + hx1) / 2, hy1 - (hy1 - hy0) * 0.12)

    def ear_base(n):
        m = mask(n)
        hc = np.array([(hx0 + hx1) / 2, (hy0 + hy1) / 2])
        ys, xs = np.nonzero(m)
        d = np.hypot(xs - hc[0], ys - hc[1])
        near = d < np.percentile(d, 12)
        return (xs[near].mean(), ys[near].mean())
    b["ear_near"] = ear_base("ear_near")
    b["ear_far"] = ear_base("ear_far")

    legs = {}
    for leg in ("leg_fn", "leg_ff", "leg_hn", "leg_hf"):
        m = mask(leg)
        ys, xs = np.nonzero(m)
        top, bot = ys.min(), ys.max()
        L = bot - top
        def cx_at(y):
            row = xs[np.abs(ys - y) < 3]
            return row.mean() if row.size else xs.mean()
        up = (cx_at(top + L * 0.15), top + L * 0.15)
        lo = (cx_at(top + L * 0.58), top + L * 0.58)
        b[leg + "_up"], b[leg + "_lo"] = up, lo
        legs[leg] = (up, lo, (cx_at(bot - 4), bot))

    # tail chain: geodesic distance from the end nearest the hips, along the tail's largest piece
    lab_t, nt = ndimage.label(mask("tail"))
    tm = lab_t == (1 + int(np.argmax(ndimage.sum(lab_t > 0, lab_t, range(1, nt + 1)))))
    geo = geodesic(tm, b["hips"])
    fin = tm & np.isfinite(geo)
    gmax = geo[fin].max()
    chain = []
    for i in range(5):
        lv = gmax * (0.06 + 0.88 * i / 4)
        band = fin & (np.abs(geo - lv) < gmax * 0.06)
        yy, xx = np.nonzero(band)
        chain.append((xx.mean(), yy.mean()))
    for i in range(4):
        b[f"tail{i + 1}"] = chain[i]
    tail_end = chain[4]

    parent = {"root": None, "hips": "root", "spine": "hips", "chest": "spine", "neck": "chest", "head": "neck",
              "ear_near": "head", "ear_far": "head",
              "leg_fn_up": "chest", "leg_fn_lo": "leg_fn_up", "leg_ff_up": "chest", "leg_ff_lo": "leg_ff_up",
              "leg_hn_up": "hips", "leg_hn_lo": "leg_hn_up", "leg_hf_up": "hips", "leg_hf_lo": "leg_hf_up",
              "tail1": "hips", "tail2": "tail1", "tail3": "tail2", "tail4": "tail3"}
    spring = {"ear_near": (180, 14), "ear_far": (180, 14), "tail1": (90, 10), "tail2": (70, 8), "tail3": (60, 7),
              "tail4": (50, 6)}
    bone_names = list(parent)
    bones = []
    for n in bone_names:
        x, y = b[n]
        p = parent[n]
        px, py = (0.0, 0.0) if p is None else b[p]
        k, d = spring.get(n, (0, 0))
        bones.append({"name": n, "parent": p, "x": round((x - px) / WORK, 3), "y": round((y - py) / WORK, 3),
                      "world": [round(x / WORK, 3), round(y / WORK, 3)], "spring": [k, d]})

    # 5. meshes: a grid over each part, skinned to its bones
    seg_end = {"head": None}
    part_bones = {
        "head": ["head"], "head_closed": ["head"], "ear_near": ["ear_near"], "ear_far": ["ear_far"],
        "ruff": ["neck"], "torso": ["hips", "spine", "chest"], "tail": ["tail1", "tail2", "tail3", "tail4"],
    }
    for leg in legs:
        part_bones[leg] = [leg + "_up", leg + "_lo"]

    def segments(names):
        segs = []
        for n in names:
            a0 = np.array(b[n])
            kids = [c for c in names if parent.get(c) == n]
            if kids:
                a1 = np.array(b[kids[0]])
            elif n in ("leg_fn_lo", "leg_ff_lo", "leg_hn_lo", "leg_hf_lo"):
                a1 = np.array(legs[n[:-3]][2])
            elif n == "tail4":
                a1 = np.array(tail_end)
            elif n in ("hips", "spine", "chest"):
                a1 = a0 + np.array([1e-3, 0.0])
            else:
                a1 = a0 + np.array([0.0, -1e-3])
            segs.append((a0, a1))
        return segs

    def weights_for(pts, names):
        if len(names) == 1:
            return [(names[0], None, 1.0)] * len(pts)
        segs = segments(names)
        if names == ["hips", "spine", "chest"]:
            # torso: by x across chest -> spine -> hips
            xs_ = [b[n][0] for n in names]
            out = []
            for x, _ in pts:
                order = np.argsort(np.abs(np.array(xs_) - x))
                i0, i1 = order[0], order[1]
                d0, d1 = abs(xs_[i0] - x), abs(xs_[i1] - x)
                w0 = d1 / (d0 + d1 + 1e-6)
                out.append((names[i0], names[i1], float(np.clip(w0, 0, 1))))
            return out
        out = []
        for p in pts:
            p = np.array(p)
            ds = []
            for (a0, a1) in segs:
                v = a1 - a0
                t = np.clip(np.dot(p - a0, v) / (np.dot(v, v) + 1e-9), 0, 1)
                ds.append(np.linalg.norm(p - (a0 + t * v)))
            ds = np.array(ds)
            order = np.argsort(ds)
            i0, i1 = order[0], order[1]
            w = 1.0 / (ds[[i0, i1]] ** 2 + 30.0)
            w0 = w[0] / w.sum()
            out.append((names[i0], names[i1], float(w0)))
        return out

    # atlas: shelf-pack every part's bbox at ATLAS_SCALE
    order_slots = ["tail", "leg_hf", "leg_ff", "torso", "leg_hn", "leg_fn", "ruff", "ear_far", "ear_near", "face"]
    attach_list = [("tail", "tail"), ("leg_hf", "leg_hf"), ("leg_ff", "leg_ff"), ("torso", "torso"),
                   ("leg_hn", "leg_hn"), ("leg_fn", "leg_fn"), ("ruff", "ruff"), ("ear_far", "ear_far"),
                   ("ear_near", "ear_near"), ("head", "face"), ("head_closed", "face")]
    f = ATLAS_SCALE / WORK
    def cell_of(n):  # 4x px per grid cell: rigid parts need few triangles, bending parts rows enough to bend
        return 20 if (n.startswith("leg") or n == "tail") else 28 if n == "torso" else 40

    # each crop spans its whole mesh grid (the mesh's edge cells reach past the drawing), from a padded layer,
    # so no triangle ever samples a neighbour's pixels in the atlas
    PAD = 64
    crops = {}
    for n, _ in attach_list:
        m = layers[n][..., 3] > 0
        x0, y0, x1, y1 = bbox(m)
        cell = cell_of(n)
        x0, y0 = x0 - 4, y0 - 4
        x1 = x0 + int(math.ceil((x1 + 5 - x0) / cell)) * cell
        y1 = y0 + int(math.ceil((y1 + 5 - y0) / cell)) * cell
        padded = np.zeros((H + 2 * PAD, W + 2 * PAD, 4), np.float32)
        padded[PAD:PAD + H, PAD:PAD + W] = layers[n]
        crop = Image.fromarray(padded[y0 + PAD:y1 + PAD, x0 + PAD:x1 + PAD].astype(np.uint8))
        cw, ch = round((x1 - x0) * f), round((y1 - y0) * f)
        crops[n] = (x0, y0, x1, y1, crop.resize((cw, ch), Image.LANCZOS))
    AW = 1024
    xcur = ycur = rowh = 0
    pos = {}
    for n, _ in sorted(attach_list, key=lambda t: -crops[t[0]][4].size[1]):
        im = crops[n][4]
        if xcur + im.size[0] + 4 > AW:
            xcur, ycur, rowh = 0, ycur + rowh + 4, 0
        pos[n] = (xcur, ycur)
        xcur += im.size[0] + 4
        rowh = max(rowh, im.size[1])
    AH = ycur + rowh + 2
    atlas = Image.new("RGBA", (AW, AH), (0, 0, 0, 0))
    for n in pos:
        atlas.paste(crops[n][4], pos[n])

    attachments = []
    for n, slot in attach_list:
        x0, y0, x1, y1, im = crops[n]
        m = layers[n][..., 3] > 0
        cell = cell_of(n)
        gx = np.arange(x0, x1 + 1, cell)
        gy = np.arange(y0, y1 + 1, cell)
        vid = {}
        verts = []
        tris = []
        mm = ndimage.binary_dilation(m, iterations=3)
        for j in range(len(gy) - 1):
            for i in range(len(gx) - 1):
                ya, yb = max(gy[j], 0), min(gy[j + 1], H)
                xa, xb = max(gx[i], 0), min(gx[i + 1], W)
                if not mm[ya:yb, xa:xb].any():
                    continue
                corners = [(i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)]
                ids = []
                for (ci, cj) in corners:
                    if (ci, cj) not in vid:
                        vid[(ci, cj)] = len(verts)
                        verts.append((float(gx[ci]), float(gy[cj])))
                    ids.append(vid[(ci, cj)])
                tris.append((ids[0], ids[1], ids[2]))
                tris.append((ids[0], ids[2], ids[3]))
        wts = weights_for(verts, part_bones[n])
        ax, ay = pos[n]
        vlist = []
        for (x, y), (b0, b1, w0) in zip(verts, wts):
            u = ax + (x - x0) * f
            v = ay + (y - y0) * f
            if b1 is None or w0 >= 0.999:
                vlist.append([round(x / WORK, 3), round(y / WORK, 3), round(u, 3), round(v, 3), b0, None, 1.0])
            else:
                vlist.append([round(x / WORK, 3), round(y / WORK, 3), round(u, 3), round(v, 3), b0, b1, round(w0, 4)])
        attachments.append({"name": n, "slot": slot, "verts": vlist, "tris": tris})

    clips = aimon_rig_motion.clips(form["body_height"])
    rig = {"about": "Aimon rig (docs/RIG.md); built by tools/aimon_rig_build.py from reference@4x.png and the "
                    "ChatGPT parts sheet", "form": a.form, "body_plan": "quad_small",
           "canvas": [canvas_w, canvas_h], "pivot": pivot, "atlas": "atlas.png", "atlas_scale": ATLAS_SCALE,
           "bones": bones,
           "slots": [{"name": s, "default": ("head" if s == "face" else s)} for s in order_slots],
           "attachments": attachments, "clips": clips}
    os.makedirs(rig_dir, exist_ok=True)
    atlas.save(os.path.join(rig_dir, "atlas.png"))
    with open(os.path.join(rig_dir, "rig.json"), "w", encoding="utf8") as fh:
        json.dump(rig, fh, ensure_ascii=False, separators=(",", ":"))
    write_airg(rig, atlas, os.path.join(rig_dir, a.form + ".airg"))
    print(f"rig: {len(bones)} bones, {len(attachments)} attachments, "
          f"{sum(len(x['tris']) for x in attachments)} triangles, atlas {AW}x{AH}, clips {list(clips)}")


KINDS = {"rot": 0, "tx": 1, "ty": 2, "sx": 3, "sy": 4, "attachment": 5, "root_tx": 6, "root_ty": 7}


def name24(s):
    b = s.encode("utf8")[:23]
    return b + b"\0" * (24 - len(b))


def write_airg(rig, atlas, path):
    bones = rig["bones"]
    bidx = {bn["name"]: i for i, bn in enumerate(bones)}
    slots = rig["slots"]
    sidx = {s["name"]: i for i, s in enumerate(slots)}
    atts = rig["attachments"]
    # attachment index within the file, and per slot default
    aidx = {a["name"]: i for i, a in enumerate(atts)}
    out = bytearray()
    out += b"AIRG" + struct.pack("<I", 1)
    out += struct.pack("<II", *rig["canvas"]) + struct.pack("<ff", *rig["pivot"])
    a = np.asarray(atlas.convert("RGBA")).astype(np.float32)
    al = a[..., 3:4] / 255.0
    pm = np.concatenate([a[..., 2:3] * al, a[..., 1:2] * al, a[..., 0:1] * al, a[..., 3:4]], -1)
    out += struct.pack("<II", atlas.size[0], atlas.size[1]) + np.round(pm).astype(np.uint8).tobytes()
    out += struct.pack("<I", len(bones))
    for bn in bones:
        p = -1 if bn["parent"] is None else bidx[bn["parent"]]
        out += name24(bn["name"]) + struct.pack("<i", p)
        out += struct.pack("<fffff", bn["x"], bn["y"], 0.0, 1.0, 1.0) + struct.pack("<ff", *bn["spring"])
    out += struct.pack("<I", len(slots))
    for s in slots:
        out += name24(s["name"]) + struct.pack("<i", aidx.get(s["default"], -1))
    out += struct.pack("<I", len(atts))
    for at in atts:
        out += name24(at["name"]) + struct.pack("<i", sidx[at["slot"]])
        out += struct.pack("<I", len(at["verts"]))
        for x, y, u, v, b0, b1, w0 in at["verts"]:
            out += struct.pack("<ffffiiff", x, y, u, v, bidx[b0], -1 if b1 is None else bidx[b1], w0,
                               0.0 if b1 is None else 1.0 - w0)
        out += struct.pack("<I", len(at["tris"]))
        for t in at["tris"]:
            out += struct.pack("<HHH", *t)
    clips = rig["clips"]
    out += struct.pack("<I", len(clips))
    for name, c in clips.items():
        out += name24(name) + struct.pack("<fI", c["duration"], 1 if c["loop"] else 0)
        tracks = []
        for t in c["tracks"]:
            if "slot" in t:
                if t["slot"] not in sidx:
                    continue
                # attachment values in clips are 0 = open face, 1 = closed face (slot-local) -> file index
                slot_atts = [i for i, at in enumerate(atts) if at["slot"] == t["slot"]]
                keys = [[k[0], float(slot_atts[int(k[1])]), k[2]] for k in t["keys"]]
                tracks.append((KINDS[t["kind"]], sidx[t["slot"]], keys))
            else:
                if t["bone"] not in bidx:
                    continue
                tracks.append((KINDS[t["kind"]], bidx[t["bone"]], t["keys"]))
        out += struct.pack("<I", len(tracks))
        for kind, target, keys in tracks:
            out += struct.pack("<B3xiI", kind, target, len(keys))
            for t_, v_, ip in keys:
                out += struct.pack("<ffI", t_, v_, ip)
    with open(path, "wb") as fh:
        fh.write(out)


if __name__ == "__main__":
    main()
