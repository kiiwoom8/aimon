"""Turn a generated video (Gemini Omni in Google Flow, or Wan 2.2) into a form's clip (docs/ANIMATION.md 8).

  python -X utf8 tools/aimon_video_clip.py <video.mp4> <species.json> <form> <clip> [options]

The video was made from first/last frames laid out the standard way: a 1280x720 white frame with the form's 4x
canvas (reference@4x.png size) pasted at --origin (default 320,40), so video pixels map 1:1 onto the 4x canvas.

Steps: decode every frame (ffmpeg), crop the 4x canvas, key the white background out (aimon_key_white), keep frames
--start..--end (1-based, inclusive) and every --every-th frame, put the hub drawings themselves at the ends (the
first drawing for every clip, the last one too unless the clip loops, so seams are exact), for planted clips shift
every drawing so the front toes stay put (generated paws creep a few pixels), time the drawings on the
60 Hz grid at the video's frame rate (24 fps -> 33/50 ms alternating), and write art/<form>/clips/<clip>.png and
<clip>@4x.png. The video is kept in art/<form>/source/video/<clip>.mp4 and the cut is recorded under
"video_clips" in art/<form>/clips.plan.json, which tools/aimon_build_plan.py leaves alone.

Options: --start N --end N --every N --from-hub HUB --to-hub HUB (defaults: clips.json's from/to), --origin X,Y,
--fps F (default: the video's).
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aimon_anim_check import load_standard  # noqa: E402
from aimon_assemble_clip import hub_image, load_apng, write_clip  # noqa: E402
from aimon_key_white import key_white  # noqa: E402

GRID_MS = 1000.0 / 60.0


def video_fps(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=r_frame_rate",
                          "-of", "csv=p=0", str(path)], capture_output=True, text=True, check=True).stdout.strip()
    num, den = (out.split("/") + ["1"])[:2]
    return float(num) / float(den)


def grid_ms(n, fps):
    """Durations on the 60 Hz grid whose running sum follows the video clock (24 fps -> 33, 50, 33, 50...)."""
    out, t = [], 0.0
    for i in range(n):
        end = round((i + 1) * 60.0 / fps)
        start = round(i * 60.0 / fps)
        out.append(max(1, end - start) * GRID_MS)
        t += out[-1]
    return [int(round(d)) for d in out]


def front_toes(frame):
    """The leftmost ground pixel (she faces left), as tools/aimon_anim_check.py measures planted paws."""
    a = np.asarray(frame)[..., 3]
    ys, xs = np.nonzero(a >= 128)
    if not len(xs):
        return None
    top, bottom = ys.min(), ys.max()
    band = (ys >= bottom - max(12, (bottom - top) // 12))
    return float(xs[band].min()), float(bottom)


def plant(frames):
    """Shift every drawing so its front toes stay where the first drawing has them: a generated video lets planted
    paws creep a few pixels, and the release check allows 3.5 px at 1x over a whole clip."""
    p0 = front_toes(frames[0])
    out = []
    for f in frames:
        p = front_toes(f)
        if p is None:
            out.append(f)
            continue
        dx, dy = int(round(p0[0] - p[0])), int(round(p0[1] - p[1]))
        g = Image.new("RGBA", f.size, (0, 0, 0, 0))
        g.paste(f, (dx, dy))
        out.append(g)
    return out


def hub_drawing(art, hub):
    if hub in ("walk", "run"):
        return load_apng(art / "clips" / f"{hub}@4x.png")[0]
    return Image.open(hub_image(art, hub)).convert("RGBA")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("video")
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("clip")
    ap.add_argument("--start", type=int, default=1)
    ap.add_argument("--end", type=int)
    ap.add_argument("--every", type=int, default=1)
    ap.add_argument("--from-hub")
    ap.add_argument("--to-hub")
    ap.add_argument("--origin", default="320,40")
    ap.add_argument("--fps", type=float)
    ap.add_argument("--allow-outside", action="store_true", help="import even if the character leaves the canvas")
    a = ap.parse_args()

    sp_path = Path(a.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == a.form)
    art = sp_path.parent / "art" / a.form
    _, specs = load_standard()
    spec = specs.get(a.clip)
    if not spec:
        sys.exit(f"{a.clip} is not a clip in clips.json")
    first_hub = a.from_hub or spec["from"]
    last_hub = a.to_hub or spec["to"]
    ref = Image.open(art / "reference@4x.png")
    cw, ch = ref.size
    ox, oy = (int(v) for v in a.origin.split(","))

    tmp = Path(tempfile.mkdtemp())
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", a.video, str(tmp / "f%04d.png")], check=True)
    files = sorted(tmp.glob("f*.png"))
    end = a.end or len(files)
    files = files[a.start - 1:end:a.every]
    frames, outside = [], []
    for i, f in enumerate(files):
        full = np.asarray(Image.open(f).convert("RGB"))
        ink = full.min(-1) < 235
        ink[oy:oy + ch, ox:ox + cw] = False
        if ink.sum() > 40:   # the character (a tail swinging wide) leaves the canvas: cropping would cut it flat
            outside.append(a.start + i * a.every)
        frames.append(Image.fromarray(key_white(full[oy:oy + ch, ox:ox + cw]), "RGBA"))
    shutil.rmtree(tmp, ignore_errors=True)
    if outside and not a.allow_outside:
        sys.exit(f"the character leaves the {cw}x{ch} canvas in {len(outside)} frames (first {outside[:6]}): "
                 "regenerate with the motion kept inside (e.g. tail close to the body), or cut those frames out")
    if len(frames) < 3:
        sys.exit("fewer than 3 frames after the cut")

    frames[0] = hub_drawing(art, first_hub)
    if spec["contact"] == "planted":
        frames = plant(frames)
    if not spec["loop"]:
        frames[-1] = hub_drawing(art, last_hub)
    fps = (a.fps or video_fps(a.video)) / a.every
    ms = grid_ms(len(frames), fps)
    write_clip(frames, form, a.clip, art, ms)

    keep = art / "source" / "video"
    keep.mkdir(parents=True, exist_ok=True)
    kept = keep / f"{a.clip}.mp4"
    if Path(a.video).resolve() != kept.resolve():
        shutil.copyfile(a.video, kept)
    plan_path = art / "clips.plan.json"
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    plan.setdefault("video_clips", {})[a.clip] = {
        "source": f"source/video/{a.clip}.mp4", "start": a.start, "end": end, "every": a.every,
        "from": first_hub, "to": last_hub, "origin": [ox, oy], "fps": round(fps, 3)}
    plan_path.write_text(json.dumps(plan, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"{a.clip}: frames {a.start}-{end} every {a.every} at {fps:g} fps, ends on {first_hub}"
          + ("" if spec["loop"] else f" / {last_hub}") + f"; recorded in {plan_path}")


if __name__ == "__main__":
    main()
