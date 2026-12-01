"""Check that the sprites shipped in a pack are the checked art, at its size (docs/ANIMATION.md 9).

  python tools/aimon_pack_scale.py assets/species/<line>/pack/<form>

The art is held at one character size by tools/aimon_head_scale.py and checked by tools/aimon_anim_check.py. The
packer must not resize it again, and a pack built from older art must not ship. This reads the palette blocks the
Windows and Android apps decode and compares, for every packed clip, the first drawing (and the last of a clip that
does not loop: a loop's last packed drawing is an in-between back to the first) with the same drawing of the 4x art,
by silhouette size (square root of the solid area). Limit: clips.json checks.packed_art_drift.
"""

import argparse
import json
import math
import struct
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

from aimon_anim_check import SOLID, load_standard
from repack_tailmon_z import FRAMES_PER_BLOCK, PALETTE_BYTES, parse


def solid_size(alpha):
    return math.sqrt(np.count_nonzero(alpha >= SOLID))


def packed_alphas(prefix, wanted):
    """{clip: (loops, [alpha planes of its first and last packed drawing])}, plus the pack scale."""
    prefix = Path(prefix)
    table = prefix.with_suffix(".clips").read_text(encoding="ascii").splitlines()
    scale = int(table[1].split("scale")[1].split()[0])
    ends = {}
    for line in table[2:]:
        _, name, loop, _, _, first, count, *_ = line.split()
        if name in wanted:
            ends[name] = (loop == "1", int(first), int(first) + int(count) - 1)
    need = {i: name for name, (_, a, b) in ends.items() for i in (a, b)}
    data = prefix.with_name(prefix.name + "-z.vtm").read_bytes()
    _, w, h, _, count = struct.unpack_from("<4sHHHH", data)
    _, packets, _ = parse(data)
    planes = {}
    for block, packet in enumerate(packets):
        first = block * FRAMES_PER_BLOCK
        if not any(i in need for i in range(first, min(first + FRAMES_PER_BLOCK, count))):
            continue
        unpacked = zlib.decompress(packet)
        palette = np.frombuffer(unpacked[:PALETTE_BYTES], dtype=np.uint8)[3::4]
        indices = np.bitwise_xor.accumulate(
            np.frombuffer(unpacked[PALETTE_BYTES:], dtype=np.uint8).reshape(-1, h, w), axis=0)
        for i in range(len(indices)):
            if first + i in need:
                planes[first + i] = palette[indices[i]]
    return {name: (loop, [planes[a], planes[b]]) for name, (loop, a, b) in ends.items()}, scale


def art_ends(path):
    with Image.open(path) as im:
        im.seek(0)
        first = np.asarray(im.convert("RGBA"))[..., 3].copy()
        im.seek(getattr(im, "n_frames", 1) - 1)
        last = np.asarray(im.convert("RGBA"))[..., 3].copy()
    return first, last


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("prefix", help="pack prefix, e.g. assets/species/nyamo/pack/nyamo")
    args = ap.parse_args()
    prefix = Path(args.prefix)
    species = prefix.parent.parent / "species.json"
    sp = json.loads(species.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == prefix.name)
    std, _ = load_standard()
    limit = std["checks"]["packed_art_drift"]
    art = {cid: species.parent / rel.replace(".png", "@4x.png") for cid, rel in form["art"]["clips"].items()}
    packed, scale = packed_alphas(prefix, set(art))
    failed, stale = False, set()
    for cid, (loop, (p_first, p_last)) in packed.items():
        a_first, a_last = art_ends(art[cid])
        pairs = [("first", p_first, a_first)] + ([] if loop else [("last", p_last, a_last)])
        for which, p, a in pairs:
            drift = solid_size(p) / scale / (solid_size(a) / 4) - 1
            bad = abs(drift) > limit
            failed |= bad
            if bad:
                stale.add(cid)
                print(f"FAIL {cid} {which} drawing: packed {drift:+.1%} against the art (limit {limit:.1%}); repack")
    missing = set(art) - set(packed)
    print((f"FAILED: {len(stale)} of {len(packed)} packed clips differ from the art" if failed
           else f"OK: {len(packed)} packed clips match the art")
          + (f"; not packed: {', '.join(sorted(missing))}" if missing else ""))
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
