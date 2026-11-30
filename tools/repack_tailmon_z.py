"""Repack Tailmon's motion pack for platforms without LZMS (the z Android app).

assets/tailmon/motion.bin ("VTM3") stores 12-frame blocks compressed with the
Windows Compression API (COMPRESS_ALGORITHM_LZMS, buffer mode, cabinet.dll).
The Android NDK has no LZMS decoder, but it ships zlib. This writes
assets/tailmon/motion-z.bin: the same VTM3 header, edge directory and block
offset table layout, frame for frame, with every block's decompressed bytes
(palette + XOR index planes) recompressed as a zlib stream (RFC 1950, deflate,
level 9). Android's decompress callback is zlib's uncompress().

  python tools/repack_tailmon_z.py            # write motion-z.bin (Windows)
  python tools/repack_tailmon_z.py --check    # decode both, compare every block (Windows)
  python tools/repack_tailmon_z.py --layout   # same header + directory, block count (any OS, CI)

tools/bake_tailmon_motion.py runs the repack whenever it writes motion.bin.
"""
import ctypes as ct
import pathlib
import struct
import sys
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "assets" / "tailmon" / "motion.bin"
DST = ROOT / "assets" / "tailmon" / "motion-z.bin"
FRAMES_PER_BLOCK = 12
PALETTE_BYTES = 256 * 4
LZMS = 5


def parse(data):
    magic, width, height, edges, frames = struct.unpack_from("<4sHHHH", data)
    if magic != b"VTM3":
        raise ValueError("not a VTM3 pack")
    blocks = (frames + FRAMES_PER_BLOCK - 1) // FRAMES_PER_BLOCK
    head = 12 + 8 * edges
    offsets = struct.unpack_from(f"<{blocks + 1}I", data, head)
    data_at = head + 4 * (blocks + 1)
    if offsets[0] != 0 or offsets[-1] != len(data) - data_at:
        raise ValueError("bad block offsets")
    packets = [data[data_at + offsets[i]:data_at + offsets[i + 1]] for i in range(blocks)]
    sizes = [PALETTE_BYTES + width * height * min(FRAMES_PER_BLOCK, frames - i * FRAMES_PER_BLOCK)
             for i in range(blocks)]
    return data[:head], packets, sizes


class Lzms:
    def __init__(self):
        lib = ct.WinDLL("cabinet.dll", use_last_error=True)
        lib.CreateDecompressor.argtypes = [ct.c_ulong, ct.c_void_p, ct.POINTER(ct.c_void_p)]
        lib.Decompress.argtypes = [ct.c_void_p, ct.c_void_p, ct.c_size_t, ct.c_void_p,
                                   ct.c_size_t, ct.POINTER(ct.c_size_t)]
        lib.CloseDecompressor.argtypes = [ct.c_void_p]
        self.lib, self.handle = lib, ct.c_void_p()
        if not lib.CreateDecompressor(LZMS, None, ct.byref(self.handle)):
            raise ct.WinError(ct.get_last_error())

    def decode(self, packet, size):
        out, n = ct.create_string_buffer(size), ct.c_size_t()
        if not self.lib.Decompress(self.handle, packet, len(packet), out, size, ct.byref(n)) or n.value != size:
            raise ValueError("LZMS block failed")
        return out.raw

    def close(self):
        self.lib.CloseDecompressor(self.handle)


def repack():
    head, packets, sizes = parse(SRC.read_bytes())
    lzms = Lzms()
    try:
        blocks = [zlib.compress(lzms.decode(p, s), 9) for p, s in zip(packets, sizes)]
    finally:
        lzms.close()
    starts = [0]
    for b in blocks:
        starts.append(starts[-1] + len(b))
    tmp = DST.with_suffix(".bin.tmp")
    tmp.write_bytes(b"".join([head, struct.pack(f"<{len(starts)}I", *starts), *blocks]))
    tmp.replace(DST)
    print(f"{DST.name}: {len(blocks)} blocks, {DST.stat().st_size:,} bytes (motion.bin {SRC.stat().st_size:,})")


def layout():
    head_a, packets_a, _ = parse(SRC.read_bytes())
    head_b, packets_b, _ = parse(DST.read_bytes())
    if head_a != head_b or len(packets_a) != len(packets_b):
        sys.exit("motion-z.bin does not match motion.bin: run python tools/repack_tailmon_z.py")
    print(f"layout ok: {len(packets_a)} blocks")


def check():
    head_a, packets_a, sizes = parse(SRC.read_bytes())
    head_b, packets_b, _ = parse(DST.read_bytes())
    if head_a != head_b or len(packets_a) != len(packets_b):
        sys.exit("header or block count differs")
    lzms = Lzms()
    try:
        for i, (a, b, s) in enumerate(zip(packets_a, packets_b, sizes)):
            if lzms.decode(a, s) != zlib.decompress(b):
                sys.exit(f"block {i} differs")
    finally:
        lzms.close()
    print(f"check ok: {len(sizes)} blocks, {sum(sizes):,} decoded bytes identical")


if __name__ == "__main__":
    arg = sys.argv[1] if len(sys.argv) > 1 else ""
    {"--check": check, "--layout": layout, "": repack}.get(arg, lambda: sys.exit(__doc__))()
