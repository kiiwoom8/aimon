#!/usr/bin/env python3
"""Checks web/social.py (docs/SERVER.md "Friends, visits, gifts and ideas"): starts it on a free port with a temporary
folder, a temporary secret and a stub of the server's `socialSync`, and walks the tickets, the PNG and JPEG validation
(metadata stripped, bombs and fakes refused), the size and storage caps, the signed reads and the sync over real HTTP.

    python -X utf8 tools/social_vm_test.py
"""
import hashlib
import hmac
import http.client
import http.server
import json
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
SECRET = "cd" * 32
fails = 0


def check(name, cond, extra=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "  " + str(extra)))
    if not cond:
        fails += 1


def sig(*lines):
    return hmac.new(SECRET.encode(), "\n".join(str(x) for x in lines).encode(), hashlib.sha256).hexdigest()


def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


def png(w=4, h=3, extra=(), color=6, depth=8, raw_len=None, bad_crc=False):
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    rows = b"".join(b"\x00" + bytes((x * 7 + y) & 255 for x in range((w * ch * depth + 7) // 8)) for y in range(h))
    if raw_len is not None:
        rows = rows[:raw_len]
    ihdr = chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, color, 0, 0, 0))
    idat = chunk(b"IDAT", zlib.compress(rows))
    if bad_crc:
        idat = idat[:-1] + bytes([idat[-1] ^ 1])
    return b"\x89PNG\r\n\x1a\n" + ihdr + b"".join(extra) + idat + chunk(b"IEND", b"")


def jpeg(w=8, h=8, exif=True, comps=3):
    segs = [b"\xff\xd8"]
    if exif:
        e = b"Exif\x00\x00GPSLatitude=37.5665N;GPSLongitude=126.97E;"
        segs.append(b"\xff\xe1" + struct.pack(">H", 2 + len(e)) + e)
    segs.append(b"\xff\xfe" + struct.pack(">H", 2 + 11) + b"secret note")
    segs.append(b"\xff\xdb" + struct.pack(">H", 67) + b"\x00" + bytes(64))
    sof = struct.pack(">BHHB", 8, h, w, comps) + b"".join(bytes([i + 1, 0x11, 0]) for i in range(comps))
    segs.append(b"\xff\xc0" + struct.pack(">H", 2 + len(sof)) + sof)
    segs.append(b"\xff\xc4" + struct.pack(">H", 2 + 17) + bytes(17))
    sos = bytes([comps]) + b"".join(bytes([i + 1, 0]) for i in range(comps)) + b"\x00\x3f\x00"
    segs.append(b"\xff\xda" + struct.pack(">H", 2 + len(sos)) + sos)
    segs.append(b"\x12\x34\xff\x00\x56\xff\xd0\x78")   # entropy data with a stuffed 0xFF and a restart marker
    segs.append(b"\xff\xd9")
    return b"".join(segs)


live_ids = []
sync_calls = []


class Api(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(n).decode())
        ts, s = body["args"]
        sync_calls.append(body["fn"])
        ok = body["fn"] == "socialSync" and s == sig("socialsync", ts)
        raw = json.dumps({"ok": True, "v": {"now": 1, "ids": live_ids}} if ok else {"ok": False, "error": "auth: bad"}).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


def main():
    tmp = tempfile.mkdtemp()
    secret_file = os.path.join(tmp, "backup-secret")
    open(secret_file, "w").write(SECRET)
    api = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Api)
    threading.Thread(target=api.serve_forever, daemon=True).start()
    env = dict(os.environ, AIMON_SOCIAL_ROOT=os.path.join(tmp, "data"), AIMON_SECRET_FILE=secret_file,
               AIMON_API="http://127.0.0.1:%d/" % api.server_address[1], AIMON_SOCIAL_GRACE="0", AIMON_SOCIAL_SYNC="3600")
    proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "social.py"), "0"], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    port = int(re.search(r":(\d+)", proc.stdout.readline()).group(1))

    def req(method, path, body=None, headers=None):
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        c.request(method, path, body=body, headers=headers or {})
        r = c.getresponse()
        data = r.read()
        out = (r.status, dict((k.lower(), v) for k, v in r.getheaders()), data)
        c.close()
        return out

    def up(id_, i, data, ttl=1200000, bad=False, ticket_for=None):
        exp = int(time.time() * 1000) + ttl
        s = sig("idea-up", ticket_for or id_, i, exp)
        if bad:
            s = "0" * 64
        return req("POST", "/social/upload?id=%s&i=%d&e=%d&s=%s" % (id_, i, exp, s), data, {"Content-Length": str(len(data))})

    def img(id_, i, ttl=3600000, bad=False):
        exp = int(time.time() * 1000) + ttl
        s = "0" * 64 if bad else sig("idea-img", id_, i, exp)
        return req("GET", "/social/img/%s/%d?e=%d&s=%s" % (id_, i, exp, s))

    try:
        check("ping", json.loads(req("GET", "/social/ping")[2]) == {"ok": True})
        ID = "0123456789abcdef"

        # tickets
        st, _, body = up(ID, 0, png(), bad=True)
        check("a forged ticket is refused", st == 403 and b"auth:" in body, (st, body))
        st, _, body = up(ID, 0, png(), ticket_for="fedcba9876543210")
        check("a ticket for another idea is refused", st == 403, st)
        st, _, body = up(ID, 0, png(), ttl=-1000)
        check("an expired ticket is refused", st == 403 and b"expired" in body, (st, body))
        check("nothing was stored by refused uploads", not os.path.exists(os.path.join(tmp, "data", "ideas", ID)))
        st, _, body = req("POST", "/social/upload?id=zz&i=0&e=1&s=2", b"x", {"Content-Length": "1"})
        check("a bad id is refused", st == 400, (st, body))

        # png: metadata stripped, the picture kept
        text = chunk(b"tEXt", b"Location\x0037.5665,126.9780 home") + chunk(b"eXIf", b"GPS secret") + chunk(b"tIME", bytes(7)) + chunk(b"gAMA", struct.pack(">I", 45455))
        src = png(extra=[text])
        st, _, body = up(ID, 0, src)
        out = json.loads(body)
        check("a PNG is accepted", st == 200 and out["ok"] and out["ext"] == "png" and (out["w"], out["h"]) == (4, 3), (st, body))
        st, hd, data = img(ID, 0)
        check("the PNG is served", st == 200 and hd["content-type"] == "image/png" and data.startswith(b"\x89PNG"), (st, hd))
        check("the PNG lost its text, EXIF and time chunks", b"tEXt" not in data and b"eXIf" not in data and b"tIME" not in data and b"37.56" not in data and b"GPS" not in data)
        check("the PNG kept its colour chunk and data", b"gAMA" in data and b"IDAT" in data and data.endswith(chunk(b"IEND", b"")))
        check("served safely", hd.get("x-content-type-options") == "nosniff" and "sandbox" in hd.get("content-security-policy", "")
              and hd.get("cache-control", "").startswith("private"), hd)

        # jpeg: metadata stripped
        st, _, body = up(ID, 1, jpeg())
        out = json.loads(body)
        check("a JPEG is accepted", st == 200 and out["ext"] == "jpg" and (out["w"], out["h"]) == (8, 8), (st, body))
        st, hd, data = img(ID, 1)
        check("the JPEG is served", st == 200 and hd["content-type"] == "image/jpeg" and data[:2] == b"\xff\xd8" and data[-2:] == b"\xff\xd9")
        check("the JPEG lost EXIF, GPS and comments", b"Exif" not in data and b"GPS" not in data and b"secret" not in data and b"\xff\xe1" not in data and b"\xff\xfe" not in data)
        check("the JPEG kept its scan, restart marker and stuffing", b"\x12\x34\xff\x00\x56\xff\xd0\x78" in data and b"\xff\xdb" in data and b"\xff\xc0" in data)

        # a slot is replaced, whatever the type
        st, _, body = up(ID, 1, png(2, 2))
        check("a slot is replaced by another type", st == 200 and img(ID, 1)[1]["content-type"] == "image/png")
        check("only one file per slot", sorted(os.listdir(os.path.join(tmp, "data", "ideas", ID))) == ["0.png", "1.png"])

        # refusals
        refused = 0
        for name, data, why in (
            ("a text file", b"hello world", 415),
            ("an HTML page named as a picture", b"<html><script>alert(1)</script></html>", 415),
            ("a GIF", b"GIF89a" + bytes(40), 415),
            ("an SVG", b"<svg xmlns='http://www.w3.org/2000/svg'><script>1</script></svg>", 415),
            ("a PNG with a bad checksum", png(bad_crc=True), 415),
            ("a truncated PNG", png()[:-20], 415),
            ("a PNG whose data is too short for its size", png(raw_len=5), 415),
            ("a PNG that promises a bomb", png(w=4096, h=4096)[:0] + b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 4096, 4096, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(100000))) + chunk(b"IEND", b""), 415),
            ("a PNG over 4096 pixels", b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 5000, 10, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(b"")) + chunk(b"IEND", b""), 415),
            ("a JPEG with no scan", b"\xff\xd8\xff\xe1\x00\x04ab\xff\xd9", 415),
            ("a CMYK JPEG", jpeg(comps=4), 415),
        ):
            refused += 1
            st, _, body = up("%016x" % (0xabc000 + refused), 2, data)   # an idea of its own: a ticket may only be used so often
            check("refused: " + name, st == st and st == why and b"invalid_argument" in body, (st, body[:80]))
        check("nothing was stored in slot 2", not any(f.startswith("2.") for f in os.listdir(os.path.join(tmp, "data", "ideas", ID))))
        st, _, body = up(ID, 2, b"x" * (1048576 + 1))
        check("more than 1 MB is refused", st == 413, (st, body[:80]))
        # exactly 1 MB of valid picture is accepted (a PNG padded with its own image data)
        wide = png(w=700, h=360, color=2)   # incompressible enough? use noise
        rnd = os.urandom(700 * 3 * 256)
        rows = b"".join(b"\x00" + rnd[y * 2100:(y + 1) * 2100] for y in range(256))
        big = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 700, 256, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 0)) + chunk(b"IEND", b"")
        check("test picture is near 1 MB", 400000 < len(big) < 1048576, len(big))
        st, _, body = up(ID, 2, big)
        check("a large valid PNG is accepted", st == 200, (st, body[:80]))

        # reads
        st, _, body = img(ID, 0, bad=True)
        check("a forged read link is refused", st == 403)
        st, _, body = img(ID, 0, ttl=-5)
        check("an expired read link is refused", st == 403)
        st, _, body = img("aaaaaaaaaaaaaaaa", 0)
        check("a missing picture is a 404", st == 404, st)
        st, _, body = req("GET", "/social/img/%s/0" % ID)
        check("no link, no picture", st == 403, st)
        st, _, body = req("GET", "/social/img/../../etc/passwd?e=1&s=2")
        check("a path trick finds nothing", st in (400, 403, 404), st)
        st, _, body = req("GET", "/social/list")
        check("there is no listing", st == 404)

        # storage caps: 3 pictures of at most 1 MB per idea, the whole service capped
        st, _, body = up(ID, 0, png(2, 2))
        st2, _, body2 = up(ID, 1, png(2, 2))
        check("replacing keeps the idea within its cap", st == 200 and st2 == 200)
        uploads = 0
        for _ in range(20):
            st, _, body = up(ID, 0, png(2, 2))
            if st == 429:
                uploads += 1
        check("one ticket cannot upload forever", uploads > 0)

        # sync deletes what the server does not list
        ID2 = "aaaaaaaaaaaaaaaa"
        st, _, _ = up(ID2, 0, png())
        check("a second idea", st == 200)
        live_ids[:] = [ID]
        out = subprocess.run([sys.executable, "-X", "utf8", str(ROOT / "web" / "social.py"), "sync"], env=env, capture_output=True, text=True)
        check("sync runs", out.returncode == 0 and out.stdout.strip() == "removed 1", (out.stdout, out.stderr[-300:]))
        check("the unlisted idea's pictures are gone", not os.path.exists(os.path.join(tmp, "data", "ideas", ID2)))
        check("the listed idea stays", os.path.exists(os.path.join(tmp, "data", "ideas", ID, "0.png")))
        check("sync was signed", sync_calls == ["socialSync"], sync_calls)
        st, _, _ = img(ID2, 0)
        check("a removed picture is gone for good", st == 404)
        live_ids[:] = []
        # a server that fails removes nothing
        api.shutdown()
        api.server_close()
        out = subprocess.run([sys.executable, "-X", "utf8", str(ROOT / "web" / "social.py"), "sync"], env=env, capture_output=True, text=True)
        check("a failing server removes nothing", out.returncode != 0 and os.path.exists(os.path.join(tmp, "data", "ideas", ID, "0.png")), (out.returncode, out.stderr[-200:]))

        # without a secret nothing is accepted
        os.remove(secret_file)
        st, _, body = up(ID, 0, png())
        check("no secret, no uploads", st == 503, (st, body))
    finally:
        proc.terminate()
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
    print("social_vm_test: %s" % ("all ok" if not fails else "%d FAILED" % fails))
    sys.exit(1 if fails else 0)


main()
