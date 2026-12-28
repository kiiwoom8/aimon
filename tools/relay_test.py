#!/usr/bin/env python3
"""Checks web/relay.py: starts it on a free port and drives it over real HTTP/1.1 keep-alive connections.

    python -X utf8 tools/relay_test.py
"""
import http.client
import http.server
import json
import os
import pathlib
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
fails = 0


def check(name, cond, extra=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "  " + str(extra)))
    if not cond:
        fails += 1


class Client:
    def __init__(self, port):
        self.port = port
        self.c = http.client.HTTPConnection("127.0.0.1", port, timeout=40)
        self.connects = 0

    def post(self, path, obj, raw=None):
        body = raw if raw is not None else json.dumps(obj)
        self.c.request("POST", path, body=body, headers={"Content-Type": "text/plain;charset=utf-8"})
        r = self.c.getresponse()
        data = r.read()
        return r.status, json.loads(data), r

    def get(self, path):
        self.c.request("GET", path)
        r = self.c.getresponse()
        return r.status, json.loads(r.read())


def main():
    proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "relay.py"), "0"],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        line = proc.stdout.readline()
        port = int(line.strip().rsplit(":", 1)[1])
        run(port)
    finally:
        proc.terminate()
        try:
            out, err = proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            out, err = proc.communicate()
        check("the relay logs no channel secret", "ab" * 32 not in (out or "") + (err or ""))
    watch_test()
    print("%d failed" % fails if fails else "all passed")
    sys.exit(1 if fails else 0)


def watch_test():
    """the release watcher: a fake release host, the relay told to look every 0.5 s"""
    state = {"android": b'{"versionCode":7,"sha256":"x","size":1}', "pc": ("a" * 64 + " 1733000000 1733000000000\n").encode(),
             "hits": 0, "inm": 0, "broken": False}

    class H(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            state["hits"] += 1
            key = "android" if "android" in self.path else "pc"
            body = state[key]
            tag = '"%d"' % hash(body)
            if self.headers.get("If-None-Match") == tag:
                state["inm"] += 1
                self.send_response(304)
                self.end_headers()
                return
            if state["broken"]:
                self.send_response(500)
                self.end_headers()
                return
            self.send_response(200)
            self.send_header("ETag", tag)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *a):
            pass

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d" % srv.server_address[1]
    env = dict(os.environ, AIMON_RELAY_WATCH_S="0.5",
               AIMON_RELAY_WATCH=json.dumps({"android": base + "/android/version.json", "pc": base + "/pc/Aimon.exe.sha256"}))
    proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "relay.py"), "0"], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        port = int(proc.stdout.readline().strip().rsplit(":", 1)[1])
        ch1, ch2, idle = "a1" * 32, "b2" * 32, "c3" * 32
        a, b, c = Client(port), Client(port), Client(port)
        res = {}

        def wait(name, cl, ch, after):
            res[name] = cl.post("/relay/wait", {"ch": ch, "after": after, "ms": 9000})[1]

        la = a.post("/relay/wait", {"ch": ch1, "after": -1})[1]["last"]
        lb = b.post("/relay/wait", {"ch": ch2, "after": -1})[1]["last"]
        c.post("/relay/send", {"ch": idle, "m": {"t": "x", "k": "k"}})   # a channel with a message but no waiter is live too
        t0 = time.monotonic()   # the first looks only learn the builds; a slow PC takes seconds for the first one
        while state["inm"] < 2 and time.monotonic() - t0 < 15:
            time.sleep(0.1)
        print("     both files asked again after %.1f s" % (time.monotonic() - t0))
        check("the first look learns the build and tells nobody", a.post("/relay/wait", {"ch": ch1, "after": la, "ms": 0})[1]["msgs"] == [])
        check("an unchanged file is asked with If-None-Match and answers 304", state["inm"] > 0, state)
        ths = [threading.Thread(target=wait, args=("a", a, ch1, la)), threading.Thread(target=wait, args=("b", b, ch2, lb))]
        for t in ths:
            t.start()
        time.sleep(0.3)
        t0 = time.time()
        state["android"] = b'{"versionCode":8,"sha256":"y","size":2}'
        for t in ths:
            t.join(12)
        dt = time.time() - t0
        ma, mb = res.get("a", {}).get("msgs", []), res.get("b", {}).get("msgs", [])
        want = {"t": "update", "os": "android", "v": 8}
        check("a new phone build reaches every waiting channel within the poll pause",
              len(ma) == 1 and len(mb) == 1 and all({k: m[k] for k in want} == want for m in (ma[0], mb[0])) and dt < 4, (res, dt))
        check("the broadcast carries no sender and no nonce (old builds ignore it)", "by" not in ma[0] and "k" not in ma[0], ma)
        check("the same id in every channel, above the last", ma[0]["id"] == mb[0]["id"] > max(la, lb), (ma, mb))
        got = c.post("/relay/wait", {"ch": idle, "after": 0, "ms": 0})[1]["msgs"]
        check("a live channel without a waiter keeps it too", [m.get("t") for m in got] == ["x", "update"], got)
        n_after = a.post("/relay/wait", {"ch": ch1, "after": ma[0]["id"], "ms": 1500})[1]["msgs"]
        check("it is sent once per change", n_after == [], n_after)
        state["pc"] = ("b" * 64 + " 1733000100 1733000100000\n").encode()
        r = a.post("/relay/wait", {"ch": ch1, "after": ma[0]["id"], "ms": 5000})[1]["msgs"]
        check("a new PC build is announced as os pc", len(r) == 1 and r[0]["t"] == "update" and r[0]["os"] == "pc" and r[0]["v"] == "b" * 16, r)
        state["broken"] = True
        state["android"] = b'{"versionCode":9}'
        time.sleep(1.5)
        r = a.post("/relay/wait", {"ch": ch1, "after": r[0]["id"], "ms": 0})[1]["msgs"]
        check("a failing release host tells nobody and does not stop the relay", r == [] and proc.poll() is None, r)
        state["broken"] = False
        state["android"] = b"not json"
        time.sleep(1.2)
        check("a file that is not a release is ignored", a.post("/relay/wait", {"ch": ch1, "after": 0, "ms": 0})[1]["msgs"][-1]["os"] == "pc")
        state["android"] = b'{"versionCode":9}'
        r = a.post("/relay/wait", {"ch": ch1, "after": a.post("/relay/wait", {"ch": ch1, "after": -1})[1]["last"], "ms": 5000})[1]["msgs"]
        check("it recovers after the host is back", len(r) == 1 and r[0]["os"] == "android" and r[0]["v"] == 9, r)
        out = ""
    finally:
        proc.terminate()
        try:
            out, err = proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            out, err = proc.communicate()
        srv.shutdown()
    check("the watcher logs no channel secret", not any(x * 32 in (out or "") + (err or "") for x in ("a1", "b2", "c3")))


