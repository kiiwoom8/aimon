"""Verify the minimum distinct animation image count in shipped Aimon packs."""

import argparse
import hashlib
import json
import struct
import zlib
from pathlib import Path

import numpy as np

from aimon_anim_check import load_standard
from repack_tailmon_z import PALETTE_BYTES, parse


def image_key(frame):
    """Count one drawing once even if held, shifted within the cell, or mirrored."""
    mask = frame[..., 3] >= 32
    y, x = np.nonzero(mask)
    if not x.size:
        return None
    region = np.s_[y.min():y.max() + 1, x.min():x.max() + 1]
    crop = frame[region].copy()
    crop[~mask[region]] = 0
    # Include the crop dimensions so equal byte runs of different shapes stay distinct.
    digest = hashlib.blake2b(min(crop.tobytes(), crop[:, ::-1].tobytes()), digest_size=16).digest()
    return (*crop.shape[:2], digest)


def count_pack(path):
    data = path.read_bytes()
    _, w, h, _, count = struct.unpack_from("<4sHHHH", data)
    _, packets, sizes = parse(data)
    seen = set()
    for packet, size in zip(packets, sizes, strict=True):
        payload = zlib.decompress(packet)
        if len(payload) != size:
            raise ValueError(f"{path} has a block that the runtime cannot decode")
        palette = np.frombuffer(payload, dtype=np.uint8, count=PALETTE_BYTES).reshape(256, 4)
        delta = np.frombuffer(payload, dtype=np.uint8, offset=PALETTE_BYTES).reshape(-1, h, w)
        for plane in np.bitwise_xor.accumulate(delta, axis=0):
            seen.add(image_key(palette[plane]))
    if None in seen:
        raise ValueError(f"{path} contains a blank drawing")
    return count, len(seen)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("path", type=Path, help="a -z.vtm pack or the assets/species directory")
    args = ap.parse_args()
    packs = {args.path}
    root = args.path if args.path.is_dir() else args.path.parents[2]
    stages = {}   # form id -> stage: eggs (stage 0) are exempt from the minimum (Kim 2026-12-02: "exempt eggs")
    for path in root.glob("*/species.json"):
        for f in json.loads(path.read_text(encoding="utf-8")).get("forms", []):
            stages[f["id"]] = f.get("stage")
    if args.path.is_dir():
        packs = set(args.path.glob("*/pack/*-z.vtm"))
        for path in args.path.glob("*/species.json"):
            line = json.loads(path.read_text(encoding="utf-8"))
            if line.get("status") == "released":
                packs.update(path.parent / "pack" / f"{f['id']}-z.vtm" for f in line["forms"])
    if not packs:
        ap.exit(1, "No animation packs found\n")
    standard, _ = load_standard()
    minimum = standard["checks"]["min_pack_images"]
    fail = False
    for pack in sorted(packs):
        if not pack.is_file():
            print(f"{pack}: missing released form pack")
            fail = True
            continue
        count, unique = count_pack(pack)
        need = 0 if stages.get(pack.name[:-len("-z.vtm")]) == 0 else minimum
        fail |= unique < need
        print(f"{pack.name}: {unique:,} distinct images in {count:,} frames "
              + (f"(minimum {need:,})" if need else "(egg: no minimum)"))
    return int(fail)


if __name__ == "__main__":
    raise SystemExit(main())
