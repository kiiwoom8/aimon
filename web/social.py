#!/usr/bin/env python3
"""Aimon social uploads: the reference pictures of community species ideas (docs/SERVER.md "Friends, visits, gifts and
ideas"). Apps Script (server/Social.js) owns the ideas and decides who may see what; this program only keeps the files.
It runs beside web/relay.py and web/agenda.py on the web page's VM, behind Caddy (/social/*). Python 3 standard library
only.

    POST /social/upload?id=<16 hex>&i=<0-2>&e=<ms>&s=<sig>   body: one PNG or JPEG, at most 1 MB
                                                  -> {ok, ext, bytes, w, h}
    GET  /social/img/<id>/<i>?e=<ms>&s=<sig>      -> the stored picture (image/png or image/jpeg)
    GET  /social/ping                             -> {ok: true}
    social.py sync                                -> deletes the folders of ideas the server no longer lists

Tickets are HMAC-SHA256 signatures made by the server with the shared secret (/etc/aimon/backup-secret, the same value as
BACKUP_SECRET in server/secret.js): `idea-up\\n<id>\\n<i>\\n<e>` lets one picture be uploaded until `e` (20 minutes),
`idea-img\\n<id>\\n<i>\\n<e>` lets one be read until `e` (an hour; a day in the data export). There is no listing and no
other way to a file: a private idea's pictures cannot be fetched without a link the server gave its author or the admin.

Uploads are validated, never trusted: the type comes from the bytes (not the name or the header); a PNG is rebuilt from its
critical chunks only (IHDR, PLTE, tRNS, IDAT, IEND, and the colour chunks gAMA, cHRM, sRGB), every chunk's CRC is checked
and its image data is inflated against the size its header promises (a bomb or a truncated file is refused); a JPEG is
rebuilt from its table, frame and scan segments only, so EXIF (and the GPS in it), XMP, comments and every other
application segment are dropped. Width and height are at most 4096. Storage is capped (400 ideas, 150 MB in all, 3
pictures of at most 1 MB per idea), and the whole service takes at most 60 uploads a minute. Every picture is served with
`nosniff` and a sandboxing content security policy. The server's own sync (every 10 minutes) deletes the files of ideas
that were deleted, rejected-and-deleted or whose account was removed.
"""
import hashlib
import hmac
import json
import os
import re
import shutil
import struct
import sys
import threading
import time
import urllib.parse
import urllib.request
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
PORT = 8789
ROOT = os.environ.get("AIMON_SOCIAL_ROOT", "/var/lib/aimon-social")
SECRET_FILE = os.environ.get("AIMON_SECRET_FILE", "/etc/aimon/backup-secret")
API = os.environ.get("AIMON_API", "https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec")
SYNC_EVERY = float(os.environ.get("AIMON_SOCIAL_SYNC", "600"))
SYNC_GRACE = float(os.environ.get("AIMON_SOCIAL_GRACE", "1800"))   # a folder younger than this is never removed by a sync

MAX_IMAGE = 1048576          # one picture, bytes (the 1 MB of the brief)
MAX_SIDE = 4096              # pixels
MAX_PIXELS = 16_000_000
PER_IDEA = 3
MAX_IDEAS = 400
MAX_TOTAL = 150 * 1024 * 1024
UPLOADS_PER_MIN = 60
UPLOADS_PER_ID = 12          # a ticket may be reused until it expires, within reason
URL_MAX = 300

ID_RE = re.compile(r"^[0-9a-f]{16}$")


class Bad(Exception):
    def __init__(self, status, text):
        super().__init__(text)
        self.status = status
        self.text = text


def now_ms():
    return int(time.time() * 1000)


def secret():
    try:
        s = open(SECRET_FILE, encoding="ascii").read().strip()
    except OSError:
        raise Bad(503, "unavailable: uploads are not set up")
    if not re.fullmatch(r"[0-9a-f]{64}", s):
        raise Bad(503, "unavailable: uploads are not set up")
    return s


def sign(*lines):
    return hmac.new(secret().encode(), "\n".join(str(x) for x in lines).encode("utf-8"), hashlib.sha256).hexdigest()


def check_ticket(kind, id_, i, exp, sig):
    if not ID_RE.match(id_ or ""):
        raise Bad(400, "invalid_argument: bad id")
    if i not in ("0", "1", "2"):
        raise Bad(400, "invalid_argument: bad slot")
    if not re.fullmatch(r"\d{10,15}", exp or "") or not re.fullmatch(r"[0-9a-f]{64}", sig or ""):
        raise Bad(403, "auth: bad ticket")
    if not hmac.compare_digest(sig, sign(kind, id_, i, exp)):
        raise Bad(403, "auth: bad ticket")
    if int(exp) < now_ms():
        raise Bad(403, "auth: the ticket expired")


