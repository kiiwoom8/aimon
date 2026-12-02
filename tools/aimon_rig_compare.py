"""Side-by-side video: the shipped frame pack (left) vs the rig (right), same clips, 60 fps (docs/RIG.md 5).

  python -X utf8 tools/aimon_rig_compare.py <pack base> <form.airg> <out.mp4> [--seconds 6,3,4.4,2]

Left plays idle_breath, walk_start, walk, walk_stop, look_around, idle_breath from <base>-z.vtm / <base>.clips with
each drawing held for its own duration on the 60 Hz grid; right plays idle, walk, look_around, idle through
tools/rig_render.exe with 0.3 s crossfades. Prints the distinct-image count of both (aimon_pack_count method).
Needs ffmpeg on PATH.
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aimon_pack_count import image_key  # noqa: E402
from repack_tailmon_z import PALETTE_BYTES, parse  # noqa: E402

FPS = 60


def pack_frames(base):
    data = open(base + "-z.vtm", "rb").read()   # the zlib pack (the phone's; .vtm is LZMS)
    _, w, h, _, count = struct.unpack_from("<4sHHHH", data)
    _, packets, sizes = parse(data)
    frames = []
    for packet, size in zip(packets, sizes):
        payload = zlib.decompress(packet)
        palette = np.frombuffer(payload, dtype=np.uint8, count=PALETTE_BYTES).reshape(256, 4).astype(np.float32)
        # premultiplied BGRA (tm_motion_paint's format) -> straight RGBA
        al = np.maximum(palette[:, 3:4], 1) / 255.0
        palette = np.concatenate([np.clip(palette[:, [2, 1, 0]] / al, 0, 255), palette[:, 3:4]], 1).astype(np.uint8)
        delta = np.frombuffer(payload, dtype=np.uint8, offset=PALETTE_BYTES).reshape(-1, h, w)
        for plane in np.bitwise_xor.accumulate(delta, axis=0):
            frames.append(palette[plane])
    clips = {}
    for line in open(base + ".clips", encoding="utf8"):
        f = line.split()
        if f and f[0] == "clip":
            first, n = int(f[5]), int(f[6])
            clips[f[1]] = (first, [int(x) for x in f[7:7 + n]])
    return frames, clips, (w, h)


def pack_timeline(frames, clips, plan):
    """plan: [(clip, seconds or None = once)] -> list of frame images, one per 60 Hz refresh."""
    out = []
    for name, secs in plan:
        first, durs = clips[name]
        total = 0.0
        while True:
            for i, ms in enumerate(durs):
                for _ in range(max(1, round(ms * FPS / 1000.0))):
                    out.append(frames[first + i])
                total += ms / 1000.0
            if secs is None or total >= secs:
                break
    return out


def on_white(rgba, size):
    im = Image.new("RGBA", rgba.shape[1::-1], (255, 255, 255, 255))
    im.alpha_composite(Image.fromarray(np.ascontiguousarray(rgba)))
    return im.convert("RGB").resize(size, Image.LANCZOS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pack")
    ap.add_argument("airg")
    ap.add_argument("out")
    a = ap.parse_args()
    frames, clips, (pw, ph) = pack_frames(a.pack)
    left = pack_timeline(frames, clips, [("idle_breath", 6), ("walk_start", None), ("walk", 3),
                                         ("walk_stop", None), ("look_around", None), ("idle_breath", 2)])
    tmp = tempfile.mkdtemp()
    raw = os.path.join(tmp, "rig.raw")
    exe = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rig_render.exe")
    subprocess.run([exe, a.airg, raw, "--fps", str(FPS), "--seq", "idle:6,walk:3,look_around:4.4,idle:2",
                    "--blend", "0.3", "--scale", "2", "--look-orbit"], check=True, capture_output=True)
    w, h, n, _ = open(raw + ".txt").read().split()
    w, h, n = int(w), int(h), int(n)
    right = np.fromfile(raw, np.uint8).reshape(n, h, w, 4)

    def distinct(seq):
        return len({image_key(np.asarray(f)) for f in seq} - {None})
    print(f"pack: {len(left)} refreshes, {distinct(left)} distinct images; "
          f"rig: {n} refreshes, {distinct(right)} distinct images")

    size = (480, 480)
    count = max(len(left), n)
    ff = subprocess.Popen(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
                           "-s", f"{size[0] * 2}x{size[1] + 40}", "-r", str(FPS), "-i", "-",
                           "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "16", a.out], stdin=subprocess.PIPE)
    for i in range(count):
        canvas = Image.new("RGB", (size[0] * 2, size[1] + 40), "white")
        canvas.paste(on_white(left[min(i, len(left) - 1)], size), (0, 40))
        canvas.paste(on_white(right[min(i, n - 1)], size), (size[0], 40))
        d = ImageDraw.Draw(canvas)
        d.text((12, 12), "now: drawn frames + RIFE (shipped pack)", fill=(40, 40, 40))
        d.text((size[0] + 12, 12), "rig: one drawing in parts, every frame rendered", fill=(40, 40, 40))
        d.line([(size[0], 0), (size[0], size[1] + 40)], fill=(200, 200, 200))
        ff.stdin.write(canvas.tobytes())
    ff.stdin.close()
    ff.wait()
    print(f"{a.out}: {count} frames")


if __name__ == "__main__":
    main()
