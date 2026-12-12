#!/usr/bin/env python3
"""Aimon parcels: the bytes of a file one device of an account sends to another, carried by the pet (docs/SERVER.md
"Parcels"). Apps Script (server/Parcel.js) owns the parcels and decides who may send and take what; this program only
keeps the files for a day. It runs beside web/relay.py, web/agenda.py and web/social.py on the web page's VM, behind
Caddy (/parcel/*). Python 3 standard library only.

    POST /parcel/up/<id>?n=<bytes>&e=<ms>&s=<sig>    body: the file, exactly n bytes      -> {ok, bytes}
    GET  /parcel/get/<id>?e=<ms>&s=<sig>             -> the file (application/octet-stream, attachment)
    POST /parcel/del/<id>?e=<ms>&s=<sig>             -> {ok}  the receiver saved it (the same ticket as get)
    GET  /parcel/ping                                -> {ok: true}
    parcel.py sweep                                  -> deletes what is past its day now

Tickets are HMAC-SHA256 signatures made by the server with the shared secret (/etc/aimon/backup-secret, the same value as
BACKUP_SECRET in server/secret.js): `parcel-up\\n<id>\\n<n>\\n<e>` lets one file of exactly n bytes be uploaded once until
`e` (30 minutes), `parcel-get\\n<id>\\n<e>` lets it be read (and deleted) until `e` (an hour). There is no listing and no
other way to a file. The file name and type stay with Apps Script: this service keeps bytes under a random id only, and
serves them as an attachment of type application/octet-stream with `nosniff` and a sandboxing content security policy, so
nothing uploaded can run as a page on this host.

Limits: 50 MB a file, or the size a ticket with `m` names (at most 1 GB; Plus accounts, server/Plus.js: the server signs
`parcel-up\\n<id>\\n<n>\\n<e>\\nmax\\n<m>` then, and a file over 50 MB without a valid `m` is refused; the Caddy route's max_size
allows the 1 GB), 2 GB in all and at least 2 GB of the disk left free, 30
uploads a minute and 4 at a time for the whole service. A file is deleted when the receiver says it saved it, and in any
case 24 hours after its upload (a sweep every 10 minutes); an upload that never finished goes after an hour.
"""
import hashlib
import hmac
import json
import os
import re
import shutil
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
PORT = 8790
ROOT = os.environ.get("AIMON_PARCEL_ROOT", "/var/lib/aimon-parcel")
SECRET_FILE = os.environ.get("AIMON_SECRET_FILE", "/etc/aimon/backup-secret")

MAX_FILE = int(os.environ.get("AIMON_PARCEL_MAX", str(50 * 1024 * 1024)))          # server/Parcel.js PARCEL_.MAX_BYTES
MAX_PLUS = int(os.environ.get("AIMON_PARCEL_MAX_PLUS", str(1024 * 1024 * 1024)))    # server/Plus.js LIMITS_.plus.parcelBytes
MAX_TOTAL = int(os.environ.get("AIMON_PARCEL_TOTAL", str(2 * 1024 * 1024 * 1024)))
MIN_FREE = int(os.environ.get("AIMON_PARCEL_FREE", str(2 * 1024 * 1024 * 1024)))   # the disk keeps this much free
KEEP_MS = 24 * 3600 * 1000 + 10 * 60 * 1000    # a parcel lives a day (Parcel.js TTL) and ten minutes of slack
PART_MS = 3600 * 1000                          # an upload that never finished
SWEEP_EVERY = float(os.environ.get("AIMON_PARCEL_SWEEP", "600"))
UPLOADS_PER_MIN = 30
UPLOADS_AT_ONCE = 4
CHUNK = 256 * 1024
URL_MAX = 300

ID_RE = re.compile(r"^[0-9a-f]{16}$")
_lock = threading.Lock()
_recent = []      # upload start times (ms), the last minute
_running = 0      # uploads in progress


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
        raise Bad(503, "unavailable: parcels are not set up")
    if not re.fullmatch(r"[0-9a-f]{64}", s):
        raise Bad(503, "unavailable: parcels are not set up")
    return s


