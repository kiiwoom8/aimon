"""Concept drawings of the Nyamo line (an original Aimon design, docs/SPECIES.md 1).

Draws every form's stand pose from shared parts (the family look), fits it to the form's canvas, pivot and
body_height (species.json), and writes:
  concept/<form>.svg               the editable vector, 4x canvas
  art/<form>/reference.png         1x canvas, the identity/scale reference the checker and the art briefs use
  art/<form>/reference@4x.png      4x, to attach to GPT Image prompts
  concept/lineup.png               the whole line side by side, with names, stages and evolution arrows

  python assets/species/nyamo/concept/draw.py            (needs Chrome or Edge for the SVG rendering)

These are code-drawn GUIDES, not art (Kim, 2026-12-01: "your image generation is terrible. always use chatgpt and
gemini for that"): they fix each form's proportions, colours, canvas and pivot for the prompts and keep the checker
working until Kim approves ChatGPT / Gemini renders (art/<form>/brief.md), which then replace reference*.png. Never
attach these guides to an image prompt.
"""

import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
LINE = HERE.parent
SCALE = 4   # drawn at 4x (docs/ANIMATION.md 2)

# ----------------------------------------------------------------------------------------------- forms
# Every length is in design units (the stand pose is about 100 units tall before fitting); x grows to the
# right, y grows downwards, the ground is y = 0, the pivot x = 0. She faces the viewer's left.
FAMILY = dict(line="#22313a", cream="#f4ebdd", ear_in="#f6b59b", mark="#f2c94c", eye="#e8a33d",
              pupil="#1d1a24", nose="#c97a74", blush="#f3a89b")

FORMS = {
    # stage 0: the egg, cream shell with a twilight band and star specks
    "nyamo-egg": dict(kind="egg", fur="#3e6e7e", shade="#2c5260"),
    # stage 1: a round fluffball with big ears and a crescent tail nub
    "nyamong": dict(kind="baby", fur="#4a7f8f", shade="#335f6d"),
    # stage 2 (the pet on screen): a round kitten, big head, stubby legs
    "nyamo": dict(fur="#3e6e7e", shade="#2c5260", head=1.0, head_r=27, body_l=24, body_h=16, leg=9, leg_w=8.5,
                  ear=1.0, ear_round=0.55, ruff=1.0, tail="crescent", tail_len=1.0, cheek_stars=3, socks=True),
    # stage 3a (str/vit): sturdier, longer legs, a full-moon disc on the chest, notched ears, gold paw crescents
    "dalmaru": dict(fur="#355f6e", shade="#26444f", cream="#f1e6d2", head=0.86, head_r=24, body_l=31, body_h=18,
                    leg=17, leg_w=10.5, ear=1.0, ear_round=0.4, ear_notch=True, ruff=1.25, chest_plate=True,
                    paw_marks=True, tail="crescent_big", tail_len=1.0, socks=True),
    # stage 3b (agi/int): slender, long legs and tail, the tuft opens into a double crescent, stars along the back
    "byeolnyang": dict(fur="#33557f", shade="#243d5e", mark="#f7e08a", head=0.82, head_r=22.5, body_l=30, body_h=14.5,
                       leg=19, leg_w=7.5, ear=1.18, ear_round=0.3, ruff=0.85, tail="double_crescent", tail_len=1.35,
                       back_stars=4, cheek_stars=3, eye_star=True, socks=True),
    # stage 4a: big guardian, moonstone plates on shoulders and back
    "dalbawi": dict(fur="#2f5563", shade="#203c46", cream="#efe3cc", head=0.76, head_r=23, body_l=38, body_h=21,
                    leg=22, leg_w=12.5, ear=0.95, ear_round=0.35, ear_notch=True, ruff=1.45, chest_plate=True,
                    paw_marks=True, plates=3, plate="#b9c7d3", tail="crescent_big", tail_len=1.05, socks=True),
    # stage 4b: elegant star cat, a long ribbon tail with a star veil
    "eunhanyang": dict(fur="#2c4a78", shade="#1f3559", mark="#f7e08a", head=0.74, head_r=21, body_l=36, body_h=15.5,
                       leg=24, leg_w=8.5, ear=1.25, ear_round=0.25, ruff=0.95, tail="ribbon", tail_len=1.6,
                       back_stars=6, cheek_stars=3, eye_star=True, forehead_star=True, socks=True),
    # stage 5a: apex guardian, a floating crescent halo, a mane-like ruff, moonstone armour
    "wolgung": dict(fur="#2a4d5a", shade="#1c3640", cream="#efe3cc", mark="#f5d36a", head=0.72, head_r=24,
                    body_l=42, body_h=22, leg=26, leg_w=13.5, ear=1.0, ear_round=0.3, ear_notch=True, ruff=1.8,
                    chest_plate=True, paw_marks=True, plates=4, plate="#c3d0db", halo=True,
                    tail="crescent_big", tail_len=1.15, socks=True),
    # stage 5b: apex star cat, a comet tail sweeping over her back, a constellation on her flank
    "byeolbada": dict(fur="#26406b", shade="#1a2d4d", mark="#f9e79f", head=0.7, head_r=21, body_l=40, body_h=16,
                      leg=27, leg_w=9, ear=1.3, ear_round=0.2, ruff=1.1, tail="comet", tail_len=1.9, back_stars=7,
                      constellation=True, cheek_stars=3, eye_star=True, forehead_star=True, socks=True),
}


