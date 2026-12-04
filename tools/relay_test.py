#!/usr/bin/env python3
"""Checks web/relay.py: starts it on a free port and drives it over real HTTP/1.1 keep-alive connections.

    python -X utf8 tools/relay_test.py
"""
import http.client
import json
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
    print("%d failed" % fails if fails else "all passed")
    sys.exit(1 if fails else 0)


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
