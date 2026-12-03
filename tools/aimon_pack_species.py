"""Pack a form's clips for the apps (docs/SPECIES.md 8).

  python tools/aimon_pack_species.py assets/species/<line>/species.json <form> [--scale 2] [--rife-cache <dir>]

Writes, next to species.json, in pack/:
  <form>.vtm      VTM3 motion pack, LZMS blocks (Windows; the core decodes it like motion.bin)
  <form>-z.vtm    the same pack with zlib blocks (Android)
  <form>.clips    the clip table the core's species mode reads (plain text, one clip per line)

Every listed clip that passes tools/aimon_anim_check.py is packed as its distinct drawings at --scale x the 1x canvas
(2 = sharp on 200 % screens and phones); identical neighbours become one drawing held longer. Frames are premultiplied
BGRA, 12 per palette block, XOR index planes, like motion.bin.

Clip table:
  AIMONCLIPS 1
  form <id> canvas <w> <h> pivot <x> <y> body <h> hold <x> <y> scale <s>
  clip <id> <loop 0|1> <from> <to> <first frame> <count> <ms> <ms> ...
"""

import argparse
import ctypes as ct
import json
import struct
import sys
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
FRAMES_PER_BLOCK = 12


class Lzms:
    """The Windows Compression API, LZMS (5) in buffer mode, as motion.bin uses."""

    def __init__(self):
        lib = ct.WinDLL("cabinet.dll", use_last_error=True)
        lib.CreateCompressor.argtypes = [ct.c_ulong, ct.c_void_p, ct.POINTER(ct.c_void_p)]
        lib.Compress.argtypes = [ct.c_void_p, ct.c_void_p, ct.c_size_t, ct.c_void_p, ct.c_size_t,
                                 ct.POINTER(ct.c_size_t)]
        lib.CloseCompressor.argtypes = [ct.c_void_p]
        self.lib = lib
        self.h = ct.c_void_p()
        if not lib.CreateCompressor(5, None, ct.byref(self.h)):
            raise ct.WinError(ct.get_last_error())

    def compress(self, data):
        out = ct.create_string_buffer(2 * len(data) + 4096)
        n = ct.c_size_t()
        if not self.lib.Compress(self.h, data, len(data), out, len(out), ct.byref(n)):
            raise ct.WinError(ct.get_last_error())
        return out.raw[:n.value]

    def close(self):
        self.lib.CloseCompressor(self.h)



# The core's clip graph has six hubs (tailmon_core.c sp_hub); a pose that exists only in the art is packed as the hub
# it stands on: `bag` (bag_on ends there, bag_off starts there) is the stand with the satchel, and the core holds
# bag_on's last drawing itself until she leaves (tm_core_parcel). An older core skips a clip with an unknown hub.
CORE_HUB = {"bag": "stand"}

def premultiplied_bgra(rgba):
    a = rgba[..., 3:4].astype(np.uint16)
    rgb = (rgba[..., :3].astype(np.uint16) * a + 127) // 255
    return np.dstack([rgb[..., 2], rgb[..., 1], rgb[..., 0], rgba[..., 3]]).astype(np.uint8)


def indexed(frames_bgra):
    """One 256-colour palette for a block of frames -> (palette bytes, index planes)."""
    stack = np.concatenate(frames_bgra)                       # (n*h, w, 4) BGRA premultiplied
    rgba = stack[..., [2, 1, 0, 3]]
    q = Image.fromarray(rgba, "RGBA").quantize(colors=256, method=Image.Quantize.FASTOCTREE)
    colors = np.frombuffer(q.palette.palette, dtype=np.uint8).reshape(-1, 4)
    pal = np.zeros((256, 4), dtype=np.uint8)
    pal[:len(colors)] = np.minimum(colors[:, [2, 1, 0, 3]], colors[:, 3:4])   # BGRA, rgb <= alpha
    return pal.tobytes(), np.asarray(q)