# ------------------------------------------------------------------ image validation

PNG_SIG = b"\x89PNG\r\n\x1a\n"
PNG_KEEP = {b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND", b"gAMA", b"cHRM", b"sRGB"}
PNG_CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
PNG_DEPTHS = {0: (1, 2, 4, 8, 16), 2: (8, 16), 3: (1, 2, 4, 8), 4: (8, 16), 6: (8, 16)}


def png_expected(w, h, color, depth, interlace):
    bits = PNG_CHANNELS[color] * depth

    def rows(pw, ph):
        return 0 if pw == 0 or ph == 0 else ph * (1 + (pw * bits + 7) // 8)

    if not interlace:
        return rows(w, h)
    total = 0
    for x0, y0, dx, dy in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)):
        total += rows((w - x0 + dx - 1) // dx, (h - y0 + dy - 1) // dy)
    return total


def clean_png(data):
    if not data.startswith(PNG_SIG):
        raise Bad(415, "invalid_argument: not a PNG")
    pos, out, idat, first, w, h = len(PNG_SIG), [PNG_SIG], [], True, 0, 0
    color = depth = interlace = 0
    ended = False
    while pos + 12 <= len(data):
        (n,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + n]
        crc = data[pos + 8 + n:pos + 12 + n]
        if n > 0x7FFFFFFF or len(body) != n or len(crc) != 4:
            raise Bad(415, "invalid_argument: the PNG is cut short")
        if struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF) != crc:
            raise Bad(415, "invalid_argument: the PNG is damaged")
        pos += 12 + n
        if first:
            if kind != b"IHDR" or n != 13:
                raise Bad(415, "invalid_argument: the PNG has no header")
            w, h, depth, color, comp, filt, interlace = struct.unpack(">IIBBBBB", body)
            if not (0 < w <= MAX_SIDE and 0 < h <= MAX_SIDE and w * h <= MAX_PIXELS):
                raise Bad(415, "invalid_argument: the picture is too large (at most 4096 x 4096)")
            if color not in PNG_CHANNELS or depth not in PNG_DEPTHS[color] or comp or filt or interlace not in (0, 1):
                raise Bad(415, "invalid_argument: an unsupported PNG")
            first = False
        if kind in PNG_KEEP:
            out.append(data[pos - 12 - n:pos])
        if kind == b"IDAT":
            idat.append(body)
        if kind == b"IEND":
            ended = True
            break
    if first or not ended or not idat:
        raise Bad(415, "invalid_argument: the PNG is incomplete")
    want = png_expected(w, h, color, depth, interlace)
    d = zlib.decompressobj()
    try:
        got = d.decompress(b"".join(idat), want + 1)
        ok = len(got) == want and d.eof and not d.unconsumed_tail
    except zlib.error:
        ok = False
    if not ok:
        raise Bad(415, "invalid_argument: the picture data is not valid")
    return b"".join(out), "png", w, h


JPEG_KEEP = {0xC0, 0xC1, 0xC2, 0xC4, 0xDB, 0xDD}


