"""Quality gate for a rig (docs/RIG.md 5): plays it the way the pet would and fails on what a viewer would see.

  python -X utf8 tools/aimon_rig_check.py <form.airg> [--minutes 10] [--seed 1] [--scale 2]

Plays a random chain of the rig's clips (random holds for loops, 0.2-0.4 s crossfades, the look target wandering)
through tools/rig_render.exe at 60 fps and checks every refresh:
- pieces:  the drawing is one piece (no detached fragment above 4 px; a part's leftover outline that stayed
           behind when its part moved shows up here);
- pop:     silhouette change between two refreshes <= 3 % of the body area (a part jumping, a bad crossfade);
- cracks:  no see-through pixels inside the body (alpha < 200, gaps up to ~2 px wide, more than 2 px inside
           the silhouette): where two parts meet, the part behind must cover what the front part's edge reveals;
- extent:  the drawing's height stays within 6 % of the first frame's (no growing or shrinking);
and reports the distinct images played (aimon_pack_count method). Exit 1 on any failure.
"""

import argparse
import os
import random
import subprocess
import sys
import tempfile

import numpy as np
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aimon_pack_count import image_key  # noqa: E402

POP_LIMIT = 0.03
EXTENT_LIMIT = 0.06
FRAGMENT_PX = 4
CRACK_PX = 16       # see-through px inside the body per refresh (scale 1) beyond the drawing's own gaps at rest


def clips_of(exe, airg):
    out = subprocess.run([exe, airg, "--info"], capture_output=True, text=True, check=True).stdout
    clips, on = [], False
    for line in out.splitlines():
        if line.startswith("clips"):
            on = True
            continue
        if on and line.strip():
            f = line.split()
            clips.append((f[0], float(f[1]), f[-1] == "loop"))
    return clips


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("airg")
    ap.add_argument("--minutes", type=float, default=10)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--scale", type=float, default=2)
    a = ap.parse_args()
    exe = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rig_render.exe")
    clips = clips_of(exe, a.airg)
    rnd = random.Random(a.seed)
    seq, total = [], 0.0
    while total < a.minutes * 60:
        name, dur, loop = rnd.choice(clips)
        secs = rnd.uniform(2, 8) if loop else dur
        seq.append(f"{name}:{secs:.2f}")
        total += secs
    tmp = tempfile.mkdtemp()
    raw = os.path.join(tmp, "check.raw")
    subprocess.run([exe, a.airg, raw, "--fps", "60", "--seq", ",".join(seq), "--blend", "0.3",
                    "--scale", str(a.scale), "--look-orbit"], check=True, capture_output=True)
    w, h, n, _ = open(raw + ".txt").read().split()
    w, h, n = int(w), int(h), int(n)
    frames = np.memmap(raw, np.uint8, "r", shape=(n, h, w, 4))
    fails = []
    seen = set()
    prev = None
    h0 = None
    worst_pop = (0.0, -1)
    worst_crack = (0, -1)
    base_crack = None
    for i in range(n):
        f = np.asarray(frames[i])
        solid = f[..., 3] >= 128
        lab, k = ndimage.label(solid)
        if k > 1:
            sizes = np.sort(ndimage.sum(solid, lab, range(1, k + 1)))[::-1]
            if sizes[1] > FRAGMENT_PX * a.scale ** 2:
                fails.append(f"frame {i}: {k} pieces (second {int(sizes[1])} px)")
        # a crack is a thin see-through line (gaps up to ~2 px at scale 1 close); real gaps such as the space
        # between the tail and the head when the tail swings close stay open
        r = max(1, int(round(a.scale)))
        body = ndimage.binary_erosion(ndimage.binary_closing(solid, iterations=r), iterations=2 * r)
        cracks = int((body & (f[..., 3] < 200)).sum())
        if base_crack is None:          # the drawing's own thin gaps (between legs, chin and back) at rest
            base_crack = cracks
        cracks -= base_crack
        worst_crack = max(worst_crack, (cracks, i))
        if cracks > CRACK_PX * a.scale ** 2:
            fails.append(f"frame {i}: {cracks} see-through px inside the body")
        ys = np.nonzero(solid.any(1))[0]
        hh = ys.max() - ys.min() + 1 if ys.size else 0
        h0 = h0 or hh
        if abs(hh - h0) > EXTENT_LIMIT * h0:
            fails.append(f"frame {i}: height {hh} px vs {h0}")
        if prev is not None:
            pop = (solid ^ prev).sum() / max(solid.sum(), 1)
            if pop > worst_pop[0]:
                worst_pop = (pop, i)
            if pop > POP_LIMIT:
                fails.append(f"frame {i}: silhouette changed {pop:.1%}")
        prev = solid
        seen.add(image_key(f))
    seen.discard(None)
    print(f"{a.airg}: {n} refreshes ({n / 3600:.1f} min), {len(seen)} distinct images, "
          f"worst refresh-to-refresh change {worst_pop[0]:.2%} (frame {worst_pop[1]}), "
          f"worst crack {worst_crack[0]} px beyond the rest pose's {base_crack} (frame {worst_crack[1]})")
    for line in fails[:30]:
        print("  FAIL " + line)
    if len(fails) > 30:
        print(f"  ... {len(fails) - 30} more")
    frames._mmap.close()
    del frames
    try:
        os.remove(raw)
    except OSError:
        pass
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
