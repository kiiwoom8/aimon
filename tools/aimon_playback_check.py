"""Judge a pet's playback as the viewer sees it, from a species_sim trace (docs/ANIMATION.md 9.1).

  tools/species_sim assets/species/<line>/pack/<form> --hours 1 --trace trace.txt
  python tools/aimon_playback_check.py assets/species/<line>/pack/<form> trace.txt

The art checks look at clips one by one; this looks at what reaches the screen at 60 Hz, including every change
from one clip to the next. The trace has one line per refresh (tick visible frame frame2 x y mirrored); every
packed drawing is decoded once, and on screen the body is the drawing placed at the window position.

Fails on:
- a pop at a clip change: the body jumps more than checks.playback_seam_jump of its height in one refresh, its
  size changes more than checks.playback_seam_size, or its width or height more than checks.playback_seam_shape
  (two drawings of the same pose matched in area can still differ 4-7 % in width: Kim saw that as a size change
  back to the idle drawing, 2026-12-02); a grab that cuts into grab_start is exempt (the finger moves her);
- uneven cadence: a drawing of a clip played on the clock is shown for another number of refreshes than its time
  on the 60 Hz grid says (the stutter of drawings shown 1, 2 and 3 refreshes in turn). Walk and run cycles follow
  the distance walked and are exempt;
- a facing flip: the next clip faces another way than the last one ended (a turn ends mirrored);
- walking backwards: during walk or run the window moves against the way she faces;
- a blurred paw in the walk or run cycle: a packed drawing whose paws are more see-through than its clip's crisp
  drawings by more than checks.paw_blur_margin (a RIFE in-between that faded a paw it could not follow; Kim
  2026-12-03). Other clips are reported (warn);
- a slide: the window moves while no finger holds her (nor did in the last DROP_REFRESHES: let go where she does not
  fit, she hops back inside) and the clip on screen is not her walk (a clip from or to the walk hub) or the lift
  (grab_start): the drawing stands while the window travels (Porong slid 17 px under her turn until the walk waited for
  its drawing, 2026-12-06; docs/ANIMATION.md 5.6);
- a bounce: a transition into a hub, that hub's loop for under BOUNCE_REFRESHES (or none), and the transition straight
  back (sit_down, stand_up: she sat after every walk and stood up 33 ms later), or the drawn wake followed by the
  sleeping loop (she woke and lay back asleep for 2.4 s before getting up). A held refresh in between exempts it.
The trace's eighth column (held: a finger holds her) is optional; without it nothing is exempt from the slide check.
A change between two cycles with poses of their own (walk <-> run, clips.json own_pose) is a gait change between
two drawn poses; it is reported, and needs drawn bridge clips (run_start, run_stop) to pass as a seam.
"""

import argparse
import math
import struct
import zlib
from collections import Counter, defaultdict
from pathlib import Path

import numpy as np

from aimon_anim_check import SOLID, load_standard, paw_blur_alpha
from repack_tailmon_z import FRAMES_PER_BLOCK, PALETTE_BYTES, parse

REFRESH_MS = 1000 / 60
GAIT = {"walk", "run"}
BOUNCE_REFRESHES = 18   # 300 ms: a pose shown for less than that and undone reads as a twitch, not a choice
DROP_REFRESHES = 15     # the drop's hop inside (tailmon_core.c TM_DROP_MS, 200 ms) and the drag's last step


def load_pack(prefix):
    prefix = Path(prefix)
    table = prefix.with_suffix(".clips").read_text(encoding="ascii").splitlines()
    form = table[1].split()
    canvas = int(form[form.index("canvas") + 1])
    body = int(form[form.index("body") + 1])
    clips, owner = {}, {}
    for line in table[2:]:
        p = line.split()
        cid, first, count = p[1], int(p[5]), int(p[6])
        clips[cid] = {"loop": p[2] == "1", "first": first, "ms": [int(v) for v in p[7:7 + count]],
                      "hubs": (p[3], p[4])}
        for i in range(count):
            owner[first + i] = (cid, i)
    data = prefix.with_name(prefix.name + "-z.vtm").read_bytes()
    _, w, h, _, count = struct.unpack_from("<4sHHHH", data)
    _, packets, _ = parse(data)
    feats = np.zeros((count, 6))
    for block, packet in enumerate(packets):
        unpacked = zlib.decompress(packet)
        palette = np.frombuffer(unpacked[:PALETTE_BYTES], dtype=np.uint8)[3::4]
        indices = np.bitwise_xor.accumulate(
            np.frombuffer(unpacked[PALETTE_BYTES:], dtype=np.uint8).reshape(-1, h, w), axis=0)
        for i in range(len(indices)):
            alpha = palette[indices[i]]
            ys, xs = np.nonzero(alpha >= SOLID)
            feats[block * FRAMES_PER_BLOCK + i] = (xs.mean(), ys.mean(), math.sqrt(xs.size),
                                                   np.ptp(xs) + 1, np.ptp(ys) + 1, paw_blur_alpha(alpha))
    return clips, owner, feats, w, canvas, body


