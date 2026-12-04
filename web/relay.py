#!/usr/bin/env python3
"""Aimon relay: the fast lane between one account's devices (docs/SERVER.md "Relay").

Apps Script stays the authority for who holds the pet; every call to it takes 1.2-1.7 s from Korea. This relay only
carries short messages between the devices of one account so they can act before Apps Script's answers arrive.
It knows nothing of accounts: a channel is a 64-hex string the account's signed-in devices and web sessions were given
(server/Code.js `relay`), and holding it is the whole credential. Channel strings are never logged.

    POST /relay/send  {"ch": <64 hex>, "m": {...}}            -> {"ok": true, "id": n, "now": ms}
    POST /relay/wait  {"ch": <64 hex>, "after": id, "ms": n}  -> {"ok": true, "last": id, "now": ms, "msgs": [...]}
    GET  /relay/ping                                          -> {"ok": true}

send stamps `id` (increasing: one counter for the whole relay, seeded from the clock, so an id stays valid when an idle
channel is dropped or the relay restarts) and `at` (ms) on a copy of `m`, keeps the last 32 messages of a channel for
60 s and wakes every waiter of the channel. wait answers at once when messages with id > after exist, else when one
arrives or after `ms` (<= 25000; msgs is empty then). after = -1 only asks for `last`. Bodies are JSON sent as
text/plain (a simple CORS request). Python 3 standard library only; HTTP/1.1 with keep-alive. Caddy (web/Caddyfile)
forwards /relay/* here; this listens on 127.0.0.1 only.

Release watcher (2026-12-04, docs/SERVER.md "Instant updates"): once a minute for everyone, never per device, the relay reads
the two public release files the devices update from (the phone's version.json, the PC's Aimon.exe.sha256) with
If-None-Match. When one names another build than the last look, every live channel gets {"t": "update", "os": "android" |
"pc", "v": the build} (no `by`, no `k`: builds that do not know the type ignore it, and a device only starts its own
update check). The first look after a start only learns the current build. AIMON_RELAY_WATCH (a JSON object
{"android": url, "pc": url}) and AIMON_RELAY_WATCH_S (the pause, seconds) replace the addresses and the pause in the tests.
"""
import asyncio
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
from collections import deque

HOST = "127.0.0.1"
PORT = 8787
MAX_BODY = 4096          # bytes of a request body
MAX_MSG = 512            # UTF-8 bytes of one message (the clip, notif, find ... types, docs/SERVER.md "Handoff"): 2,000 channels x 32 kept stay near 33 MB (MemoryMax 64M)
MAX_HEADERS = 8192       # bytes of a request line plus headers
MAX_CHANNELS = 2000
MAX_WAITERS = 20         # per channel
MAX_CONNS = 600
SEND_LIMIT = 30          # sends per channel per SEND_WINDOW seconds
SEND_WINDOW = 10.0
KEEP = 32                # messages kept per channel
TTL_MS = 60000           # ... for this long
WAIT_MAX_MS = 25000
IDLE_S = 300.0           # a keep-alive connection with no request for this long is closed
HEAD_S = 20.0            # a request's headers and body must arrive within this
CH_RE = re.compile(r"^[0-9a-f]{64}$")
WATCH_S = 60.0           # the release watcher's pause
WATCH_FIRST_S = 5.0      # ... before its first look after a start
WATCH_MAX = 64 * 1024    # bytes read of a release file
WATCH_URLS = {
    "android": "https://github.com/kiiwoom8/aimon-releases/releases/download/android-latest/version.json",
    "pc": "https://github.com/kiiwoom8/aimon-releases/releases/latest/download/Aimon.exe.sha256"}
HEX64 = re.compile(r"^[0-9a-f]{64}")

_next_id = int(time.time() * 1000)   # last id handed out
chans = {}                           # ch -> Chan
conns = 0


def now_ms():
    return int(time.time() * 1000)


class Chan:
    __slots__ = ("msgs", "waiters", "sends", "touched")

    def __init__(self):
        self.msgs = deque(maxlen=KEEP)   # dicts with id and at
        self.waiters = []                # futures to wake
        self.sends = deque()             # monotonic times of recent sends
        self.touched = time.monotonic()

    def live(self, t_ms):
        while self.msgs and t_ms - self.msgs[0]["at"] > TTL_MS:
            self.msgs.popleft()
        return self.msgs


class Bad(Exception):
    def __init__(self, status, text):
        Exception.__init__(self, text)
        self.status = status
        self.text = text


def sweep():
    """drops channels with no waiter and no live message"""
    t = now_ms()
    for ch in [c for c, v in chans.items() if not v.waiters and not v.live(t)]:
        del chans[ch]


def get_chan(ch, create):
    c = chans.get(ch)
    if c is None and create:
        if len(chans) >= MAX_CHANNELS:
            sweep()
        if len(chans) >= MAX_CHANNELS:
            raise Bad(503, "busy: too many channels")
        c = chans[ch] = Chan()
    if c is not None:
        c.touched = time.monotonic()
    return c