def clean_jpeg(data):
    if data[:3] != b"\xff\xd8\xff":
        raise Bad(415, "invalid_argument: not a JPEG")
    pos, out, size, sos = 2, [b"\xff\xd8"], None, 0
    while pos < len(data):
        if data[pos] != 0xFF:
            raise Bad(415, "invalid_argument: the JPEG is damaged")
        while pos < len(data) and data[pos] == 0xFF:
            pos += 1
        if pos >= len(data):
            break
        m = data[pos]
        pos += 1
        if m == 0xD9:
            break
        if m == 0x01 or 0xD0 <= m <= 0xD7 or m == 0xD8 or m == 0x00:
            continue
        if pos + 2 > len(data):
            raise Bad(415, "invalid_argument: the JPEG is cut short")
        (n,) = struct.unpack(">H", data[pos:pos + 2])
        seg = data[pos + 2:pos + n]
        if n < 2 or len(seg) != n - 2:
            raise Bad(415, "invalid_argument: the JPEG is cut short")
        pos += n
        if 0xC0 <= m <= 0xCF and m not in (0xC4, 0xC8, 0xCC):
            if m not in (0xC0, 0xC1, 0xC2):
                raise Bad(415, "invalid_argument: an unsupported JPEG")
            if len(seg) < 6 or seg[0] not in (8,):
                raise Bad(415, "invalid_argument: an unsupported JPEG")
            h, w = struct.unpack(">HH", seg[1:5])
            if seg[5] not in (1, 3) or not (0 < w <= MAX_SIDE and 0 < h <= MAX_SIDE and w * h <= MAX_PIXELS):
                raise Bad(415, "invalid_argument: the picture is too large (at most 4096 x 4096)")
            size = (w, h)
        keep = m in JPEG_KEEP or m == 0xDA or (m == 0xEE and seg[:5] == b"Adobe")   # Adobe: colour transform only
        if keep:
            out.append(bytes([0xFF, m]) + struct.pack(">H", n) + seg)
        if m == 0xDA:   # the scan: entropy-coded bytes up to the next real marker
            sos += 1
            start = pos
            while pos + 1 < len(data):
                if data[pos] == 0xFF and data[pos + 1] != 0x00 and not 0xD0 <= data[pos + 1] <= 0xD7 and data[pos + 1] != 0xFF:
                    break
                pos += 1
            else:
                pos = len(data)
            out.append(data[start:pos])
    if size is None or not sos:
        raise Bad(415, "invalid_argument: the JPEG is incomplete")
    out.append(b"\xff\xd9")
    return b"".join(out), "jpg", size[0], size[1]


def clean_image(data):
    if data.startswith(PNG_SIG):
        return clean_png(data)
    if data[:3] == b"\xff\xd8\xff":
        return clean_jpeg(data)
    raise Bad(415, "invalid_argument: only PNG and JPEG pictures")


# ------------------------------------------------------------------ storage

lock = threading.Lock()
minute = {"at": 0, "n": 0}
per_id = {}


def idea_dir(id_):
    return os.path.join(ROOT, "ideas", id_)


def usage():
    total, dirs = 0, 0
    base = os.path.join(ROOT, "ideas")
    try:
        names = os.listdir(base)
    except OSError:
        return 0, 0
    for name in names:
        dirs += 1
        for root, _, files in os.walk(os.path.join(base, name)):
            for f in files:
                try:
                    total += os.path.getsize(os.path.join(root, f))
                except OSError:
                    pass
    return total, dirs