def run(port):
    ch = "ab" * 32
    other = "cd" * 32
    a = Client(port)
    st, v = a.get("/relay/ping")
    check("ping", st == 200 and v == {"ok": True}, v)

    st, v, _ = a.post("/relay/wait", {"ch": ch, "after": -1})
    last0 = v.get("last")
    check("after -1 answers at once with last", st == 200 and v["ok"] and v["msgs"] == [] and isinstance(last0, int), v)

    st, v, r = a.post("/relay/send", {"ch": ch, "m": {"t": "summon", "to": "pc:1", "by": "android:2", "k": "x1", "seq": 3}})
    check("send answers ok with an id above last", st == 200 and v["ok"] and v["id"] > last0, v)
    id1 = v["id"]
    check("keep-alive: the connection stays open", r.getheader("Connection") == "keep-alive" and a.c.sock is not None)
    st, v, _ = a.post("/relay/send", {"ch": ch, "m": {"t": "gone", "to": "android:2", "by": "pc:1", "k": "x2", "id": 5, "at": 5}})
    id2 = v["id"]
    check("ids increase per channel", id2 > id1, v)

    st, v, _ = a.post("/relay/wait", {"ch": ch, "after": last0, "ms": 1000})
    ids = [m["id"] for m in v["msgs"]]
    check("wait returns the messages after `after` at once", ids == [id1, id2] and v["last"] == id2, v)
    check("the relay's id and at win over the sender's", v["msgs"][1]["id"] == id2 and v["msgs"][1]["at"] > 1000
          and v["msgs"][0]["t"] == "summon" and v["msgs"][0]["k"] == "x1", v["msgs"])
    st, v, _ = a.post("/relay/wait", {"ch": ch, "after": id1, "ms": 0})
    check("only newer messages", [m["id"] for m in v["msgs"]] == [id2], v)

    t = time.time()
    st, v, _ = a.post("/relay/wait", {"ch": ch, "after": id2, "ms": 600})
    dt = time.time() - t
    check("wait with nothing new times out empty after ms", st == 200 and v["msgs"] == [] and 0.5 <= dt < 2.0 and v["last"] >= id2, (dt, v))

    # a waiter wakes the moment a message arrives, from another connection
    res = {}

    def waiter():
        c = Client(port)
        t0 = time.time()
        res["r"] = c.post("/relay/wait", {"ch": ch, "after": id2, "ms": 10000})[1]
        res["dt"] = time.time() - t0

    th = threading.Thread(target=waiter)
    th.start()
    time.sleep(0.4)
    b = Client(port)
    st, v, _ = b.post("/relay/send", {"ch": ch, "m": {"t": "cancel", "to": "pc:1", "by": "x", "k": "x3"}})
    th.join(15)
    check("a waiting long poll wakes on send", res.get("r") and [m["k"] for m in res["r"]["msgs"]] == ["x3"] and res["dt"] < 3,
          res)

    # many waiters on one channel are all woken
    out = []

    def w2():
        out.append(Client(port).post("/relay/wait", {"ch": other, "after": 0, "ms": 10000})[1])

    ths = [threading.Thread(target=w2) for _ in range(5)]
    for x in ths:
        x.start()
    time.sleep(0.5)
    b.post("/relay/send", {"ch": other, "m": {"t": "x", "k": "o"}})
    for x in ths:
        x.join(15)
    check("every waiter of the channel wakes", len(out) == 5 and all(len(o["msgs"]) == 1 for o in out), out)

    # channels are separate
    st, v, _ = a.post("/relay/wait", {"ch": "ef" * 32, "after": 0, "ms": 300})
    check("another channel sees nothing", v["msgs"] == [], v)

    # history is capped at 32
    c3 = "12" * 32
    for i in range(40):
        s2 = b.post("/relay/send", {"ch": c3, "m": {"k": str(i)}})
        if s2[0] != 200:
            time.sleep(1)   # the rate limit below
    st, v, _ = a.post("/relay/wait", {"ch": c3, "after": 0, "ms": 0})
    check("a burst is kept (30 sends in 10 s pass, the rest are refused)", len(v["msgs"]) == 30, len(v["msgs"]))

    # limits
    c4 = "34" * 32
    codes = [b.post("/relay/send", {"ch": c4, "m": {"k": str(i)}})[0] for i in range(35)]
    check("30 sends per 10 s, then 429", codes[:30] == [200] * 30 and 429 in codes[30:], codes)
    st, v, _ = b.post("/relay/send", {"ch": "zz" * 32, "m": {}})
    check("a channel that is not 64 hex is refused", st == 400 and v["ok"] is False and v["error"].startswith("invalid_argument"), v)
    st, v, _ = b.post("/relay/send", {"ch": "ab" * 31, "m": {}})
    check("a short channel is refused", st == 400, v)
    st, v, _ = b.post("/relay/send", {"ch": ch.upper(), "m": {}})
    check("upper case hex is refused", st == 400, v)
    st, v, _ = b.post("/relay/send", {"ch": ch, "m": "not an object"})
    check("m must be an object", st == 400, v)
    st, v, _ = b.post("/relay/send", None, raw="{broken")
    check("bad JSON is refused", st == 400, v)
    st, v, _ = b.post("/relay/wait", {"ch": ch, "after": "x"})
    check("after must be an integer", st == 400, v)
    big = Client(port)
    try:
        st, v, _ = big.post("/relay/send", None, raw=json.dumps({"ch": ch, "m": {"pad": "x" * 5000}}))
        check("a body over 4 KB is refused", st == 400, v)
    except (http.client.HTTPException, ConnectionError, OSError) as e:
        check("a body over 4 KB is refused", True, e)
    # a message's size is its UTF-8 bytes (a Korean letter is 3, not the 6 of a \u escape): the clip text of 400 bytes passes
    hc = "c" * 64
    head = {"t": "clip", "to": "android:0123456789ab", "by": "pc:0123456789ab", "k": "0123456789abcdef"}
    st, v, _ = Client(port).post("/relay/send", {"ch": hc, "m": dict(head, x="가" * 133)})   # 399 bytes of text
    check("a message with 400 bytes of Korean text is accepted", st == 200 and v["ok"], v)
    st, v, _ = Client(port).post("/relay/send", {"ch": hc, "m": dict(head, x="가" * 200)})   # 600 bytes
    check("a message over 512 UTF-8 bytes is refused", st == 400 and "512" in v["error"], v)
    st, v, _ = Client(port).post("/relay/wait", {"ch": hc, "after": 0, "ms": 0})
    check("the Korean text comes back whole", st == 200 and v["msgs"] and v["msgs"][0]["x"] == "가" * 133, v)
    st, v, _ = Client(port).post("/relay/nothing", {})
    check("an unknown path is 404", st == 404, v)

    # 20 waiters per channel
    c5 = "56" * 32
    stop = threading.Event()
    held = []

    def hold():
        c = Client(port)
        held.append(c.post("/relay/wait", {"ch": c5, "after": 0, "ms": 4000})[0])

    hs = [threading.Thread(target=hold) for _ in range(20)]
    for x in hs:
        x.start()
    time.sleep(0.6)
    st, v, _ = Client(port).post("/relay/wait", {"ch": c5, "after": 0, "ms": 1000})
    check("the 21st waiter of a channel is refused", st == 429, (st, v))
    for x in hs:
        x.join(15)
    check("the 20 waiters time out normally", held.count(200) == 20, held)

    # one connection serves many requests
    k = Client(port)
    ok_all = all(k.post("/relay/wait", {"ch": c5, "after": 0, "ms": 0})[0] == 200 for _ in range(50))
    check("one keep-alive connection serves 50 requests", ok_all)

    # a waiter that is still there when the channel is idle does not leak
    st, v = Client(port).get("/relay/ping")
    check("still alive at the end", st == 200)


if __name__ == "__main__":
    main()