def sign(*lines):
    return hmac.new(secret().encode(), "\n".join(str(x) for x in lines).encode("utf-8"), hashlib.sha256).hexdigest()


def check_ticket(lines, exp, sig, tail=()):
    if not re.fullmatch(r"\d{10,15}", exp or "") or not re.fullmatch(r"[0-9a-f]{64}", sig or ""):
        raise Bad(403, "auth: bad ticket")
    if not hmac.compare_digest(sig, sign(*lines, exp, *tail)):
        raise Bad(403, "auth: bad ticket")
    if int(exp) < now_ms():
        raise Bad(403, "auth: the ticket expired")


def query(q):
    v = urllib.parse.parse_qs(q)
    return lambda k: (v.get(k) or [""])[0]


def folder(id_):
    return os.path.join(ROOT, "p", id_)


def data_path(id_):
    return os.path.join(folder(id_), "data")


def used():
    total = 0
    base = os.path.join(ROOT, "p")
    try:
        names = os.listdir(base)
    except OSError:
        return 0
    for n in names:
        d = os.path.join(base, n)
        try:
            for f in os.listdir(d):
                total += os.path.getsize(os.path.join(d, f))
        except OSError:
            pass
    tone_root = os.path.join(ROOT, "tones")
    for directory, _, files in os.walk(tone_root):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(directory, name))
            except OSError:
                pass
    return total


def sweep(now=None):
    """deletes files past their day and uploads that never finished; returns how many folders went"""
    now = now_ms() if now is None else now
    base = os.path.join(ROOT, "p")
    gone = 0
    try:
        names = os.listdir(base)
    except OSError:
        return 0
    for n in names:
        d = os.path.join(base, n)
        if not ID_RE.match(n):
            continue
        done = os.path.join(d, "data")
        try:
            if os.path.exists(done):
                old = now - os.path.getmtime(done) * 1000 > KEEP_MS
            else:
                old = now - os.path.getmtime(d) * 1000 > PART_MS
        except OSError:
            continue
        if old:
            shutil.rmtree(d, ignore_errors=True)
            gone += 1
    return gone


def sweep_loop():
    while True:
        try:
            n = sweep()
            if n:
                print("parcel: swept %d" % n, flush=True)
        except Exception as e:   # noqa: BLE001
            print("parcel: sweep failed: %s" % type(e).__name__, file=sys.stderr, flush=True)
        time.sleep(SWEEP_EVERY)


def admit():
    """a slot for one upload: the service-wide rate and concurrency limits"""
    global _running
    t = now_ms()
    with _lock:
        while _recent and t - _recent[0] > 60000:
            _recent.pop(0)
        if len(_recent) >= UPLOADS_PER_MIN or _running >= UPLOADS_AT_ONCE:
            raise Bad(429, "busy: too many uploads right now, try again in a minute")
        _recent.append(t)
        _running += 1


def leave():
    global _running
    with _lock:
        _running = max(0, _running - 1)


