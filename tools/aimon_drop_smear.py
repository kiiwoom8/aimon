"""Drop the RIFE in-betweens whose paws came out as a faded smear, from a clip's art (docs/ANIMATION.md 8.6).

  python tools/aimon_drop_smear.py <species.json> <form> <clip> [<clip> ...] [--apply]

`aimon_assemble_clip.py --refine` keeps an in-between when it does not ghost; it never looked at the paws. A paw RIFE
could not follow comes out as a faded smear with no outline (the Studio's 발 번짐, the playback check's "blurred paw").
This applies the playback check's rule to the art: a drawing whose paw ink is see-through by more than
checks.paw_blur_margin over the clip's crisp drawings (their 25th percentile, measured at the pack's size) goes, and the
drawing before it is shown for its time (the nearest-in-time rule of aimon_dense_motion.densify). The first and last
drawing are the hubs' and stay. The 4x and the 1x file lose the same drawings. Without --apply it only lists them.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aimon_anim_check import load_standard, paw_blur  # noqa: E402
from aimon_despeck import read  # noqa: E402


def smeared(frames, canvas, margin, scale=2):
    size = (canvas[0] * scale, canvas[1] * scale)
    blur = [paw_blur(np.asarray(Image.fromarray(f, "RGBA").resize(size, Image.Resampling.LANCZOS))) for f in frames]
    crisp = float(np.percentile(blur, 25))
    return [i for i, b in enumerate(blur) if b > crisp + margin and 0 < i < len(frames) - 1], blur, crisp


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("clips", nargs="+")
    ap.add_argument("--apply", action="store_true")
    args = ap.parse_args()
    std, _ = load_standard()
    margin = std["checks"]["paw_blur_margin"]
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == args.form)
    for cid in args.clips:
        rel = form["art"]["clips"][cid]
        hi, lo = sp_path.parent / rel.replace(".png", "@4x.png"), sp_path.parent / rel
        frames, ms = read(hi)
        drop, blur, crisp = smeared(frames, form["canvas"], margin)
        end = [i for i in (0, len(frames) - 1) if blur[i] > crisp + margin]
        print(f"{cid}: {len(frames)} drawings, crisp {crisp:.1%}, smeared "
              f"{[(i + 1, round(blur[i] * 100, 1)) for i in drop]}" + (f", an end is smeared too: {[i + 1 for i in end]}" if end else ""))
        if not (args.apply and drop):
            continue
        for path in (hi, lo):
            if not path.exists():
                continue
            fr, d = read(path)
            if len(fr) != len(frames):
                sys.exit(f"{path}: {len(fr)} drawings, the 4x file has {len(frames)}")
            kept_f, kept_ms = [], []
            for i, (f, m) in enumerate(zip(fr, d)):
                if i in drop:
                    kept_ms[-1] += m
                else:
                    kept_f.append(f)
                    kept_ms.append(m)
            pil = [Image.fromarray(f, "RGBA") for f in kept_f]
            pil[0].save(path, save_all=True, append_images=pil[1:], duration=kept_ms, loop=0, disposal=1, blend=0)
            print(f"  wrote {path.name}: {len(kept_f)} drawings")


if __name__ == "__main__":
    main()