def P(x, y):
    return f"{x:.2f},{y:.2f}"


def star_path(cx, cy, r, points=4, inner=0.42, rot=-90):
    pts = []
    for i in range(points * 2):
        rr = r if i % 2 == 0 else r * inner
        a = math.radians(rot + i * 180 / points)
        pts.append(P(cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return "M" + " L".join(pts) + " Z"


def crescent_path(cx, cy, r1, r2, d, rot):
    """The part of circle (r1, centre 0) outside circle (r2, centre d along the x axis), rotated by rot degrees."""
    x = (r1 * r1 - r2 * r2 + d * d) / (2 * d)
    y = math.sqrt(max(r1 * r1 - x * x, 0.01))
    large1 = 1 if x > 0 else 0
    large2 = 1 if x > d else 0
    a = math.radians(rot)

    def t(px, py):
        return P(cx + px * math.cos(a) - py * math.sin(a), cy + px * math.sin(a) + py * math.cos(a))
    return (f"M{t(x, -y)} A{r1:.2f},{r1:.2f} {rot:.1f} {large1} 0 {t(x, y)} "
            f"A{r2:.2f},{r2:.2f} {rot:.1f} {large2} 1 {t(x, -y)} Z")


def draw_egg(f):
    line, W = FAMILY["line"], 1.6
    h, w = 64.0, 24.0
    # an egg: wider low, rounder top
    d = (f"M{P(0, 0)} C{P(-w * 1.1, 0)} {P(-w * 1.05, -h * 0.62)} {P(0, -h)} "
         f"C{P(w * 1.05, -h * 0.62)} {P(w * 1.1, 0)} {P(0, 0)} Z")
    out = [f'<path d="{d}" fill="{FAMILY["cream"]}" stroke="{line}" stroke-width="{W}"/>',
           f'<clipPath id="eggclip"><path d="{d}"/></clipPath>']
    zig = " ".join(P(-w * 1.2 + i * w * 0.3, -h * (0.36 if i % 2 else 0.46)) for i in range(10))
    out.append(f'<path d="M{P(-w * 1.3, 2)} L{P(-w * 1.3, -h * 0.4)} L{zig} L{P(w * 1.4, -h * 0.4)} '
               f'L{P(w * 1.4, 2)} Z" fill="{f["fur"]}" clip-path="url(#eggclip)"/>')
    out.append(f'<path d="M{P(-w * 1.3, 2)} L{P(w * 1.4, 2)} L{P(w * 1.4, -h * 0.12)} L{P(-w * 1.3, -h * 0.12)} Z" '
               f'fill="{f["shade"]}" clip-path="url(#eggclip)"/>')
    out.append(f'<path d="M{zig}" fill="none" stroke="{line}" stroke-width="{W * 0.8}" clip-path="url(#eggclip)" '
               f'stroke-linejoin="round"/>')
    for (x, y, r) in ((-9, -h * 0.72, 3.2), (7, -h * 0.82, 2.2), (11, -h * 0.6, 2.6), (-4, -h * 0.25, 2.4),
                      (10, -h * 0.2, 1.8)):
        out.append(f'<path d="{star_path(x, y, r, 4, 0.4)}" fill="{FAMILY["mark"]}"/>')
    out.append(f'<ellipse cx="-11" cy="{-h * 0.7:.2f}" rx="3" ry="6" transform="rotate(25 -11 {-h * 0.7:.2f})" '
               f'fill="#ffffff"/>')
    out.append(f'<path d="{d}" fill="none" stroke="{line}" stroke-width="{W}"/>')
    return "\n".join(out)


def draw_baby(f):
    line, W, cream = FAMILY["line"], 1.6, FAMILY["cream"]
    fur, shade = f["fur"], f["shade"]
    r = 30.0
    cx, cy = -2.0, -r - 3.5
    out = []
    add = out.append

    def stroke(fill):
        return f'fill="{fill}" stroke="{line}" stroke-width="{W}" stroke-linejoin="round"'
    # tail nub with a small crescent tip, behind
    tail = f"M{P(cx + r * 0.8, cy + r * 0.45)} Q{P(cx + r * 1.25, cy + r * 0.35)} {P(cx + r * 1.2, cy - r * 0.05)}"
    add(f'<path d="{tail}" fill="none" stroke="{line}" stroke-width="{7 + 2 * W}" stroke-linecap="round"/>')
    add(f'<path d="{tail}" fill="none" stroke="{fur}" stroke-width="7" stroke-linecap="round"/>')
    add(f'<path d="{crescent_path(cx + r * 1.24, cy - r * 0.2, 5.5, 4.6, 3.2, -45)}" {stroke(cream)}/>')
    # ears: big, round-tipped
    for (ax, ay, bx, by, tx, ty, inner) in (
            (cx - r * 0.85, cy - r * 0.35, cx - r * 0.1, cy - r * 0.9, cx - r * 0.8, cy - r * 1.45, FAMILY["ear_in"]),
            (cx + r * 0.05, cy - r * 0.92, cx + r * 0.8, cy - r * 0.45, cx + r * 0.62, cy - r * 1.42, "#e09a83")):
        mx, my = (ax + bx) / 2, (ay + by) / 2
        add(f'<path d="M{P(ax, ay)} Q{P(tx - 6, ty + 4)} {P(tx, ty)} Q{P(tx + 6, ty + 5)} {P(bx, by)} Z" {stroke(fur)}/>')
        k = 0.6
        add(f'<path d="M{P(mx + (ax - mx) * k, my + (ay - my) * k)} Q{P(mx + (tx - 6 - mx) * k, my + (ty + 4 - my) * k)} '
            f'{P(mx + (tx - mx) * k, my + (ty - my) * k)} Q{P(mx + (tx + 6 - mx) * k, my + (ty + 5 - my) * k)} '
            f'{P(mx + (bx - mx) * k, my + (by - my) * k)} Z" fill="{inner}"/>')
    # feet nubs (far ones darker), body ball, belly
    for (x, col) in ((cx + r * 0.45, shade), (cx - r * 0.15, shade), (cx + r * 0.2, fur), (cx - r * 0.5, cream)):
        add(f'<ellipse cx="{x:.2f}" cy="-3.20" rx="6.20" ry="3.60" {stroke(col)}/>')
    body = f'cx="{cx:.2f}" cy="{cy:.2f}" rx="{r * 1.02:.2f}" ry="{r * 0.95:.2f}"'
    add(f'<ellipse {body} {stroke(fur)}/>')
    add(f'<clipPath id="babyclip"><ellipse {body}/></clipPath>')
    add(f'<ellipse cx="{cx + r * 0.2:.2f}" cy="{cy + r * 0.95:.2f}" rx="{r * 1.1:.2f}" ry="{r * 0.4:.2f}" fill="{shade}" '
        f'clip-path="url(#babyclip)"/>')
    add(f'<ellipse cx="{cx - r * 0.3:.2f}" cy="{cy + r * 0.45:.2f}" rx="{r * 0.55:.2f}" ry="{r * 0.4:.2f}" fill="{cream}" '
        f'clip-path="url(#babyclip)"/>')
    add(f'<ellipse {body} fill="none" stroke="{line}" stroke-width="{W}"/>')
    # a tuft of cream fur on top (the ruff to come)
    for i, (x, y) in enumerate(((cx - 4, cy - r * 0.92), (cx + 1, cy - r * 0.98), (cx + 6, cy - r * 0.9))):
        add(f'<circle cx="{x:.2f}" cy="{y:.2f}" r="{3.2 - 0.4 * (i == 1):.2f}" {stroke(cream)}/>')
    # face
    for ex, ey, sx in ((cx - r * 0.45, cy - r * 0.1, 1.0), (cx + r * 0.18, cy - r * 0.12, 0.74)):
        erx, ery = r * 0.2 * sx, r * 0.25
        add(f'<ellipse cx="{ex:.2f}" cy="{ey:.2f}" rx="{erx:.2f}" ry="{ery:.2f}" fill="{FAMILY["eye"]}" stroke="{line}" '
            f'stroke-width="{W * 0.8}"/>')
        add(f'<ellipse cx="{ex - erx * 0.15:.2f}" cy="{ey + ery * 0.08:.2f}" rx="{erx * 0.56:.2f}" ry="{ery * 0.74:.2f}" '
            f'fill="{FAMILY["pupil"]}"/>')
        add(f'<circle cx="{ex - erx * 0.35:.2f}" cy="{ey - ery * 0.38:.2f}" r="{erx * 0.32:.2f}" fill="#ffffff"/>')
        add(f'<circle cx="{ex + erx * 0.25:.2f}" cy="{ey + ery * 0.35:.2f}" r="{erx * 0.13:.2f}" fill="#ffffff"/>')
    nx, ny = cx - r * 0.72, cy + r * 0.18
    add(f'<path d="M{P(nx - 1.8, ny - 1)} L{P(nx + 1.7, ny - 1.2)} L{P(nx, ny + 1.2)} Z" fill="{FAMILY["nose"]}" '
        f'stroke="{line}" stroke-width="{W * 0.5}" stroke-linejoin="round"/>')
    add(f'<path d="M{P(nx, ny + 1.2)} Q{P(nx - 1.4, ny + 3.6)} {P(nx - 3.2, ny + 2.8)} M{P(nx, ny + 1.2)} '
        f'Q{P(nx + 1.3, ny + 3.7)} {P(nx + 3.2, ny + 2.9)}" fill="none" stroke="{line}" stroke-width="{W * 0.55}" '
        f'stroke-linecap="round"/>')
    add(f'<ellipse cx="{cx - r * 0.12:.2f}" cy="{cy + r * 0.22:.2f}" rx="{r * 0.13:.2f}" ry="{r * 0.07:.2f}" '
        f'fill="{FAMILY["blush"]}"/>')
    for i in range(2):
        add(f'<path d="{star_path(cx + r * (0.1 + 0.14 * i), cy + r * (0.08 + 0.1 * i), r * 0.055, 4, 0.4)}" '
            f'fill="{FAMILY["mark"]}"/>')
    return "\n".join(out)


def draw_form(f):
    if f.get("kind") == "egg":
        return draw_egg(f)
    if f.get("kind") == "baby":
        return draw_baby(f)
    c = dict(FAMILY)
    c.update({k: v for k, v in f.items() if k in ("cream", "mark") and v})
    fur, shade, line, cream = f["fur"], f["shade"], c["line"], c["cream"]
    W = 1.6                                     # outline width (units)
    out = []
    add = out.append
    L, lw = f["leg"], f["leg_w"]
    bl, bh = f["body_l"], f["body_h"]
    bx, by = 6, -(L + bh * 0.85)                # body centre
    hr = f["head_r"]
    hx, hy = bx - bl * 0.78, by - bh * 0.95 - hr * 0.55   # head centre

    def stroke(fill, extra=""):
        return f'fill="{fill}" stroke="{line}" stroke-width="{W}" stroke-linejoin="round" {extra}'

    # --- halo (behind everything)
    if f.get("halo"):
        add(f'<path d="{crescent_path(hx + hr * 0.55, hy - hr * 0.35, hr * 1.25, hr * 1.12, hr * 0.32, -150)}" '
            f'{stroke(c["mark"])}/>')

    # --- tail (behind the body)
    tl = f["tail_len"]
    tx0, ty0 = bx + bl * 0.88, by - bh * 0.15
    kind = f["tail"]
    if kind == "comet":
        # sweeps up and over the back, tip forward above the hips
        pts = (tx0, ty0, tx0 + 22 * tl, ty0 - 4, tx0 + 18 * tl, ty0 - 40 * tl, tx0 - 6, ty0 - 34 * tl)
    elif kind == "ribbon":
        pts = (tx0, ty0, tx0 + 20 * tl, ty0 + 2, tx0 + 6 * tl, ty0 - 30 * tl, tx0 + 20 * tl, ty0 - 34 * tl)
    else:
        pts = (tx0, ty0, tx0 + 16 * tl, ty0 - 2, tx0 + 12 * tl, ty0 - 24 * tl, tx0 + 20 * tl, ty0 - 30 * tl)
    tw = {"crescent": 6.5, "crescent_big": 8.5, "double_crescent": 5.5, "ribbon": 5.5, "comet": 6.5}[kind]
    d = f"M{P(*pts[0:2])} C{P(*pts[2:4])} {P(*pts[4:6])} {P(*pts[6:8])}"
    add(f'<path d="{d}" fill="none" stroke="{line}" stroke-width="{tw + 2 * W}" stroke-linecap="round"/>')
    add(f'<path d="{d}" fill="none" stroke="{fur}" stroke-width="{tw}" stroke-linecap="round"/>')
    ex, ey = pts[6], pts[7]
    if kind in ("crescent", "crescent_big"):
        r = 7.5 if kind == "crescent" else 10
        add(f'<path d="{crescent_path(ex + r * 0.3, ey - r * 0.25, r, r * 0.82, r * 0.55, -40)}" {stroke(cream)}/>')
    elif kind == "double_crescent":
        add(f'<path d="{crescent_path(ex + 3, ey - 3, 7.5, 6.2, 4.2, -55)}" {stroke(cream)}/>')
        add(f'<path d="{crescent_path(ex + 8, ey + 3, 5.5, 4.6, 3.0, -10)}" {stroke(c["mark"])}/>')
    elif kind == "ribbon":
        # an opaque star veil trailing from the tip (no see-through pixels: docs/ANIMATION.md 4.8)
        add(f'<path d="M{P(ex - 2, ey - 3)} C{P(ex + 10, ey - 12)} {P(ex + 22, ey - 2)} {P(ex + 26, ey + 10)} '
            f'C{P(ex + 18, ey + 4)} {P(ex + 10, ey + 6)} {P(ex + 2, ey + 4)} Z" {stroke("#e6ecf7")}/>')
        for i, (sx, sy) in enumerate(((ex + 9, ey - 3), (ex + 17, ey + 1), (ex + 22, ey + 7))):
            add(f'<path d="{star_path(sx, sy, 2.2 - 0.3 * i)}" fill="{c["mark"]}"/>')
        add(f'<path d="{crescent_path(ex, ey, 6, 5, 3.5, -60)}" {stroke(cream)}/>')
    elif kind == "comet":
        add(f'<path d="M{P(ex + 2, ey - 6)} C{P(ex - 10, ey - 12)} {P(ex - 22, ey - 6)} {P(ex - 28, ey + 4)} '
            f'C{P(ex - 18, ey - 1)} {P(ex - 8, ey + 1)} {P(ex + 3, ey + 5)} Z" {stroke("#eef2fa")}/>')
        add(f'<path d="{star_path(ex + 1, ey - 1, 6.5, 5, 0.45)}" {stroke(c["mark"])}/>')

    # --- far legs (darker, behind the body)
    def leg(x, near, front):
        top = by + bh * (0.1 if front else 0.0)
        col = fur if near else shade
        w = lw * (1.0 if near else 0.92)
        add(f'<rect x="{x - w / 2:.2f}" y="{top:.2f}" width="{w:.2f}" height="{-top - 2.5:.2f}" rx="{w / 2:.2f}" '
            f'{stroke(col)}/>')
        paw = cream if (f.get("socks") and front) else col
        add(f'<ellipse cx="{x - w * 0.12:.2f}" cy="{-2.6:.2f}" rx="{w * 0.62:.2f}" ry="{2.9:.2f}" {stroke(paw)}/>')
        if f.get("paw_marks") and near:
            add(f'<path d="{crescent_path(x - w * 0.05, top + (-top) * 0.55, 2.4, 2.0, 1.4, -90)}" fill="{c["mark"]}"/>')
    leg(bx + bl * 0.36, False, False)
    leg(bx - bl * 0.42, False, True)

    # --- body
    add(f'<ellipse cx="{bx:.2f}" cy="{by:.2f}" rx="{bl:.2f}" ry="{bh:.2f}" {stroke(fur)}/>')
    add(f'<clipPath id="bodyclip"><ellipse cx="{bx:.2f}" cy="{by:.2f}" rx="{bl:.2f}" ry="{bh:.2f}"/></clipPath>')
    add(f'<ellipse cx="{bx + bl * 0.1:.2f}" cy="{by + bh * 0.95:.2f}" rx="{bl * 1.05:.2f}" ry="{bh * 0.55:.2f}" '
        f'fill="{shade}" clip-path="url(#bodyclip)"/>')
    add(f'<ellipse cx="{bx - bl * 0.35:.2f}" cy="{by + bh * 0.55:.2f}" rx="{bl * 0.45:.2f}" ry="{bh * 0.45:.2f}" '
        f'fill="{cream}" clip-path="url(#bodyclip)"/>')
    add(f'<ellipse cx="{bx:.2f}" cy="{by:.2f}" rx="{bl:.2f}" ry="{bh:.2f}" fill="none" stroke="{line}" '
        f'stroke-width="{W}"/>')
    if f.get("plates"):
        n = f["plates"]
        for i in range(n):
            px = bx - bl * 0.45 + i * bl * 1.05 / n
            py = by - bh * (0.72 - 0.05 * abs(i - (n - 1) / 2))
            add(f'<ellipse cx="{px:.2f}" cy="{py:.2f}" rx="{bl * 0.17:.2f}" ry="{bh * 0.32:.2f}" '
                f'transform="rotate({-12 + 8 * i} {px:.2f} {py:.2f})" {stroke(f["plate"])}/>')
            add(f'<ellipse cx="{px - 1.5:.2f}" cy="{py - 1.5:.2f}" rx="{bl * 0.06:.2f}" ry="{bh * 0.1:.2f}" '
                f'fill="#ffffff" opacity="1"/>')
    if f.get("back_stars"):
        n = f["back_stars"]
        for i in range(n):
            t = (i + 0.5) / n
            sx = bx - bl * 0.35 + t * bl * 1.15
            sy = by - bh * (0.55 - 0.25 * math.sin(t * math.pi)) + (2 if i % 2 else 0)
            add(f'<path d="{star_path(sx, sy, 2.6 if i % 2 else 1.9)}" fill="{c["mark"]}"/>')
    if f.get("constellation"):
        pts = [(bx - bl * 0.1, by + bh * 0.05), (bx + bl * 0.18, by - bh * 0.2), (bx + bl * 0.42, by + bh * 0.1),
               (bx + bl * 0.62, by - bh * 0.15)]
        add(f'<polyline points="{" ".join(P(*p) for p in pts)}" fill="none" stroke="{c["mark"]}" stroke-width="0.9"/>')
        for p in pts:
            add(f'<circle cx="{p[0]:.2f}" cy="{p[1]:.2f}" r="1.5" fill="{c["mark"]}"/>')

    # --- near legs
    leg(bx + bl * 0.58, True, False)
    leg(bx - bl * 0.62, True, True)

    # --- ruff: a scalloped cream scarf under the head
    rr = f["ruff"]
    rx0, ry0 = hx + hr * 0.25, hy + hr * 0.78
    scallops = []
    for i in range(7):
        a = math.radians(200 - i * 32)
        scallops.append((rx0 + math.cos(a) * hr * 0.62 * rr, ry0 + math.sin(a) * hr * 0.18 * rr + 4 * rr,
                         hr * 0.26 * rr))
    for (sx, sy, sr) in scallops:
        add(f'<circle cx="{sx:.2f}" cy="{sy:.2f}" r="{sr:.2f}" {stroke(cream)}/>')
    for (sx, sy, sr) in scallops:
        add(f'<circle cx="{sx:.2f}" cy="{sy:.2f}" r="{sr - W * 0.6:.2f}" fill="{cream}"/>')
    if f.get("chest_plate"):   # the moon branch's full-moon disc
        mx, my, mr = rx0 - hr * 0.1, ry0 + 4 * rr, hr * 0.27
        add(f'<circle cx="{mx:.2f}" cy="{my:.2f}" r="{mr:.2f}" {stroke(c["mark"])}/>')
        add(f'<circle cx="{mx - mr * 0.3:.2f}" cy="{my - mr * 0.2:.2f}" r="{mr * 0.22:.2f}" fill="#e0b23e"/>')
        add(f'<circle cx="{mx + mr * 0.35:.2f}" cy="{my + mr * 0.3:.2f}" r="{mr * 0.14:.2f}" fill="#e0b23e"/>')

    # --- ears (behind the head's outline)
    def ear(base_a, base_b, tip, inner_col):
        (ax, ay), (bx2, by2), (tx, ty) = base_a, base_b, tip
        rnd = f["ear_round"]
        mx, my = (ax + bx2) / 2, (ay + by2) / 2
        c1 = (ax + (tx - ax) * (1 - rnd * 0.3), ay + (ty - ay) * 0.75)
        c2 = (bx2 + (tx - bx2) * (1 - rnd * 0.3), by2 + (ty - by2) * 0.75)
        if f.get("ear_notch"):
            nx, ny = tx + (bx2 - tx) * 0.35, ty + (by2 - ty) * 0.35
            d = (f"M{P(ax, ay)} Q{P(*c1)} {P(tx, ty)} L{P(nx + 1.8, ny - 0.5)} L{P(nx - 0.6, ny + 1.8)} "
                 f"Q{P(*c2)} {P(bx2, by2)} Z")
        else:
            d = f"M{P(ax, ay)} Q{P(*c1)} {P(tx, ty)} Q{P(*c2)} {P(bx2, by2)} Z"
        add(f'<path d="{d}" {stroke(fur)}/>')
        ix, iy = mx + (tx - mx) * 0.12, my + (ty - my) * 0.12
        k = 0.62
        add(f'<path d="M{P(ix + (ax - mx) * k, iy + (ay - my) * k)} Q{P(ix + (c1[0] - mx) * k, iy + (c1[1] - my) * k)} '
            f'{P(ix + (tx - mx) * k, iy + (ty - my) * k)} Q{P(ix + (c2[0] - mx) * k, iy + (c2[1] - my) * k)} '
            f'{P(ix + (bx2 - mx) * k, iy + (by2 - my) * k)} Z" fill="{inner_col}"/>')
    es = f["ear"] * hr
    ear((hx + hr * 0.18, hy - hr * 0.62), (hx + hr * 0.88, hy - hr * 0.2), (hx + hr * 0.78, hy - hr * 0.62 - es * 1.0),
        "#e09a83")
    ear((hx - hr * 0.86, hy - hr * 0.28), (hx - hr * 0.08, hy - hr * 0.78), (hx - hr * 0.72, hy - hr * 0.78 - es * 0.95),
        c["ear_in"])

    # --- head
    add(f'<ellipse cx="{hx:.2f}" cy="{hy:.2f}" rx="{hr * 1.06:.2f}" ry="{hr * 0.94:.2f}" {stroke(fur)}/>')
    add(f'<ellipse cx="{hx - hr * 0.42:.2f}" cy="{hy + hr * 0.38:.2f}" rx="{hr * 0.52:.2f}" ry="{hr * 0.4:.2f}" '
        f'fill="{cream}" stroke="none"/>')
    # forehead: plain (no crescent there: it would read as an existing character); the star branch's late forms
    # get a star
    if f.get("forehead_star"):
        add(f'<path d="{star_path(hx - hr * 0.22, hy - hr * 0.52, hr * 0.13, 4, 0.4)}" fill="{c["mark"]}" '
            f'stroke="{line}" stroke-width="{W * 0.45}"/>')
    # eyes: near (left) eye larger, far eye narrower (three-quarter view)
    for ex2, ey2, sx in ((hx - hr * 0.5, hy - hr * 0.02, 1.0), (hx + hr * 0.12, hy - hr * 0.06, 0.72)):
        erx, ery = hr * 0.2 * sx, hr * 0.26
        add(f'<ellipse cx="{ex2:.2f}" cy="{ey2:.2f}" rx="{erx:.2f}" ry="{ery:.2f}" fill="{c["eye"]}" '
            f'stroke="{line}" stroke-width="{W * 0.8}"/>')
        add(f'<ellipse cx="{ex2 - erx * 0.15:.2f}" cy="{ey2 + ery * 0.08:.2f}" rx="{erx * 0.55:.2f}" '
            f'ry="{ery * 0.72:.2f}" fill="{c["pupil"]}"/>')
        if f.get("eye_star"):
            add(f'<path d="{star_path(ex2 - erx * 0.35, ey2 - ery * 0.38, erx * 0.42, 4, 0.35)}" fill="#ffffff"/>')
        else:
            add(f'<circle cx="{ex2 - erx * 0.35:.2f}" cy="{ey2 - ery * 0.38:.2f}" r="{erx * 0.3:.2f}" fill="#ffffff"/>')
        add(f'<circle cx="{ex2 + erx * 0.25:.2f}" cy="{ey2 + ery * 0.35:.2f}" r="{erx * 0.13:.2f}" fill="#ffffff"/>')
    # nose and mouth
    nx, ny = hx - hr * 0.78, hy + hr * 0.24
    add(f'<path d="M{P(nx - 2.2, ny - 1.2)} L{P(nx + 2.0, ny - 1.4)} L{P(nx - 0.1, ny + 1.4)} Z" fill="{c["nose"]}" '
        f'stroke="{line}" stroke-width="{W * 0.5}" stroke-linejoin="round"/>')
    add(f'<path d="M{P(nx - 0.1, ny + 1.4)} Q{P(nx - 1.6, ny + 4.2)} {P(nx - 3.8, ny + 3.2)} '
        f'M{P(nx - 0.1, ny + 1.4)} Q{P(nx + 1.5, ny + 4.3)} {P(nx + 3.8, ny + 3.4)}" fill="none" stroke="{line}" '
        f'stroke-width="{W * 0.55}" stroke-linecap="round"/>')
    # cheek blush and star freckles
    add(f'<ellipse cx="{hx - hr * 0.2:.2f}" cy="{hy + hr * 0.36:.2f}" rx="{hr * 0.14:.2f}" ry="{hr * 0.08:.2f}" '
        f'fill="{c["blush"]}"/>')
    for i in range(f.get("cheek_stars", 0)):
        add(f'<path d="{star_path(hx + hr * (0.05 + 0.13 * i), hy + hr * (0.2 + 0.1 * (i % 2)), hr * 0.055, 4, 0.4)}" '
            f'fill="{c["mark"]}"/>')
    return "\n".join(out)


# ----------------------------------------------------------------------------------------------- rendering
def browser():
    for p in (os.environ.get("CHROME"), r"C:\Program Files\Google\Chrome\Application\chrome.exe",
              r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", "/usr/bin/google-chrome",
              "/usr/bin/chromium"):
        if p and Path(p).exists():
            return p
    sys.exit("draw.py needs Chrome or Edge (set CHROME=path)")


def svg_doc(body, size, transform):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{size[0]}" height="{size[1]}" '
            f'viewBox="0 0 {size[0]} {size[1]}"><g transform="{transform}">{body}</g></svg>')


def render(svg, size, work):
    html = work / "page.html"
    png = work / "shot.png"
    html.write_text(f'<html><body style="margin:0;background:transparent">{svg}</body></html>', encoding="utf-8")
    subprocess.run([browser(), "--headless=old", "--disable-gpu", "--no-first-run", f"--user-data-dir={work / 'p'}",
                    "--hide-scrollbars", "--default-background-color=00000000", f"--window-size={size[0]},{size[1]}",
                    f"--screenshot={png}", html.as_uri()], check=True, capture_output=True)
    with Image.open(png) as im:
        return im.convert("RGBA").copy()


def measure(im):
    a = np.asarray(im)[..., 3]
    ys, xs = np.nonzero(a >= 100)
    bottom = ys.max()
    band = a[bottom - max(3, (bottom - ys.min()) // 12):bottom + 1] >= 100
    _, bx = np.nonzero(band)
    return ys.min(), bottom, float(np.median(bx))


def premultiplied_resize(im, size):
    a = np.asarray(im).astype(np.float32) / 255.0
    rgb = a[..., :3] * a[..., 3:4]
    pm = Image.fromarray(np.dstack([rgb, a[..., 3:4]]).__mul__(255).round().clip(0, 255).astype(np.uint8), "RGBA")
    small = np.asarray(pm.resize(size, Image.LANCZOS)).astype(np.float32) / 255.0
    alpha = small[..., 3:4]
    rgb = np.where(alpha > 0, small[..., :3] / np.maximum(alpha, 1e-6), 0)
    return Image.fromarray(np.dstack([rgb, alpha]).__mul__(255).round().clip(0, 255).astype(np.uint8), "RGBA")


def main():
    species = json.loads((LINE / "species.json").read_text(encoding="utf-8"))
    forms = {f["id"]: f for f in species["forms"]}
    renders = {}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for fid, look in FORMS.items():
            spec = forms[fid]
            cw, ch = spec["canvas"][0] * SCALE, spec["canvas"][1] * SCALE
            px, py = spec["pivot"][0] * SCALE, spec["pivot"][1] * SCALE
            target = spec["body_height"] * SCALE
            body = draw_form(look)
            s, dx = 3.0, 0.0
            for _ in range(3):   # fit: the stand pose is body_height tall, standing on the pivot
                tr = f"translate({px + dx:.2f},{py:.2f}) scale({s:.4f})"
                im = render(svg_doc(body, (cw, ch), tr), (cw, ch), work)
                top, bottom, contact = measure(im)
                s *= target / (bottom - top + 1)
                dx += px - contact
            svg = svg_doc(body, (cw, ch), f"translate({px + dx:.2f},{py:.2f}) scale({s:.4f})")
            (HERE / f"{fid}.svg").write_text(svg, encoding="utf-8")
            im = render(svg, (cw, ch), work)
            out = LINE / "art" / fid
            out.mkdir(parents=True, exist_ok=True)
            if not (out / "source").exists():   # an approved ChatGPT/Gemini render is never overwritten by a guide
                im.save(out / "reference@4x.png")
                premultiplied_resize(im, tuple(spec["canvas"])).save(out / "reference.png")
            top, bottom, contact = measure(im)
            print(f"{fid:<11} {spec['canvas'][0]}x{spec['canvas'][1]}  height {(bottom - top + 1) / SCALE:.1f} "
                  f"(target {spec['body_height']})  contact x {contact / SCALE:.1f} (pivot {spec['pivot'][0]})")
            approved = out / "reference@4x.png"
            renders[fid] = Image.open(approved).convert("RGBA") if (out / "source").exists() else im
    lineup(species, renders)


def lineup(species, renders):
    """Screen growth (egg -> baby -> partner) on the left, the two battle branches (stages 3-5) on the right."""
    k = 0.42
    forms = {f["id"]: f for f in species["forms"]}
    cols = [["nyamo-egg"], ["nyamong"], ["nyamo"], ["dalmaru", "byeolnyang"], ["dalbawi", "eunhanyang"],
            ["wolgung", "byeolbada"]]
    widths = [int(forms[ids[0]]["canvas"][0] * SCALE * k) + 40 for ids in cols]
    top, rowh = 150, 470
    W, H = sum(widths) + 80, top + rowh * 2 + 30
    sheet = Image.new("RGBA", (W, H), (247, 244, 238, 255))
    dr = ImageDraw.Draw(sheet)
    fb, fr = Path(r"C:\Windows\Fonts\malgunbd.ttf"), Path(r"C:\Windows\Fonts\malgun.ttf")

    def font(p, n):
        return ImageFont.truetype(str(p), n) if p.exists() else ImageFont.load_default()
    big, mid, small = font(fb, 40), font(fr, 24), font(fr, 19)
    dr.text((30, 24), "냐모 계열 · Nyamo line", font=big, fill=(34, 49, 58))
    dr.text((30, 78), "원작 디자인 (Aimon), 황혼의 달 고양이 · 알 → 냐몽 → 냐모 (화면의 펫) → 배틀 중 진화 3 → 4 → 5",
            font=small, fill=(90, 100, 110))
    screen_w = sum(widths[:3])
    dr.rounded_rectangle([20, top - 34, 30 + screen_w + 10, H - 20], 18, outline=(214, 205, 190), width=3)
    dr.text((36, top - 26), "화면 · on screen", font=small, fill=(140, 130, 112))
    dr.rounded_rectangle([50 + screen_w, top - 34, W - 20, H - 20], 18, outline=(190, 200, 214), width=3)
    dr.text((66 + screen_w, top - 26), "배틀 중 진화 · in battle", font=small, fill=(112, 124, 140))
    notes = {"nyamo-egg": "화면 30분", "nyamong": "Lv5", "nyamo": "기본 펫", "dalmaru": "Lv15 · 힘/체력 위주",
             "byeolnyang": "Lv15 · 민첩/지능 위주", "dalbawi": "Lv35", "eunhanyang": "Lv35", "wolgung": "Lv60 · 10승",
             "byeolbada": "Lv60 · 10승"}
    stage_names = {0: "egg", 1: "evo1", 2: "evo2", 3: "evo3", 4: "evo4", 5: "evo5"}
    x0 = 30
    centers = {}
    for col, ids in enumerate(cols):
        cx = x0 + widths[col] // 2
        for row, fid in enumerate(ids):
            im = renders[fid]
            im = im.resize((int(im.width * k), int(im.height * k)), Image.LANCZOS)
            ground = top + row * rowh + rowh - 130 if len(ids) == 2 else top + rowh + 110
            sheet.alpha_composite(im, (cx - im.width // 2, ground - im.height + int(8 * SCALE * k)))
            f = forms[fid]
            dr.text((cx, ground + 18), f"{f['name']['ko']} {f['name']['en']}", font=mid, fill=(34, 49, 58), anchor="mt")
            dr.text((cx, ground + 50), f"{stage_names[f['stage']]} · {notes[fid]}", font=small, fill=(110, 118, 126),
                    anchor="mt")
            centers[fid] = (cx, ground - int(f["body_height"] * SCALE * k * 0.45))
        x0 += widths[col] + (30 if col == 2 else 0)
    arrow = (160, 150, 130)
    for a, b in (("nyamo-egg", "nyamong"), ("nyamong", "nyamo"), ("nyamo", "dalmaru"), ("nyamo", "byeolnyang"),
                 ("dalmaru", "dalbawi"), ("byeolnyang", "eunhanyang"), ("dalbawi", "wolgung"),
                 ("eunhanyang", "byeolbada")):
        (ax, ay), (bx, by) = centers[a], centers[b]
        sx = ax + int(forms[a]["canvas"][0] * SCALE * k * 0.4)
        ex = bx - int(forms[b]["canvas"][0] * SCALE * k * 0.42)
        dr.line([(sx, ay), (ex, by)], fill=arrow, width=4)
        ang = math.atan2(by - ay, ex - sx)
        tip = [(ex, by), (ex - 16 * math.cos(ang - 0.4), by - 16 * math.sin(ang - 0.4)),
               (ex - 16 * math.cos(ang + 0.4), by - 16 * math.sin(ang + 0.4))]
        dr.polygon(tip, fill=arrow)
    sheet.convert("RGB").save(HERE / "lineup.png", optimize=True)
    print("lineup", HERE / "lineup.png")


if __name__ == "__main__":
    main()
