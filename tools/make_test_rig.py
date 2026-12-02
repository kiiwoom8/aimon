#!/usr/bin/env python3
"""Write a small synthetic AIRG v1 file for testing the runtime (aimon_rig.c).

    python tools/make_test_rig.py out.airg

A 3-bone arm (root -> upper -> lower, lower has a spring) drawn by two textured rectangle meshes that
share a 2-weight elbow, plus a "marker" slot with a red and a green attachment. Clips:
  swing  2 s loop, smooth rotation of both arm bones and a root bob
  swap   1 s loop, step attachment track: red -> green at 0.5 s
Format: docs/RIG.md section 3.
"""
import struct
import sys

import numpy as np

CW, CH = 160, 120
AW, AH = 64, 64


def name(s):
    return s.encode("ascii").ljust(24, b"\0")


def atlas():
    """BGRA atlas (opaque, so premultiplied == straight). Region A (0,0)-(50,20), B (0,24)-(50,44),
    red patch (52,0)-(60,8), green patch (52,12)-(60,20)."""
    a = np.zeros((AH, AW, 4), np.uint8)
    for y in range(20):
        for x in range(50):
            stripe = (x // 5) % 2
            a[y, x] = (200 - 40 * stripe, 110 + 60 * stripe, 40, 255)          # blue-ish (BGRA)
            if y < 2 or y >= 18:
                a[y, x] = (255, 255, 255, 255)                                    # white rim
    for y in range(20):
        for x in range(50):
            stripe = (x // 5) % 2
            a[24 + y, x] = (40, 130 - 40 * stripe, 230 - 30 * stripe, 255)      # orange-ish
            if y < 2 or y >= 18:
                a[24 + y, x] = (255, 255, 255, 255)
    a[0:8, 52:60] = (0, 0, 255, 255)        # red
    a[12:20, 52:60] = (0, 255, 0, 255)      # green
    return a


def grid(xs, ys, uv0, wfun):
    """Rectangle mesh on the xs/ys lattice. uv = uv0 + (x-xs[0], y-ys[0]). wfun(x) -> weight of the
    lower bone; returns (verts, tris)."""
    verts = []
    for y in ys:
        for x in xs:
            lw = wfun(x)
            verts.append((x, y, uv0[0] + x - xs[0], uv0[1] + y - ys[0], lw))
    tris = []
    nx = len(xs)
    for j in range(len(ys) - 1):
        for i in range(nx - 1):
            a, b, c, d = j * nx + i, j * nx + i + 1, (j + 1) * nx + i, (j + 1) * nx + i + 1
            tris += [(a, b, c), (b, d, c)]
    return verts, tris


def main(out):
    b = bytearray()
    b += b"AIRG" + struct.pack("<I", 1)
    b += struct.pack("<IIff", CW, CH, 30.0, 110.0)
    b += struct.pack("<II", AW, AH) + atlas().tobytes()

    bones = [  # name, parent, x, y, rot, sx, sy, spring_k, spring_d
        ("root", -1, 30, 60, 0, 1, 1, 0, 0),
        ("upper", 0, 0, 0, 0, 1, 1, 0, 0),
        ("lower", 1, 50, 0, 0, 1, 1, 120, 10),
    ]
    b += struct.pack("<I", len(bones))
    for n, p, x, y, r, sx, sy, k, d in bones:
        b += name(n) + struct.pack("<i5fff", p, x, y, r, sx, sy, k, d)

    slots = [("arm_a", 0), ("arm_b", 1), ("marker", 2)]
    b += struct.pack("<I", len(slots))
    for n, d in slots:
        b += name(n) + struct.pack("<i", d)

    atts = []
    # A: x 30..80, elbow blend ramps up to 0.5 at the joint; bones: upper main, lower secondary
    va, ta = grid([30, 45, 60, 70, 80], [50, 70], (0, 0), lambda x: {30: 0, 45: 0, 60: 0.1, 70: 0.3, 80: 0.5}[x])
    atts.append(("arm_a", 0, [(x, y, u, v, 1, 2, 1 - lw, lw) for x, y, u, v, lw in va], ta))
    vb, tb = grid([80, 90, 100, 115, 130], [50, 70], (0, 24), lambda x: {80: 0.5, 90: 0.7, 100: 0.9, 115: 1, 130: 1}[x])
    atts.append(("arm_b", 1, [(x, y, u, v, 1, 2, 1 - lw, lw) for x, y, u, v, lw in vb], tb))
    quad = [(0, 1, 2), (1, 3, 2)]
    for n, (u0, v0) in (("red", (52, 0)), ("green", (52, 12))):
        vs = [(130 + dx, 10 + dy, u0 + dx * 0.4, v0 + dy * 0.4, 0, -1, 1, 0) for dy in (0, 20) for dx in (0, 20)]
        atts.append((n, 2, vs, quad))

    b += struct.pack("<I", len(atts))
    for n, slot, vs, ts in atts:
        b += name(n) + struct.pack("<iI", slot, len(vs))
        for x, y, u, v, b0, b1, w0, w1 in vs:
            b += struct.pack("<4fiiff", x, y, u, v, b0, b1, w0, w1)
        b += struct.pack("<I", len(ts))
        for t in ts:
            b += struct.pack("<3H", *t)

    LIN, SMOOTH, STEP = 0, 1, 2

    def track(kind, target, keys):
        out = struct.pack("<B3xiI", kind, target, len(keys))
        for t, v, i in keys:
            out += struct.pack("<ffI", t, v, i)
        return out

    swing = [
        track(0, 1, [(0, 0, SMOOTH), (0.5, 35, SMOOTH), (1, 0, SMOOTH), (1.5, -35, SMOOTH), (2, 0, SMOOTH)]),
        track(0, 2, [(0, 0, SMOOTH), (1, 60, SMOOTH), (2, 0, SMOOTH)]),
        track(7, 0, [(0, 0, SMOOTH), (1, -4, SMOOTH), (2, 0, SMOOTH)]),
    ]
    swap = [track(5, 2, [(0, 2, STEP), (0.5, 3, STEP)])]
    clips = [("swing", 2.0, 1, swing), ("swap", 1.0, 1, swap)]
    b += struct.pack("<I", len(clips))
    for n, dur, loop, tracks in clips:
        b += name(n) + struct.pack("<fII", dur, loop, len(tracks))
        for t in tracks:
            b += t
    open(out, "wb").write(bytes(b))
    print(f"wrote {out} ({len(b)} bytes)")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "test.airg")
