#!/usr/bin/env python3
"""Checks web/parcel.py (docs/SERVER.md "Parcels"): starts it on a free port with a temporary folder and secret and a small
size limit, and walks the tickets, the upload (exact size, once), the download (attachment, octet-stream, nosniff,
sandbox), the delete, the limits and the sweep over real HTTP.

    python -X utf8 tools/parcel_vm_test.py
"""
import hashlib
import hmac
import http.client
import json
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time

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


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def req(port, method, path, body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
    c.request(method, path, body=body, headers=headers or {})
    r = c.getresponse()
    data = r.read()
    c.close()
    return r.status, dict((k.lower(), v) for k, v in r.getheaders()), data


def js(data):
    try:
        return json.loads(data.decode("utf-8"))
    except ValueError:
        return {}


def up_path(id_, n, exp=None, s=None):
    exp = exp or int(time.time() * 1000) + 60000
    return "/parcel/up/%s?n=%d&e=%d&s=%s" % (id_, n, exp, s or sig("parcel-up", id_, n, exp))


def plus_path(id_, n, m, exp=None, s=None):
    """a Plus ticket (server/Plus.js): the allowed size `m` is signed with the rest"""
    exp = exp or int(time.time() * 1000) + 60000
    return "/parcel/up/%s?n=%d&e=%d&m=%d&s=%s" % (id_, n, exp, m, s or sig("parcel-up", id_, n, exp, "max", m))


def get_path(id_, op="get", exp=None, s=None):
    exp = exp or int(time.time() * 1000) + 60000
    return "/parcel/%s/%s?e=%d&s=%s" % (op, id_, exp, s or sig("parcel-get", id_, exp))


def main():
    tmp = tempfile.mkdtemp(prefix="parcel-test-")
    sec = os.path.join(tmp, "secret")
    with open(sec, "w") as f:
        f.write(SECRET + "\n")
    port = free_port()
    env = dict(os.environ, AIMON_PARCEL_ROOT=os.path.join(tmp, "root"), AIMON_SECRET_FILE=sec,
               AIMON_PARCEL_MAX=str(100000), AIMON_PARCEL_MAX_PLUS=str(150000), AIMON_PARCEL_TOTAL=str(250000), AIMON_PARCEL_FREE="0", AIMON_PARCEL_SWEEP="3600")
    proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "parcel.py"), str(port)], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        for _ in range(50):
            try:
                if req(port, "GET", "/parcel/ping")[0] == 200:
                    break
            except OSError:
                time.sleep(0.1)
        st, _, d = req(port, "GET", "/parcel/ping")
        check("ping", st == 200 and js(d).get("ok") is True)

        # Retained alarm tones use account-scoped tickets and content hashes.
        account = "a" * 64
        payload = b"alarm tone test"
        key = hashlib.sha256(payload).hexdigest()
        exp = int(time.time() * 1000) + 60000
        up = "/parcel/tone-up/%s/%s?n=%d&e=%d&s=%s" % (account, key, len(payload), exp, sig("tone-up", account, key, len(payload), exp))
        get = "/parcel/tone/%s/%s?e=%d&s=%s" % (account, key, exp, sig("tone-get", account, key, exp))
        st, _, _ = req(port, "POST", "/parcel/tone-up/%s/%s?n=%d&e=%d" % (account, key, len(payload), exp), payload)
        check("tone upload requires a ticket", st == 403)
        past = exp - 120000
        expired = "/parcel/tone-up/%s/%s?n=%d&e=%d&s=%s" % (account, key, len(payload), past, sig("tone-up", account, key, len(payload), past))
        st, _, _ = req(port, "POST", expired, payload)
        check("expired tone ticket refused", st == 403)
        st, _, _ = req(port, "POST", up, b"x" * len(payload))
        check("tone checksum mismatch refused", st == 400)
        st, _, _ = req(port, "GET", get)
        check("mismatched tone not kept", st == 404)
        st, _, receipt = req(port, "POST", up, payload)
        check("tone upload and receipt", st == 200 and js(receipt).get("r") == sig("tone-ok", account, key, len(payload), exp))
        st, headers, data = req(port, "GET", get)
        check("tone download preserves bytes and safe headers", st == 200 and data == payload and headers.get("x-content-type-options") == "nosniff")
        huge = 40 * 1024 * 1024 + 1
        oversized = "/parcel/tone-up/%s/%s?n=%d&e=%d&s=%s" % (account, key, huge, exp, sig("tone-up", account, key, huge, exp))
        st, _, _ = req(port, "POST", oversized, b"")
        check("tone size cap", st == 413)
        delete = "/parcel/tone-del/%s/%s?e=%d&s=%s" % (account, key, exp, sig("tone-del", account, key, exp))
        st, _, _ = req(port, "POST", delete, b"")
        check("tone delete", st == 200)

        a = "0123456789abcdef"
        body = bytes(range(256)) * 100   # 25,600 bytes
        n = len(body)
        st, _, d = req(port, "POST", up_path(a, n, s="0" * 64), body)
        check("a bad ticket is refused", st == 403, d)
        st, _, d = req(port, "POST", up_path(a, n, exp=int(time.time() * 1000) - 1000), body)
        check("an expired ticket is refused", st == 403 and b"expired" in d, d)
        st, _, d = req(port, "POST", up_path(a, n + 1), body)
        check("a body of another size than the ticket names is refused", st == 400, d)
        st, _, d = req(port, "POST", up_path(a, n), body)
        check("upload", st == 200 and js(d) == {"ok": True, "bytes": n}, d)
        st, _, d = req(port, "POST", up_path(a, n), body)
        check("a second upload of the same parcel is refused", st == 409, d)

        st, h, d = req(port, "GET", get_path(a))
        check("download: the same bytes", st == 200 and d == body, (st, len(d)))
        check("download: octet-stream attachment", h.get("content-type") == "application/octet-stream" and
              h.get("content-disposition", "").startswith("attachment"), h)
        check("download: nosniff, sandbox, no-store", h.get("x-content-type-options") == "nosniff" and
              "sandbox" in h.get("content-security-policy", "") and h.get("cache-control") == "no-store", h)
        st, _, d = req(port, "GET", get_path(a, s=sig("parcel-up", a, n, 123)))
        check("an upload ticket does not download", st == 403, d)
        st, _, d = req(port, "GET", get_path("fedcba9876543210"))
        check("an unknown parcel", st == 404, d)
        st, _, d = req(port, "GET", "/parcel/get/" + a)
        check("no ticket, no file", st == 403, d)
        st, _, d = req(port, "GET", "/parcel/list")
        check("no listing", st == 404, d)

        st, _, d = req(port, "POST", get_path(a, op="del", s="1" * 64), b"")
        check("delete needs the ticket", st == 403, d)
        st, _, d = req(port, "POST", get_path(a, op="del"), b"")
        check("delete", st == 200 and js(d).get("ok"), d)
        st, _, d = req(port, "GET", get_path(a))
        check("deleted: gone", st == 404, d)

        # Plus (server/Plus.js): a ticket that names its size lets a bigger file in, up to the service's own ceiling
        pid, bigp = "5555555555555555", b"p" * 100001
        st, _, d = req(port, "POST", up_path(pid, len(bigp)), bigp)
        check("a big file without a Plus ticket is refused", st == 413, d)
        st, _, d = req(port, "POST", plus_path(pid, len(bigp), 150000, s=sig("parcel-up", pid, len(bigp), int(time.time() * 1000) + 60000)), bigp)
        check("a Plus ticket whose size is not signed is refused", st == 403, d)
        st, _, d = req(port, "POST", plus_path(pid, len(bigp), 300000), bigp)
        check("a Plus ticket above the ceiling is refused", st == 403, d)
        st, _, d = req(port, "POST", plus_path(pid, len(bigp), 100000), bigp)
        check("a Plus ticket holds the file to its own size", st == 413, d)
        st, _, d = req(port, "POST", plus_path(pid, len(bigp), 150000), bigp)
        check("a Plus ticket takes a file above the free limit", st == 200 and js(d) == {"ok": True, "bytes": len(bigp)}, d)
        st, _, d = req(port, "POST", get_path(pid, op="del"), b"")
        check("the Plus parcel is deleted like any other", st == 200 and js(d).get("ok"), d)

        b = "1111111111111111"
        big = b"x" * 100001
        st, _, d = req(port, "POST", up_path(b, len(big)), big)
        check("over the file limit", st == 413, d)
        st, _, d = req(port, "POST", up_path(b, 0), b"")
        check("an empty file", st == 400, d)
        for i, id_ in enumerate(["2222222222222222", "3333333333333333"]):
            st, _, d = req(port, "POST", up_path(id_, 100000), b"y" * 100000)
            check("fill %d" % i, st == 200, d)
        st, _, d = req(port, "POST", up_path("4444444444444444", 60000), b"z" * 60000)
        check("the store's total is a limit", st == 507, d)

        # the sweep: a finished file a day old and a stale partial upload go, a fresh one stays
        rootp = pathlib.Path(env["AIMON_PARCEL_ROOT"]) / "p"
        old = time.time() - 25 * 3600
        os.utime(rootp / "2222222222222222" / "data", (old, old))
        stale = rootp / "5555555555555555"
        stale.mkdir()
        (stale / "part.1").write_bytes(b"half")
        os.utime(stale, (time.time() - 2 * 3600,) * 2)
        out = subprocess.run([sys.executable, "-X", "utf8", str(ROOT / "web" / "parcel.py"), "sweep"], env=env,
                             capture_output=True, text=True)
        check("sweep removes a day-old file and a stale upload", out.stdout.strip() == "swept 2", out.stdout + out.stderr)
        check("sweep keeps a fresh file", (rootp / "3333333333333333" / "data").exists())
        st, _, d = req(port, "POST", up_path("4444444444444444", 60000), b"z" * 60000)
        check("room again after the sweep", st == 200, d)
    finally:
        proc.terminate()
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
    print("parcel VM test: %s" % ("all passed" if not fails else "%d FAILED" % fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
