"""Writes tools/tone_test.flac: the small FLAC the alarm test decodes (aimon_tone.c, F4).

1 s, 8000 Hz, mono, 16 bit, one verbatim frame; sample i = (i % 50) * 200 - 5000.
No FLAC encoder is needed for it:  python -X utf8 tools/make_tone_fixture.py
"""
import struct, sys, os

RATE, N = 8000, 8000


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if c & 0x80 else (c << 1) & 0xFF
    return c


def crc16(data):
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


samples = [(i % 50) * 200 - 5000 for i in range(N)]
pcm = b"".join(struct.pack(">h", s) for s in samples)
head = bytes([0xFF, 0xF8, 0x70 | 0x04, 0x08, 0x00]) + struct.pack(">H", N - 1)   # 16-bit block size follows; 8 kHz; mono, 16 bit
head += bytes([crc8(head)])
frame = head + bytes([0x02]) + pcm        # a verbatim subframe
frame += struct.pack(">H", crc16(frame))
info = struct.pack(">HH", N, N) + (len(frame)).to_bytes(3, "big") * 2
info += ((RATE << 12) | (0 << 9) | (15 << 4) | (N >> 32)).to_bytes(4, "big") + struct.pack(">I", N & 0xFFFFFFFF) + b"\0" * 16
out = b"fLaC" + bytes([0x80, 0, 0, 34]) + info + frame
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tone_test.flac")
open(path, "wb").write(out)
print(path, len(out), "bytes")