def read_clip(path):
    im = Image.open(path)
    frames, ms = [], []
    for i in range(getattr(im, "n_frames", 1)):
        im.seek(i)
        f = np.asarray(im.convert("RGBA")).copy()
        d = int(im.info.get("duration", 100) or 100)
        if frames and np.array_equal(frames[-1], f):
            ms[-1] += d
        else:
            frames.append(f)
            ms.append(d)
    return frames, ms


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("--scale", type=int, default=2)
    ap.add_argument("--rife-cache", type=Path, help="bake checked in-betweens and reuse RIFE output in this directory")
    args = ap.parse_args()
    from aimon_anim_check import check_clip, load_standard, scale_references
    from aimon_dense_motion import densify
    from aimon_pack_count import image_key
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next(f for f in sp["forms"] if f["id"] == args.form)
    std, specs = load_standard()
    base = sp_path.parent
    w, h = form["canvas"][0] * args.scale, form["canvas"][1] * args.scale
    ref = np.asarray(Image.open(base / form["art"]["reference"]).convert("RGBA"))
    hub_sizes = scale_references(base, form, ref)
    clips, frames = [], []
    clip_drawings = {}
    for cid, rel in form["art"]["clips"].items():
        spec = specs[cid]
        result = check_clip(base / rel, spec, form, std["checks"], ref, std["cadence"], hub_sizes)
        if result["fails"]:
            print(f"skip {cid}: {result['fails'][0]}")
            continue
        hi = base / rel.replace(".png", "@4x.png")
        src = hi if hi.exists() else base / rel
        clip_drawings[cid] = read_clip(src)
    # The art is already at one character size (tools/aimon_head_scale.py, checked above); the pack never
    # resizes a pose on its own (tools/aimon_pack_scale.py checks the packed pixels against the art).
    for cid, (drawings, ms) in clip_drawings.items():
        spec = specs[cid]
        first = len(frames)
        prepared = [np.asarray(Image.fromarray(d, "RGBA").resize((w, h), Image.Resampling.LANCZOS)) for d in drawings]
        if args.rife_cache:
            prepared, ms, rejected = densify(prepared, ms, spec, form["canvas"], std["checks"], args.rife_cache)
            print(f"{cid}: {len(prepared)} drawings ({len(prepared) - len(drawings)} accepted in-betweens, "
                  f"{rejected} rejected)", flush=True)
        else:
            from aimon_dense_motion import grid_ms, grid_slots
            ms = grid_ms(grid_slots(ms))   # on the refresh grid even without in-betweens
        frames.extend(premultiplied_bgra(f) for f in prepared)
        clips.append((cid, 1 if spec["loop"] else 0, CORE_HUB.get(spec["from"], spec["from"]),
                      CORE_HUB.get(spec["to"], spec["to"]), first, len(prepared), ms))
    if not clips:
        sys.exit("no clip passes the checker")
    distinct = len({image_key(frame) for frame in frames})
    print(f"{distinct:,} distinct images before palette encoding", flush=True)
    minimum = std["checks"]["min_pack_images"]
    # an egg (stage 0) has three short clips and is exempt (Kim 2026-12-02: "exempt eggs")
    if (args.rife_cache or sp.get("status") == "released") and form.get("stage") != 0 and distinct < minimum:
        sys.exit(f"{form['id']} needs {minimum:,} distinct images before packing; found {distinct:,}")
    # blocks: palette + XOR planes, LZMS and zlib
    lz = Lzms()
    blocks_l, blocks_z = [], []
    for start in range(0, len(frames), FRAMES_PER_BLOCK):
        block = frames[start:start + FRAMES_PER_BLOCK]
        pal, planes = indexed(block)
        planes = planes.reshape(len(block), w * h)
        delta = np.concatenate((planes[:1], planes[1:] ^ planes[:-1]))
        payload = pal + delta.tobytes()
        blocks_l.append(lz.compress(payload))
        blocks_z.append(zlib.compress(payload, 9))
    lz.close()
    # one directory entry per clip (marker 0xFFFD, clip number, first, count): readable by any VTM3 reader
    directory = b"".join(struct.pack("<HHHH", 0xFFFD, i, c[4], c[5]) for i, c in enumerate(clips))
    out = base / "pack"
    out.mkdir(exist_ok=True)
    for name, blocks in ((f"{args.form}.vtm", blocks_l), (f"{args.form}-z.vtm", blocks_z)):
        starts = [0]
        for b in blocks:
            starts.append(starts[-1] + len(b))
        header = struct.pack("<4sHHHH", b"VTM3", w, h, len(clips), len(frames))
        offsets = struct.pack(f"<{len(starts)}I", *starts)
        (out / name).write_bytes(header + directory + offsets + b"".join(blocks))
    hold = form.get("hold_point") or [form["canvas"][0] // 2, form["pivot"][1] - form["body_height"] + form["body_height"] // 5]
    lines = ["AIMONCLIPS 1",
             f"form {form['id']} canvas {form['canvas'][0]} {form['canvas'][1]} pivot {form['pivot'][0]} {form['pivot'][1]} "
             f"body {form['body_height']} hold {hold[0]} {hold[1]} scale {args.scale}"]
    for cid, loop, fr_, to, first, count, ms in clips:
        lines.append(f"clip {cid} {loop} {fr_} {to} {first} {count} " + " ".join(str(m) for m in ms))
    (out / f"{args.form}.clips").write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")
    sizes = {n: (out / n).stat().st_size for n in (f"{args.form}.vtm", f"{args.form}-z.vtm")}
    print(f"{len(clips)} clips, {len(frames)} drawings at {w}x{h}: " + ", ".join(f"{n} {s / 1e6:.1f} MB" for n, s in sizes.items()))


if __name__ == "__main__":
    main()