def check_ch(body):
    ch = body.get("ch")
    if not isinstance(ch, str) or not CH_RE.match(ch):
        raise Bad(400, "invalid_argument: ch must be 64 hex digits")
    return ch


def do_send(body):
    global _next_id
    ch = check_ch(body)
    m = body.get("m")
    if not isinstance(m, dict):
        raise Bad(400, "invalid_argument: m must be an object")
    if len(json.dumps(m, separators=(",", ":"), ensure_ascii=False).encode("utf-8")) > MAX_MSG:   # UTF-8 bytes, not \u escapes
        raise Bad(400, "invalid_argument: m is larger than %d bytes" % MAX_MSG)
    c = get_chan(ch, True)
    t = time.monotonic()
    while c.sends and t - c.sends[0] > SEND_WINDOW:
        c.sends.popleft()
    if len(c.sends) >= SEND_LIMIT:
        raise Bad(429, "rate: too many messages")
    c.sends.append(t)
    _next_id += 1
    msg = dict(m)
    msg["id"] = _next_id
    msg["at"] = now_ms()
    c.msgs.append(msg)
    for fut in c.waiters:
        if not fut.done():
            fut.set_result(None)
    c.waiters = []
    return {"ok": True, "id": _next_id, "now": msg["at"]}


async def do_wait(body):
    ch = check_ch(body)
    after, ms = body.get("after"), body.get("ms", WAIT_MAX_MS)
    if isinstance(after, bool) or not isinstance(after, int):
        raise Bad(400, "invalid_argument: after must be an integer")
    if isinstance(ms, bool) or not isinstance(ms, (int, float)) or ms < 0:
        raise Bad(400, "invalid_argument: ms must be a number")
    ms = min(float(ms), WAIT_MAX_MS)

    def answer(c):
        t = now_ms()
        msgs = [dict(m) for m in c.live(t) if m["id"] > after] if c else []
        last = msgs[-1]["id"] if msgs else _next_id
        return {"ok": True, "last": last, "now": t, "msgs": msgs}

    c = get_chan(ch, False)
    if after < 0:
        return {"ok": True, "last": _next_id, "now": now_ms(), "msgs": []}
    out = answer(c)
    if out["msgs"] or ms <= 0:
        return out
    c = get_chan(ch, True)
    if len(c.waiters) >= MAX_WAITERS:
        raise Bad(429, "rate: too many waiters")
    fut = asyncio.get_running_loop().create_future()
    c.waiters.append(fut)
    try:
        await asyncio.wait_for(asyncio.shield(fut), ms / 1000.0)
    except asyncio.TimeoutError:
        pass
    finally:
        if fut in c.waiters:
            c.waiters.remove(fut)
        if not fut.done():
            fut.cancel()
    return answer(chans.get(ch))


def broadcast(m):
    """puts m into every live channel (one with a waiter or a message kept), at once and outside the send limit; one id for
    all (ids still increase per channel). Returns the number of channels."""
    global _next_id
    _next_id += 1
    at = now_ms()
    n = 0
    for c in list(chans.values()):
        msg = dict(m)
        msg["id"] = _next_id
        msg["at"] = at
        c.msgs.append(msg)
        for fut in c.waiters:
            if not fut.done():
                fut.set_result(None)
        c.waiters = []
        n += 1
    return n


def release_build(os_name, data):
    """the build a release file names: the phone's versionCode (an int), the PC's sha256 (its first 16 hex digits); None
    when the file is not what it should be"""
    try:
        text = data.decode("utf-8")
        if os_name == "android":
            v = json.loads(text).get("versionCode")
            return v if isinstance(v, int) and not isinstance(v, bool) and v > 0 else None
        m = HEX64.match(text.strip().lower())
        return m.group(0)[:16] if m else None
    except (ValueError, UnicodeDecodeError, AttributeError):
        return None


def fetch_release(url, etag):
    """(status, body, etag); 304 when the file is as the etag says. Blocking: run in a thread."""
    req = urllib.request.Request(url, headers={"User-Agent": "aimon-relay", "Cache-Control": "no-cache"})
    if etag:
        req.add_header("If-None-Match", etag)
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return r.status, r.read(WATCH_MAX), r.headers.get("ETag") or ""
    except urllib.error.HTTPError as e:
        if e.code == 304:
            return 304, b"", etag
        raise


async def watch_once(urls, seen, etags, fetch=fetch_release):
    """one look at each release file; a changed build is broadcast (the first one seen is not). Returns the messages sent."""
    sent = []
    loop = asyncio.get_running_loop()
    for os_name, url in urls.items():
        try:
            status, data, tag = await loop.run_in_executor(None, fetch, url, etags.get(os_name, ""))
        except Exception as e:   # a GitHub hiccup: the next minute looks again
            print("relay: watch %s failed: %s" % (os_name, type(e).__name__), file=sys.stderr, flush=True)
            continue
        if status == 304:
            continue
        build = release_build(os_name, data)
        if build is None:
            continue
        etags[os_name] = tag
        old = seen.get(os_name)
        seen[os_name] = build
        if old is not None and old != build:
            m = {"t": "update", "os": os_name, "v": build}
            n = broadcast(m)
            sent.append(m)
            print("relay: %s release changed, told %d channels" % (os_name, n), flush=True)
    return sent


