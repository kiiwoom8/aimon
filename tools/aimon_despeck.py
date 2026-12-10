"""Remove stray specks (the Studio's 잡티) from the drawings of a clip, mechanically: no pixel is drawn or retouched.

  python tools/aimon_despeck.py <species.json> <form> <clip> [<clip> ...] [--apply] [--min-part 0.002]

A speck is a piece of ink, apart from the body, whose solid area (alpha >= SOLID) is under `--min-part` of the whole
drawing's solid area: the studio's rule (studio.html findSpecks: 1-4 px at 1x, stray ink, never a spark or a detached
tail tip). The whole piece goes, its soft edge too, in the 4x file and in the 1x file. Without --apply it only lists
what it would remove (clip, drawing, size, place), to look at before the tears and sweat drops are kept.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aimon_anim_check import SOLID  # noqa: E402

EIGHT = np.ones((3, 3), dtype=int)


def read(path):
    im = Image.open(path)
    frames, ms = [], []
    for i in range(im.n_frames):
        im.seek(i)
        frames.append(np.asarray(im.convert("RGBA")).copy())
        ms.append(int(im.info.get("duration", 100) or 100))
    return frames, ms


def specks(rgba, min_part):
    """-> (mask of every pixel to clear, [(solid px, x, y)])"""
    alpha = rgba[..., 3]
    solid = alpha >= SOLID
    labels, n = ndimage.label(solid, structure=EIGHT)
    if n < 2:
        return None, []
    sizes = ndimage.sum(solid, labels, range(1, n + 1))
    body = int(np.argmax(sizes)) + 1
    total = float(sizes.sum())
    found = [i + 1 for i, s in enumerate(sizes) if i + 1 != body and s < total * min_part]
    if not found:
        return None, []
    # the soft edge around a speck goes with it: any ink pixel nearer to this speck than to the body
    ink = alpha > 0
    ink_labels, _ = ndimage.label(ink, structure=EIGHT)
    clear = np.zeros(alpha.shape, bool)
    info = []
    body_ink = set(np.unique(ink_labels[labels == body]).tolist())
    for lab in found:
        cells = labels == lab
        for il in np.unique(ink_labels[cells]).tolist():
            if il in body_ink:
                # joined to the body by soft pixels: clear only the solid piece and its direct soft rim
                clear |= ndimage.binary_dilation(cells, structure=EIGHT, iterations=2) & ink & ~ndimage.binary_dilation(labels == body, structure=EIGHT, iterations=2)
            else:
                clear |= ink_labels == il
        ys, xs = np.nonzero(cells)
        info.append((int(cells.sum()), int(xs.mean()), int(ys.mean())))
    return clear, info


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("clips", nargs="+")
    ap.add_argument("--apply", action="store_true")
    ap.add_argument("--min-part", type=float, default=0.002)
    args = ap.parse_args()
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == args.form)
    for cid in args.clips:
        rel = form["art"]["clips"][cid]
        for path in (sp_path.parent / rel.replace(".png", "@4x.png"), sp_path.parent / rel):
            if not path.exists():
                continue
            frames, ms = read(path)
            changed = 0
            for i, f in enumerate(frames):
                clear, info = specks(f, args.min_part)
                if clear is None:
                    continue
                print(f"{path.name} drawing {i + 1}: {len(info)} speck(s) " + ", ".join(f"{n}px at ({x},{y})" for n, x, y in info))
                f[clear] = 0
                changed += 1
            if args.apply and changed:
                pil = [Image.fromarray(f, "RGBA") for f in frames]
                pil[0].save(path, save_all=True, append_images=pil[1:], duration=ms, loop=0, disposal=1, blend=0)
                print(f"  wrote {path} ({changed} drawings changed)")


if __name__ == "__main__":
    main()