def blurred_paws(clips, feats, margin):
    """Drawings whose paws are more see-through than the clip's crisp drawings (its 25th percentile) by more than
    `margin`: the faded RIFE paw Kim saw in Nyamo's walk (2026-12-03). -> [(clip, drawing, blur, crisp)]"""
    out = []
    for cid, c in clips.items():
        blur = feats[c["first"]:c["first"] + len(c["ms"]), 5]
        crisp = float(np.percentile(blur, 25))
        out += [(cid, i, float(b), crisp) for i, b in enumerate(blur) if b > crisp + margin]
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("prefix")
    ap.add_argument("trace")
    ap.add_argument("--sprite", type=int, help="the sim's sprite size in px (default: 1.5 x the canvas)")
    args = ap.parse_args()
    std, _ = load_standard()
    lim_jump, lim_size = std["checks"]["playback_seam_jump"], std["checks"]["playback_seam_size"]
    clips, owner, feats, pack_w, canvas, body = load_pack(args.prefix)
    sprite = args.sprite or canvas * 3 // 2
    k = sprite / pack_w
    body_px = body * sprite / canvas
    rows, held = [], []
    with open(args.trace, encoding="ascii") as f:
        for line in f:
            values = [int(v) for v in line.split()]
            t, vis, frame, _, x, y, mirrored = values[:7]
            held.append(len(values) > 7 and values[7] != 0)
            if not vis:
                rows.append(None)
                continue
            cx, cy, size, width, height, _ = feats[frame]
            sx = x + ((pack_w - 1 - cx) if mirrored else cx) * k
            rows.append((frame, sx, y + cy * k, size * k, mirrored, x, width, height, y))
    # pops at clip changes
    specs = {c["id"]: c for c in std["clips"]}
    gait = set()
    own = {cid for cid, s in specs.items() if s.get("own_pose")}
    seams, flips = defaultdict(list), Counter()
    for a, b in zip(rows, rows[1:]):
        if not a or not b:
            continue
        ca, cb = owner[a[0]][0], owner[b[0]][0]
        if ca == cb or cb == "grab_start":
            continue
        if b[4] != (a[4] ^ (ca == "turn")):
            flips[(ca, cb)] += 1
        jump = math.hypot(b[1] - a[1], b[2] - a[2]) / body_px
        # size as the eye reads it: outline area, and the shape (width, height) of the pose that continues
        shape = max(abs(b[6] / a[6] - 1), abs(b[7] / a[7] - 1))
        seams[(ca, cb)].append((jump, b[3] / a[3] - 1, shape))
    backwards = Counter()
    for a, b in zip(rows, rows[1:]):
        if a and b and owner[a[0]][0] == owner[b[0]][0] in GAIT and b[5] != a[5]:
            # mirrored 0 faces the viewer's left: the window should move left
            backwards[owner[a[0]][0]] += (b[5] > a[5]) != bool(a[4])
    failed = False
    # slides: the window moves under a drawing that does not walk
    slides, slide_px = Counter(), Counter()
    recent, since = [], DROP_REFRESHES + 1
    for h in held:
        since = 0 if h else since + 1
        recent.append(since <= DROP_REFRESHES)
    for i, (a, b) in enumerate(zip(rows, rows[1:])):
        if not a or not b or recent[i] or recent[i + 1] or (a[5], a[8]) == (b[5], b[8]):
            continue
        ca, cb = owner[a[0]][0], owner[b[0]][0]
        if any("walk" in clips[c]["hubs"] or c == "grab_start" for c in (ca, cb)):
            continue
        slides[cb] += 1
        slide_px[cb] += abs(b[5] - a[5]) + abs(b[8] - a[8])
    for cid, n in sorted(slides.items()):
        failed = True
        print(f"FAIL slide under {cid}: the window moved {slide_px[cid]} px over {n} refreshes while the drawing "
              f"stood (the brain moved before her walk was drawn)")
    # bounces: into a hub and straight back out the way she came, or back to sleep after the drawn wake
    plays, prev_c, prev_held = [], None, False
    for r, h in zip(rows, held):
        c = owner[r[0]][0] if r else None
        if c != prev_c:
            plays.append([c, 0, False])
            prev_c = c
        plays[-1][1] += 1
        plays[-1][2] |= h
    bounces = Counter()
    for i in range(len(plays) - 1):
        a = plays[i][0]
        if a is None:
            continue
        if a == "wake" and plays[i + 1][0] == "sleep_loop" and not plays[i + 1][2]:
            bounces[("wake", "sleep_loop")] += 1
            continue
        j = i + 1
        if j < len(plays) and plays[j][0] and clips[plays[j][0]]["loop"] and plays[j][1] < BOUNCE_REFRESHES:
            j += 1   # the hub's loop shown only briefly
        if j >= len(plays) or not plays[j][0] or any(p[2] for p in plays[i:j + 1]):
            continue
        b = plays[j][0]
        ha, hb = clips[a]["hubs"], clips[b]["hubs"]
        if not clips[a]["loop"] and not clips[b]["loop"] and ha[0] != ha[1] and hb == (ha[1], ha[0]):
            bounces[(a, b)] += 1
    for (a, b), n in sorted(bounces.items()):
        failed = True
        print(f"FAIL bounce {a} -> {b}: {n} times she undid a pose within {BOUNCE_REFRESHES} refreshes"
              if b != "sleep_loop" else f"FAIL bounce wake -> sleep_loop: {n} times she fell back asleep after waking")
    for cid, n in sorted(backwards.items()):
        if n:
            failed = True
            print(f"FAIL walking backwards in {cid}: {n} refreshes the window moves against her facing")
    for (ca, cb), n in sorted(flips.items()):
        failed = True
        print(f"FAIL facing flip {ca} -> {cb}: {n} times the next clip faces the other way")
    lim_shape = std["checks"]["playback_seam_shape"]
    for (ca, cb), v in sorted(seams.items()):
        jump = max(j for j, _, _ in v)
        size = max((s for _, s, _ in v), key=abs)
        shape = max(sh for _, _, sh in v)
        bad = jump > lim_jump or abs(size) > lim_size or shape > lim_shape
        if bad and (ca in own) != (cb in own) and {ca, cb} & own:
            gait.add((ca, cb))
            print(f"warn gait change {ca} -> {cb}: body jumps {jump:.1%}, size {size:+.1%} between two drawn poses "
                  f"({len(v)} times); needs drawn bridge clips")
            continue
        failed |= bad
        if bad:
            print(f"FAIL pop {ca} -> {cb}: body jumps {jump:.1%} of its height, size {size:+.1%}, shape {shape:.1%} "
                  f"(limits {lim_jump:.1%}, {lim_size:.1%}, {lim_shape:.1%}; {len(v)} times)")
    # cadence of clock-played clips
    wrong, total = Counter(), Counter()
    runs, prev, n = [], None, 0
    for r in rows:
        key = r[0] if r else None
        if key == prev:
            n += 1
            continue
        if prev is not None:
            runs.append((prev, n))
        prev, n = key, 1
    for i, (frame, shown) in enumerate(runs[1:-1], start=1):
        cid, pos = owner[frame]
        before, after = owner[runs[i - 1][0]][0], owner[runs[i + 1][0]][0]
        if cid in GAIT or before != cid or after != cid:
            continue   # first and last drawings of a play are cut by the clip change
        planned = round(sum(clips[cid]["ms"][:pos + 1]) / REFRESH_MS) - round(sum(clips[cid]["ms"][:pos]) / REFRESH_MS)
        total[cid] += 1
        wrong[cid] += shown != planned
    for cid in sorted(total):
        if wrong[cid]:
            failed = True
            print(f"FAIL cadence {cid}: {wrong[cid]} of {total[cid]} drawings shown for another number of refreshes "
                  f"than planned")
    # The walk and run cycles (the loops at the walk hub) fail: she shows them the whole time she travels, and that is
    # where Kim saw it. Elsewhere, bridges included, a smear is usually in the approved art (a drawing the packer
    # cannot drop); it is reported until ChatGPT redraws it (HISTORY.md 7).
    margin = std["checks"]["paw_blur_margin"]
    for cid, i, blur, crisp in blurred_paws(clips, feats, margin):
        walking = clips[cid]["loop"] and clips[cid]["hubs"] == ("walk", "walk")
        failed |= walking
        print(f"{'FAIL' if walking else 'warn'} blurred paw {cid} drawing {i}: {blur:.1%} of the paw ink see-through, "
              f"the clip's crisp drawings {crisp:.1%} (limit +{margin:.0%}); redraw it or drop the in-between")
    played = sum(total.values())
    print(f"{'FAILED' if failed else 'OK'}: {len(seams)} kinds of clip change, worst jump "
          f"{max((max(j for j, _, _ in v) for key, v in seams.items() if key not in gait), default=0):.1%} of body "
          f"height outside gait changes; "
          f"{played} clock-played drawings, {sum(wrong.values())} off the grid; {sum(slides.values())} slides, "
          f"{sum(bounces.values())} bounces")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