async def watcher():
    urls = dict(WATCH_URLS)
    every = WATCH_S
    try:
        over = json.loads(os.environ.get("AIMON_RELAY_WATCH", "null"))
        if isinstance(over, dict):
            urls = {k: v for k, v in over.items() if k in ("android", "pc") and isinstance(v, str)}
        every = float(os.environ.get("AIMON_RELAY_WATCH_S", WATCH_S))
    except ValueError:
        pass
    seen, etags = {}, {}
    await asyncio.sleep(min(WATCH_FIRST_S, every))
    while True:
        try:
            await watch_once(urls, seen, etags)
        except Exception as e:   # never ends the watcher
            print("relay: watch internal %s" % type(e).__name__, file=sys.stderr, flush=True)
        await asyncio.sleep(every)


def respond(status, obj, keep, extra=""):
    reason = {200: "OK", 204: "No Content", 400: "Bad Request", 404: "Not Found", 405: "Method Not Allowed",
              429: "Too Many Requests", 500: "Internal Server Error", 503: "Service Unavailable"}.get(status, "Error")
    data = b"" if obj is None else json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    head = ("HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %d\r\n"
            "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: %s\r\n%s\r\n"
            % (status, reason, len(data), "keep-alive" if keep else "close", extra))
    return head.encode("ascii") + data


def error(status, text, keep):
    return respond(status, {"ok": False, "error": text}, keep)


async def handle(reader, writer):
    global conns
    if conns >= MAX_CONNS:
        writer.close()
        return
    conns += 1
    try:
        while True:
            try:
                raw = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), IDLE_S)
            except (asyncio.TimeoutError, asyncio.IncompleteReadError, ConnectionError):
                break
            except (asyncio.LimitOverrunError, ValueError):
                writer.write(error(400, "invalid_argument: headers too large", False))
                break
            lines = raw.decode("latin-1").split("\r\n")
            parts = lines[0].split(" ")
            if len(parts) != 3 or not parts[2].startswith("HTTP/1."):
                writer.write(error(400, "invalid_argument: bad request", False))
                break
            method, path = parts[0], parts[1].split("?", 1)[0]
            hdr = {}
            for ln in lines[1:]:
                if ":" in ln:
                    k, v = ln.split(":", 1)
                    hdr[k.strip().lower()] = v.strip()
            keep = hdr.get("connection", "").lower() != "close" and parts[2] == "HTTP/1.1"
            length = 0
            if "content-length" in hdr:
                try:
                    length = int(hdr["content-length"])
                except ValueError:
                    length = -1
            if length < 0 or length > MAX_BODY or "transfer-encoding" in hdr:
                writer.write(error(400, "invalid_argument: body too large or unsized", False))
                break
            try:
                body_raw = await asyncio.wait_for(reader.readexactly(length), HEAD_S) if length else b""
            except (asyncio.TimeoutError, asyncio.IncompleteReadError, ConnectionError):
                break
            try:
                if method == "OPTIONS":
                    out = respond(204, None, keep, "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                                  "Access-Control-Allow-Headers: Content-Type\r\nAccess-Control-Max-Age: 86400\r\n")
                elif path == "/relay/ping" and method == "GET":
                    out = respond(200, {"ok": True}, keep)
                elif path in ("/relay/send", "/relay/wait"):
                    if method != "POST":
                        raise Bad(405, "invalid_argument: POST only")
                    try:
                        body = json.loads(body_raw.decode("utf-8"))
                    except (ValueError, UnicodeDecodeError):
                        raise Bad(400, "invalid_argument: body is not JSON")
                    if not isinstance(body, dict):
                        raise Bad(400, "invalid_argument: body must be an object")
                    res = do_send(body) if path == "/relay/send" else await do_wait(body)
                    out = respond(200, res, keep)
                else:
                    raise Bad(404, "not_found: no such path")
            except Bad as e:
                out = error(e.status, e.text, keep)
            except Exception as e:   # never takes the server down; the text carries no channel
                print("relay: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
                out = error(500, "internal: error", keep)
            writer.write(out)
            await writer.drain()
            if not keep:
                break
    except ConnectionError:
        pass
    finally:
        conns -= 1
        try:
            writer.close()
        except Exception:
            pass


async def janitor():
    while True:
        await asyncio.sleep(30)
        sweep()


async def serve(host=HOST, port=PORT, ready=None):
    server = await asyncio.start_server(handle, host, port, limit=MAX_HEADERS)
    sock = server.sockets[0].getsockname()
    if ready is not None:
        ready(sock[1])
    task = asyncio.ensure_future(janitor())
    watch = asyncio.ensure_future(watcher())
    try:
        async with server:
            await server.serve_forever()
    finally:
        task.cancel()
        watch.cancel()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    try:
        asyncio.run(serve(HOST, port, lambda p: print("relay: listening on %s:%d" % (HOST, p), flush=True)))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
