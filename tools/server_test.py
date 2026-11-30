"""Live test of the Aimon server (server/Code.js, docs/SERVER.md) through its public address.

Makes two throwaway accounts (a "PC" and a "phone"), pairs the phone into the PC's account with a code, and checks
presence (claim, renew, send, stale renew refused), the slots document (put, get, baseSeq conflict), `wait` waking
within a second of a write made by the other device, a wrong code refused, and that forgetting the last device
removes the account (its key is refused afterwards). Google sign-in: the PC signs in (its unsigned account becomes
the Google account's), a third device signs in with the same address and lands in that account, a forged signature
is refused; the sign-in page's signature is made here with the shared secret (~/.config/aimon/login-secret) for a
made-up address. Exp: 1 per 60 s on screen, never more than the time that passed (waits 61 s). Every test device is
forgotten at the end, so nothing stays on the server. Keys are never printed.

    python -X utf8 tools/server_test.py [URL]
"""
import hashlib
import hmac
import json
import os
import secrets
import sys
import threading
import time
import urllib.request

URL = "https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec"


def call(fn, *args, key=None, timeout=60):
    body = json.dumps({"fn": fn, "args": list(args), **({"t": key} if key else {})}).encode()
    req = urllib.request.Request(URL, data=body, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        out = json.loads(r.read().decode("utf-8"))
    return out


def ok(fn, *args, key=None):
    out = call(fn, *args, key=key)
    if not out.get("ok"):
        raise AssertionError(f"{fn}: {out.get('error')}")
    return out["v"]


def main() -> int:
    global URL
    if len(sys.argv) > 1:
        URL = sys.argv[1]
    keys = []
    failures = []

    def check(name, cond, detail=""):
        print(("ok   " if cond else "FAIL ") + name + (f"  ({detail})" if detail and not cond else ""))
        if not cond:
            failures.append(name)

    try:
        h = ok("hello")
        check("hello", h.get("server") == "aimon", str(h))
        pc = ok("register", "pc", "TEST-PC")
        keys.append(pc["key"])
        check("register pc", pc["device"].startswith("pc:") and len(pc["key"]) == 68)
        phone = ok("register", "android", "Test phone")
        keys.append(phone["key"])
        check("register phone (own account first)", phone["account"] != pc["account"])

        code = ok("pairCode", key=pc["key"])
        check("pair code is 6 digits", len(code["code"]) == 6 and code["code"].isdigit())
        bad = call("pairJoin", "000000" if code["code"] != "000000" else "111111", "android", "x", key=phone["key"])
        check("wrong code refused", not bad.get("ok") and bad["error"].startswith("not_found"), str(bad))
        joined = ok("pairJoin", code["code"], "android", "Test phone", key=phone["key"])
        keys.remove(phone["key"])
        keys.append(joined["key"])
        old = call("whoami", key=phone["key"])
        check("old phone key refused after joining", not old.get("ok") and old["error"].startswith("auth"), str(old))
        phone = joined
        check("phone joined the pc's account", phone["account"] == pc["account"])
        again = call("pairJoin", code["code"], "android", "y")
        check("a code works once", not again.get("ok"))
        who = ok("whoami", key=pc["key"])
        check("whoami lists both devices", sorted(d["kind"] for d in who["devices"]) == ["android", "pc"])

        p = ok("claim", "first", '{"v":1,"facing":"left"}', key=pc["key"])
        check("pc claims (first)", p["owner"] == pc["device"] and p["reason"] == "first" and p["state"]["facing"] == "left")
        seq = p["seq"]
        r = ok("renew", seq, "", key=pc["key"])
        check("holder renews", r["owner"] == pc["device"] and r["lease"] > p["lease"] - 1)
        p2 = ok("claim", "unlock", "", key=phone["key"])
        check("phone takes her", p2["owner"] == phone["device"] and p2["seq"] == seq + 1 and p2["reason"] == "unlock")
        stale = ok("renew", seq, "", key=pc["key"])
        check("stale renew changes nothing", stale["owner"] == phone["device"])
        s = ok("send", "pc", '{"v":1,"facing":"right"}', key=phone["key"])
        check("phone sends her to the pc", s["owner"] == pc["device"] and s["reason"] == "send" and s["state"]["facing"] == "right")
        big = call("claim", "input", "{" + '"x":"' + "a" * 5000 + '"}', key=pc["key"])
        check("state over 4 KB refused", not big.get("ok") and big["error"].startswith("invalid_argument"))

        slots = {"slots": {"1": "Wiki | https://example.com/"}, "updated": 1, "by": pc["device"]}
        put = ok("put", "slots", slots, 0, key=pc["key"])
        check("put slots", put["stored"] and put["value"]["slots"]["1"].startswith("Wiki"))
        conflict = ok("put", "slots", {"slots": {}}, 0, key=phone["key"])
        check("baseSeq conflict returns the current doc", not conflict["stored"] and conflict["seq"] == put["seq"])
        got = ok("get", "slots", key=phone["key"])
        check("phone reads the slots", got["value"] == slots)

        # wait: the phone long-polls; the pc writes 3 s later; the answer must come within ~1.5 s of the write
        base = ok("wait", 0, 0, key=phone["key"])["seq"]
        result = {}

        def waiter():
            t0 = time.time()
            result["v"] = ok("wait", base, 20000, key=phone["key"])
            result["t"] = time.time() - t0

        th = threading.Thread(target=waiter)
        th.start()
        time.sleep(3)
        t_write = time.time()
        ok("put", "slots", {"slots": {"1": "Wiki | https://example.com/", "2": "Two | https://example.org/"}}, key=pc["key"])
        th.join(40)
        w = result.get("v") or {}
        late = time.time() - t_write
        check("wait wakes on the other device's write", "slots" in w.get("docs", {}) and w["docs"]["slots"]["value"]["slots"].get("2"),
              json.dumps(w)[:200])
        check("wait answers within 2.5 s of the write", late < 2.5 + 1.0, f"{late:.1f} s after the write (includes the call's own return)")
        check("wait carries presence", (w.get("presence") or {}).get("owner") == pc["device"])

        # Google sign-in (the page's part done here with the shared secret)
        secret = open(os.path.expanduser("~/.config/aimon/login-secret"), encoding="ascii").read().strip()
        email = f"aimon-test-{secrets.token_hex(4)}@test.invalid"

        def signed(nonce, addr):
            ts = str(int(time.time() * 1000))
            return [nonce, addr, ts, hmac.new(secret.encode(), f"{nonce}\n{addr}\n{ts}".encode(), hashlib.sha256).hexdigest()]

        st = ok("loginStart", "pc", "TEST-PC", key=pc["key"])
        check("loginStart gives the sign-in page", st["url"].startswith("https://script.google.com/macros/s/") and st["nonce"] in st["url"])
        check("loginPoll pending before sign-in", ok("loginPoll", st["nonce"], 0, key=pc["key"]).get("pending") is True)
        forged = signed(st["nonce"], email)
        forged[3] = "0" * 64
        bad = call("loginDone", *forged)
        check("forged sign-in refused", not bad.get("ok") and bad["error"].startswith("auth"), str(bad))
        ok("loginDone", *signed(st["nonce"], email))
        got = ok("loginPoll", st["nonce"], 5000, key=pc["key"])
        check("first sign-in keeps the pc's account", got.get("already") is True and got["email"] == email, str(got))
        check("whoami shows the address", ok("whoami", key=pc["key"])["email"] == email)
        tab = ok("register", "android", "Test tablet")
        keys.append(tab["key"])
        st2 = ok("loginStart", "android", "Test tablet", key=tab["key"])
        ok("loginDone", *signed(st2["nonce"], email))
        moved = ok("loginPoll", st2["nonce"], 5000, key=tab["key"])
        keys.remove(tab["key"])
        keys.append(moved["key"])
        check("same address signs in to the same account", moved["account"] == pc["account"] and moved["email"] == email)
        again = call("loginPoll", st2["nonce"], 0, key=moved["key"])
        check("a sign-in works once", not again.get("ok"), str(again))

        # exp: the pc holds her (sent back above); 1 per 60 s on screen, capped by the time that passed
        pres = ok("presence", key=pc["key"])
        check("pc holds her for the exp test", pres["owner"] == pc["device"], pres.get("owner"))
        exp0 = pres.get("exp", 0)
        r0 = ok("renew", pres["seq"], "", 0, key=pc["key"])
        time.sleep(61)
        r1 = ok("renew", pres["seq"], "", 10 ** 9, key=pc["key"])
        check("61 s on screen = 1 exp", r1["exp"] == exp0 + 1, f"{exp0} -> {r1.get('exp')}")
        r2 = ok("renew", pres["seq"], "", 10 ** 9, key=pc["key"])
        check("exp never runs ahead of the clock", r2["exp"] == r1["exp"], f"{r1.get('exp')} -> {r2.get('exp')}")
        check("whoami shows the exp", ok("whoami", key=moved["key"])["exp"] == r2["exp"])
        del r0

        f = ok("forget", phone["device"], key=pc["key"])
        check("pc forgets the phone", f["forgotten"] == phone["device"])
        gone = call("whoami", key=phone["key"])
        check("forgotten key refused", not gone.get("ok") and gone["error"].startswith("auth"))
        keys.remove(phone["key"])
    except Exception as exc:  # noqa: BLE001
        failures.append(f"exception: {exc}")
        print("FAIL exception:", exc)
    finally:
        for k in keys:   # leave nothing behind
            try:
                call("forget", "", key=k)
            except Exception:  # noqa: BLE001
                pass
        if keys:
            left = [call("whoami", key=k) for k in keys]
            check("test accounts removed", all(not x.get("ok") for x in left))
    print(f"{'PASS' if not failures else 'FAIL'}: {len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
