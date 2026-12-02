"""Lay a planted clip's feet on the pivot exactly, by shifting each drawing a whole 1x pixel.

  python tools/aimon_align_front.py assets/species/<line>/species.json <form> <clip> [<clip> ...]

A sprite sheet's cells are drawn a pixel apart even when the feet are meant to stay: the front-most ground pixel of
each drawing wanders by one pixel, and the art check's pivot limit (1.2 % of body height, under a pixel at the
baby's canvas) then fails a planted clip whose drawings are otherwise clean. This shifts every drawing that is not
one of the clip's hub ends sideways so its front-most ground pixel lands on the first drawing's, keeping the ends
(the seam to their hubs) where tools/aimon_head_scale.py place put them. It is a shift of the approved drawing, not
a redraw, and changes no size or timing. Run it after place, and before the checker.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aimon_anim_check import measure
from aimon_assemble_clip import premultiplied_resize, save_apng


def load(path):
    im = Image.open(path)
    frames, ms = [], []
    for i in range(getattr(im, "n_frames", 1)):
        im.seek(i)
        frames.append(np.asarray(im.convert("RGBA")).copy())
        ms.append(int(im.info.get("duration", 100) or 100))
    return frames, ms


def shift(a, dx):
    if not dx:
        return a
    out = np.zeros_like(a)
    if dx > 0:
        out[:, :-dx] = a[:, dx:]
    else:
        out[:, -dx:] = a[:, :dx]
    return out


def main():
    if len(sys.argv) < 4:
        return sys.exit(__doc__)
    species = Path(sys.argv[1])
    form = sys.argv[2]
    clips = sys.argv[3:]
    import json
    sp = json.loads(species.read_text(encoding="utf-8"))
    spec_loops = {}
    from aimon_anim_check import load_standard
    _, specs = load_standard()
    for cid in clips:
        spec = specs.get(cid, {})
        is_loop = bool(spec.get("loop"))
        out = species.parent / "art" / form
        p1, p4 = out / "clips" / f"{cid}.png", out / "clips" / f"{cid}@4x.png"
        fr1, ms = load(p1)
        fr4, _ = load(p4)
        if len(fr1) != len(fr4):
            sys.exit(f"{cid}: 1x and 4x frame counts differ")
        target = measure(fr1[0])["front"][0]
        n = len(fr1)
        keep = lambda i: i == 0 or (i == n - 1 and not is_loop)
        new1, new4 = [], []
        for i in range(n):
            dx = int(round(measure(fr1[i])["front"][0] - target))   # whole 1x px that lands the toe on the first drawing's
            if i == n - 1 and not is_loop and dx:
                # The hub end stays where place put it (its seam to the hub is limited to 1 % of body height) except
                # for the smallest sideways move, in 4x pixels, that puts its 1x toe on the first drawing's.
                step = 1 if dx > 0 else -1
                for d4 in range(0, abs(dx) * 4 + 1):
                    cand4 = shift(fr4[i], d4 * step)
                    small = np.asarray(premultiplied_resize(Image.fromarray(cand4, "RGBA"), (fr1[i].shape[1], fr1[i].shape[0])))
                    if measure(small)["front"][0] == target:
                        new1.append(small.copy())
                        new4.append(cand4)
                        break
                else:
                    new1.append(shift(fr1[i], dx))
                    new4.append(shift(fr4[i], dx * 4))
                continue
            dx = 0 if keep(i) else dx
            new1.append(shift(fr1[i], dx))
            new4.append(shift(fr4[i], dx * 4))
        save_apng([Image.fromarray(f, "RGBA") for f in new1], ms, p1)
        save_apng([Image.fromarray(f, "RGBA") for f in new4], ms, p4)
        print(f"aligned {cid}")


if __name__ == "__main__":
    main()
