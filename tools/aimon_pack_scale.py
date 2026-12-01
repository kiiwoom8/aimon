"""Fit resting poses to walking scale and check the sprite pixels shipped in the pack."""

import argparse
import struct
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

from aimon_anim_check import SOLID, load_standard
from repack_tailmon_z import FRAMES_PER_BLOCK, PALETTE_BYTES, parse

REST_LOOPS = {"stand": "idle_breath", "sit": "idle_sit", "lie": "sleep_loop"}


def visual_size(alphas, *, peak=False):
    """Solid-pixel size and longest span. Sitting and lying change the outline in different directions."""
    sizes = []
    for alpha in alphas:
        y, x = np.nonzero(alpha >= SOLID)
        sizes.append((np.sqrt(x.size), max(np.ptp(x), np.ptp(y)) + 1))
    return (np.max if peak else np.median)(sizes, axis=0)


def rest_scales(clips):
    if "walk" not in clips:
        return {}
    walk = visual_size(f[..., 3] for f in clips["walk"])
    return {
        hub: min(1.0, float(np.min(walk / visual_size(f[..., 3] for f in clips[clip]))))
        for hub, clip in REST_LOOPS.items()
        if clip in clips
    }


def fit_drawing(image, scale, pivot):
    if scale == 1:
        return image
    inverse = 1 / scale
    x, y = pivot
    return image.transform(image.size, Image.Transform.AFFINE,
                           (inverse, 0, x * (1 - inverse), 0, inverse, y * (1 - inverse)),
                           resample=Image.Resampling.BICUBIC)


def packed_rest_sizes(prefix):
    """Read only the required clips' alpha from the palette blocks used by Android and Windows."""
    prefix = Path(prefix)
    table = prefix.with_suffix(".clips").read_text(encoding="ascii")
    walk_and_rest = {"walk", *REST_LOOPS.values()}
    alphas = {name: [] for name in walk_and_rest}
    names_by_frame = {}
    for line in table.splitlines()[2:]:
        _, name, _, _, _, first, count, *_ = line.split()
        if name in walk_and_rest:
            names_by_frame.update(dict.fromkeys(range(int(first), int(first) + int(count)), name))
    data = prefix.with_name(prefix.name + "-z.vtm").read_bytes()
    _, w, h, _, count = struct.unpack_from("<4sHHHH", data)
    _, packets, _ = parse(data)
    for block, packet in enumerate(packets):
        first = block * FRAMES_PER_BLOCK
        names = [names_by_frame.get(i) for i in range(first, min(first + FRAMES_PER_BLOCK, count))]
        if not any(names):
            continue
        unpacked = zlib.decompress(packet)
        palette = np.frombuffer(unpacked[:PALETTE_BYTES], dtype=np.uint8)[3::4]
        deltas = np.frombuffer(unpacked[PALETTE_BYTES:], dtype=np.uint8).reshape(-1, h, w)
        indices = np.bitwise_xor.accumulate(deltas, axis=0)
        for i, name in enumerate(names):
            if name:
                alphas[name].append(palette[indices[i]])
    return {name: visual_size(frames, peak=name != "walk") for name, frames in alphas.items() if frames}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("prefix", help="pack prefix, e.g. assets/species/nyamo/pack/nyamo")
    args = ap.parse_args()
    sizes = packed_rest_sizes(args.prefix)
    required = {"walk", *REST_LOOPS.values()}
    if missing := required - sizes.keys():
        ap.exit(1, f"Pack is missing size references: {', '.join(sorted(missing))}\n")
    std, _ = load_standard()
    limit = std["checks"]["packed_rest_overage"]
    failed = False
    for name in REST_LOOPS.values():
        area, span = sizes[name] / sizes["walk"] - 1
        over = max(area, span) > limit
        failed |= over
        print(f"{'FAIL' if over else 'OK'} {name}: solid-pixel size {area:+.1%}, longest span {span:+.1%} vs walk")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