def do_upload(query, raw):
    q = urllib.parse.parse_qs(query, keep_blank_values=True)
    get = lambda k: (q.get(k) or [""])[0]
    id_, i, exp, sig = get("id"), get("i"), get("e"), get("s")
    check_ticket("idea-up", id_, i, exp, sig)
    with lock:
        t = int(time.time() // 60)
        if minute["at"] != t:
            minute["at"], minute["n"] = t, 0
        minute["n"] += 1
        if minute["n"] > UPLOADS_PER_MIN:
            raise Bad(429, "busy: too many uploads, try again in a minute")
        per_id[id_] = per_id.get(id_, 0) + 1
        if per_id[id_] > UPLOADS_PER_ID:
            raise Bad(429, "busy: too many uploads for this idea")
        if len(per_id) > 5000:
            per_id.clear()
    if not raw:
        raise Bad(400, "invalid_argument: no picture")
    body, ext, w, h = clean_image(raw)
    with lock:
        d = idea_dir(id_)
        total, dirs = usage()
        existed = os.path.isdir(d)
        mine = sum(os.path.getsize(os.path.join(d, f)) for f in os.listdir(d)) if existed else 0
        if (not existed and dirs >= MAX_IDEAS) or total + len(body) > MAX_TOTAL or mine + len(body) > PER_IDEA * MAX_IMAGE:
            raise Bad(507, "busy: the storage is full")
        os.makedirs(d, mode=0o700, exist_ok=True)
        for old in os.listdir(d):   # one picture per slot, whatever its type
            if old.split(".")[0] == i:
                os.remove(os.path.join(d, old))
        tmp = os.path.join(d, ".%s.tmp" % i)
        with open(tmp, "wb") as f:
            f.write(body)
        os.replace(tmp, os.path.join(d, "%s.%s" % (i, ext)))
    return {"ok": True, "ext": ext, "bytes": len(body), "w": w, "h": h}


def find_image(id_, i):
    d = idea_dir(id_)
    for ext, ctype in (("png", "image/png"), ("jpg", "image/jpeg")):
        p = os.path.join(d, "%s.%s" % (i, ext))
        if os.path.isfile(p):
            return p, ctype
    return None, None


def api(fn, *args, timeout=60):
    body = json.dumps({"fn": fn, "args": list(args)}).encode("utf-8")
    req = urllib.request.Request(API, data=body, headers={"Content-Type": "text/plain;charset=utf-8", "User-Agent": "aimon-social"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        out = json.loads(r.read().decode("utf-8"))
    if not out.get("ok"):
        raise RuntimeError(str(out.get("error")))
    return out["v"]


def sync():
    """Deletes the folders of ideas the server does not list any more. A failing server removes nothing."""
    ts = now_ms()
    v = api("socialSync", ts, sign("socialsync", ts))
    live = set(v.get("ids") or [])
    removed = 0
    base = os.path.join(ROOT, "ideas")
    try:
        names = os.listdir(base)
    except OSError:
        return 0
    for name in names:
        p = os.path.join(base, name)
        if not ID_RE.match(name) or name in live:
            continue
        try:
            if time.time() - os.path.getmtime(p) < SYNC_GRACE:
                continue
        except OSError:
            continue
        shutil.rmtree(p, ignore_errors=True)
        removed += 1
    with lock:
        for k in [k for k in per_id if k not in live]:
            del per_id[k]
    return removed


def sync_loop():
    time.sleep(30)
    while True:
        try:
            n = sync()
            if n:
                print("social: removed %d idea folder(s)" % n, file=sys.stderr, flush=True)
        except Exception as e:   # noqa: BLE001 - a failing server is retried at the next round
            print("social: sync failed: %s" % type(e).__name__, file=sys.stderr, flush=True)
        time.sleep(SYNC_EVERY)


# ------------------------------------------------------------------ http

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "aimon-social"
    sys_version = ""
    timeout = 30

    def log_message(self, *a):   # no request line is logged: the query holds a signed ticket
        pass

    def send(self, status, data, ctype="application/json; charset=utf-8", extra=None):
        raw = data.encode("utf-8") if isinstance(data, str) else data
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(raw)

    def reply(self, status, obj):
        self.send(status, json.dumps(obj, separators=(",", ":"), ensure_ascii=False))

    def fail(self, e):
        self.reply(e.status, {"ok": False, "error": e.text})

    def do_GET(self):
        path, _, query = self.path.partition("?")
        try:
            if len(self.path) > URL_MAX:
                raise Bad(414, "invalid_argument: address too long")
            m = re.fullmatch(r"/social/img/([0-9a-f]{16})/([0-2])", path)
            if path == "/social/ping":
                self.reply(200, {"ok": True})
            elif m:
                q = urllib.parse.parse_qs(query)
                check_ticket("idea-img", m.group(1), m.group(2), (q.get("e") or [""])[0], (q.get("s") or [""])[0])
                p, ctype = find_image(m.group(1), m.group(2))
                if not p:
                    raise Bad(404, "not_found: no such picture")
                with open(p, "rb") as f:
                    data = f.read()
                self.send(200, data, ctype, {
                    "Cache-Control": "private, max-age=600",
                    "Content-Security-Policy": "default-src 'none'; sandbox",
                    "Cross-Origin-Resource-Policy": "same-origin",
                    "Content-Disposition": "inline",
                })
            else:
                raise Bad(404, "not_found: no such path")
        except Bad as e:
            self.fail(e)
        except Exception as e:   # noqa: BLE001
            print("social: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})

    def do_POST(self):
        path, _, query = self.path.partition("?")
        try:
            if path != "/social/upload":
                raise Bad(404, "not_found: no such path")
            try:
                n = int(self.headers.get("Content-Length", "-1"))
            except ValueError:
                n = -1
            if n < 0 or n > MAX_IMAGE:
                if 0 < n <= 4 * MAX_IMAGE:   # read what a client is still sending, so it can see the answer
                    left = n
                    while left > 0:
                        got = self.rfile.read(min(65536, left))
                        if not got:
                            break
                        left -= len(got)
                else:
                    self.close_connection = True
                raise Bad(413, "invalid_argument: a picture is at most 1 MB")
            raw = self.rfile.read(n) if n else b""
            if len(raw) != n:
                raise Bad(400, "invalid_argument: the picture was cut short")
            self.reply(200, do_upload(query, raw))
        except Bad as e:
            self.fail(e)
        except Exception as e:   # noqa: BLE001
            print("social: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "sync":
        print("removed %d" % sync())
        return
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    os.makedirs(os.path.join(ROOT, "ideas"), mode=0o700, exist_ok=True)
    threading.Thread(target=sync_loop, daemon=True).start()
    srv = ThreadingHTTPServer((HOST, port), Handler)
    srv.daemon_threads = True
    print("social: listening on %s:%d" % (HOST, srv.server_address[1]), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