# ------------------------------------------------------------------ http

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "aimon-parcel"
    sys_version = ""
    timeout = 60

    def log_message(self, *a):   # no request line is logged: the query holds a signed ticket
        pass

    def head(self, status, ctype, length, extra=None):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(length))
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()

    def reply(self, status, obj):
        raw = json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        self.head(status, "application/json; charset=utf-8", len(raw))
        if self.command != "HEAD":
            self.wfile.write(raw)

    def drain(self, n):
        """reads what a client is still sending (up to MAX_FILE), so it sees the answer; else closes"""
        if 0 < n <= max(MAX_FILE, MAX_PLUS):
            left = n
            while left > 0:
                got = self.rfile.read(min(CHUNK, left))
                if not got:
                    break
                left -= len(got)
        else:
            self.close_connection = True

    def route(self):
        path, _, q = self.path.partition("?")
        if len(self.path) > URL_MAX:
            raise Bad(414, "invalid_argument: address too long")
        m = re.fullmatch(r"/parcel/(up|get|del)/([0-9a-f]{16})", path)
        return path, (m.group(1), m.group(2)) if m else (None, None), query(q)

    def do_GET(self):
        if self.path.startswith("/parcel/tone/"):
            self.tone("get")
            return
        try:
            path, (op, id_), q = self.route()
            if path == "/parcel/ping":
                self.reply(200, {"ok": True})
                return
            if op != "get":
                raise Bad(404, "not_found: no such path")
            check_ticket(("parcel-get", id_), q("e"), q("s"))
            p = data_path(id_)
            try:
                f = open(p, "rb")
            except OSError:
                raise Bad(404, "not_found: no such parcel")
            with f:
                size = os.fstat(f.fileno()).st_size
                self.head(200, "application/octet-stream", size, {
                    "Content-Disposition": "attachment; filename=\"parcel\"",
                    "Content-Security-Policy": "default-src 'none'; sandbox",
                    "Cross-Origin-Resource-Policy": "same-origin",
                })
                while True:
                    b = f.read(CHUNK)
                    if not b:
                        break
                    self.wfile.write(b)
        except Bad as e:
            self.reply(e.status, {"ok": False, "error": e.text})
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:   # noqa: BLE001
            print("parcel: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})

    def do_POST(self):
        if self.path.startswith(("/parcel/tone-up/", "/parcel/tone-del/")):
            self.tone("post")
            return
        try:
            n = int(self.headers.get("Content-Length", "-1"))
        except ValueError:
            n = -1
        try:
            path, (op, id_), q = self.route()
            if op == "del":
                self.drain(n)
                check_ticket(("parcel-get", id_), q("e"), q("s"))
                shutil.rmtree(folder(id_), ignore_errors=True)
                self.reply(200, {"ok": True})
                return
            if op != "up":
                self.drain(n)
                raise Bad(404, "not_found: no such path")
            want = q("n")
            if not re.fullmatch(r"[1-9]\d{0,9}", want):
                self.drain(n)
                raise Bad(400, "invalid_argument: bad size")
            cap = MAX_FILE
            try:
                m = q("m")
                if m:   # a Plus ticket: the allowed size is signed with the rest
                    if not re.fullmatch(r"[1-9]\d{0,10}", m) or int(m) > MAX_PLUS:
                        raise Bad(403, "auth: bad ticket")
                    check_ticket(("parcel-up", id_, want), q("e"), q("s"), ("max", m))
                    cap = int(m)
                else:
                    check_ticket(("parcel-up", id_, want), q("e"), q("s"))
            except Bad:
                self.drain(n)
                raise
            want = int(want)
            if n != want:
                self.drain(n)
                raise Bad(400, "invalid_argument: the body is not the size the ticket names")
            if want > cap:
                self.drain(n)
                raise Bad(413, "invalid_argument: a file is at most %d MB" % (cap // (1024 * 1024)))
            self.reply(200, self.upload(id_, want))
        except Bad as e:
            self.reply(e.status, {"ok": False, "error": e.text})
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:   # noqa: BLE001
            print("parcel: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})

    def tone(self, method):
        n = -1
        part = None
        admitted = False
        try:
            path, _, query_string = self.path.partition("?")
            if len(self.path) > URL_MAX:
                raise Bad(414, "invalid_argument: address too long")
            m = re.fullmatch(r"/parcel/(tone-up|tone|tone-del)/([0-9a-f]{64})/([0-9a-f]{64})", path)
            if not m:
                raise Bad(404, "not_found: no such path")
            op, account, key = m.groups()
            if (method == "get") != (op == "tone"):
                raise Bad(404, "not_found: no such path")
            q = query(query_string)
            if method == "post":
                try:
                    n = int(self.headers.get("Content-Length", "-1"))
                except ValueError:
                    n = -1
            d = os.path.join(ROOT, "tones", account)
            target = os.path.join(d, key)
            if op == "tone-up":
                want = q("n")
                if not re.fullmatch(r"[1-9]\d{0,9}", want):
                    raise Bad(400, "invalid_argument: bad size")
                check_ticket(("tone-up", account, key, want), q("e"), q("s"))
                size = int(want)
                if size > 40 * 1024 * 1024:
                    raise Bad(413, "invalid_argument: a tone is at most 40 MiB")
                if n != size:
                    raise Bad(400, "invalid_argument: body size mismatch")
                if used() + size > MAX_TOTAL or shutil.disk_usage(ROOT).free - size < MIN_FREE:
                    raise Bad(507, "busy: the parcel store is full")
                admit()
                admitted = True
                os.makedirs(d, mode=0o700, exist_ok=True)
                part = os.path.join(d, key + ".part." + str(threading.get_ident()))
                digest = hashlib.sha256()
                remaining = size
                with open(part, "wb") as f:
                    while remaining:
                        chunk = self.rfile.read(min(CHUNK, remaining))
                        if not chunk:
                            break
                        digest.update(chunk)
                        f.write(chunk)
                        remaining -= len(chunk)
                n = 0
                if remaining or digest.hexdigest() != key:
                    raise Bad(400, "invalid_argument: tone checksum or size mismatch")
                os.replace(part, target)
                part = None
                self.reply(200, {"ok": True, "bytes": size, "r": sign("tone-ok", account, key, size, q("e"))})
                return
            if op == "tone-del":
                check_ticket(("tone-del", account, key), q("e"), q("s"))
                if n > 0:
                    self.drain(n)
                    n = 0
                try:
                    os.remove(target)
                except FileNotFoundError:
                    pass
                self.reply(200, {"ok": True})
                return
            check_ticket(("tone-get", account, key), q("e"), q("s"))
            try:
                f = open(target, "rb")
            except OSError:
                raise Bad(404, "not_found: no such tone")
            with f:
                self.head(200, "application/octet-stream", os.fstat(f.fileno()).st_size, {
                    "Content-Disposition": "attachment; filename=\"tone\"",
                    "Content-Security-Policy": "default-src 'none'; sandbox",
                    "Cross-Origin-Resource-Policy": "same-origin",
                })
                while True:
                    chunk = f.read(CHUNK)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
        except Bad as e:
            if n > 0:
                self.drain(n)
            self.reply(e.status, {"ok": False, "error": e.text})
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:
            print("parcel tone: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.close_connection = True
        finally:
            if part and os.path.exists(part):
                os.remove(part)
            if admitted:
                leave()

    def upload(self, id_, n):
        d = folder(id_)
        if os.path.exists(os.path.join(d, "data")):
            self.drain(n)
            raise Bad(409, "invalid_argument: this parcel is already uploaded")
        try:
            free = shutil.disk_usage(ROOT).free
        except OSError:
            free = 0
        if used() + n > MAX_TOTAL or free - n < MIN_FREE:
            self.drain(n)
            raise Bad(507, "busy: the parcel store is full, try again later")
        admit()
        try:
            os.makedirs(d, mode=0o700, exist_ok=True)
            part = os.path.join(d, "part.%d" % threading.get_ident())
            left = n
            try:
                with open(part, "wb") as f:
                    while left > 0:
                        b = self.rfile.read(min(CHUNK, left))
                        if not b:
                            break
                        f.write(b)
                        left -= len(b)
                if left:
                    raise Bad(400, "invalid_argument: the file was cut short")
                os.replace(part, os.path.join(d, "data"))
            finally:
                if os.path.exists(part):
                    os.remove(part)
        finally:
            leave()
        return {"ok": True, "bytes": n}


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "sweep":
        print("swept %d" % sweep())
        return
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    os.makedirs(os.path.join(ROOT, "p"), mode=0o700, exist_ok=True)
    threading.Thread(target=sweep_loop, daemon=True).start()
    srv = ThreadingHTTPServer((HOST, port), Handler)
    srv.daemon_threads = True
    print("parcel: listening on %s:%d" % (HOST, srv.server_address[1]), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
