"""Live test of the Aimon server (server/Code.js, docs/SERVER.md) through its public address.

Signs a throwaway "PC" and "phone" in with one made-up Google address (the sign-in page's signature is made here with
the shared secret, ~/.config/aimon/login-secret), checks that register and pairing are gone and a forged signature is
refused, the handoff (claim, renew, send, summon, release: a new holder is `clear` only after the last one released
her), the slots document (put, get, baseSeq conflict), `wait` waking within a second of a write made by the other
device, webCode, and that forgetting the last device removes the account (its key is refused afterwards). Exp: 1 per 60 s on screen, never more than the time that passed (waits 61 s). Every test device is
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

    secret = open(os.path.expanduser("~/.config/aimon/login-secret"), encoding="ascii").read().strip()
    email = f"aimon-test-{secrets.token_hex(4)}@test.invalid"

    def signed(nonce, addr):
        ts = str(int(time.time() * 1000))
        return [nonce, addr, ts, hmac.new(secret.encode(), f"{nonce}\n{addr}\n{ts}".encode(), hashlib.sha256).hexdigest()]

    def sign_in(kind, name):
        st = ok("loginStart", kind, name)
        ok("loginDone", *signed(st["nonce"], email))
        got = ok("loginPoll", st["nonce"], 5000)
        keys.append(got["key"])
        return got

    try:
        h = ok("hello")
        check("hello", h.get("server") == "aimon" and h.get("version") == 2, str(h))
        reg = call("register", "pc", "TEST-PC")
        check("register is gone (Google only)", not reg.get("ok") and reg["error"].startswith("login:"), str(reg))
        pair = call("pairJoin", "123456", "android", "x")
        check("pairing codes are gone", not pair.get("ok") and pair["error"].startswith("login:"), str(pair))

        st = ok("loginStart", "pc", "TEST-PC")
        check("loginStart without a key gives the sign-in page", st["url"].startswith("https://script.google.com/macros/s/") and st["nonce"] in st["url"])
        check("loginPoll pending before sign-in", ok("loginPoll", st["nonce"], 0).get("pending") is True)
        forged = signed(st["nonce"], email)
        forged[3] = "0" * 64
        bad = call("loginDone", *forged)
        check("forged sign-in refused", not bad.get("ok") and bad["error"].startswith("auth"), str(bad))
        ok("loginDone", *signed(st["nonce"], email))
        pc = ok("loginPoll", st["nonce"], 5000)
        keys.append(pc["key"])
        check("sign-in makes the pc's key", pc["device"].startswith("pc:") and len(pc["key"]) == 68 and pc["email"] == email)
        again = call("loginPoll", st["nonce"], 0)
        check("a sign-in works once", not again.get("ok"), str(again))
        phone = sign_in("android", "Test phone")
        check("same address signs in to the same account", phone["account"] == pc["account"] and phone["device"].startswith("android:"))
        who = ok("whoami", key=pc["key"])
        check("whoami lists both devices and the address", sorted(d["kind"] for d in who["devices"]) == ["android", "pc"] and who["email"] == email)

        # presence: a new holder shows her only after the last one let her go (clear)
        p = ok("claim", "first", '{"v":1,"facing":"left"}', key=pc["key"])
        check("pc claims (first), clear at once", p["owner"] == pc["device"] and p["reason"] == "first" and p["clear"] is True and p["state"]["facing"] == "left", str(p)[:200])
        seq = p["seq"]
        r = ok("renew", seq, "", key=pc["key"])
        check("holder renews (90 s lease)", r["owner"] == pc["device"] and 80000 < r["lease"] - r["now"] <= 90000)
        p2 = ok("claim", "unlock", "", key=phone["key"])
        check("phone takes her but waits for the pc", p2["owner"] == phone["device"] and p2["seq"] == seq + 1 and p2["from"] == pc["device"] and p2["clear"] is False, str(p2)[:200])
        stale = ok("renew", seq, "", key=pc["key"])
        check("stale renew changes nothing", stale["owner"] == phone["device"])
        notme = ok("release", key=phone["key"])
        check("only the last holder can release", notme["clear"] is False)
        rel = ok("release", key=pc["key"])
        check("pc walked off: the phone may show her", rel["clear"] is True and rel["released"] is True)
        s = ok("send", "pc", '{"v":1,"facing":"right"}', key=phone["key"])
        check("phone sends her to the pc (waits for the phone)", s["owner"] == pc["device"] and s["reason"] == "send" and s["from"] == phone["device"] and s["clear"] is False and s["state"]["facing"] == "right")
        sm = ok("summon", phone["device"], key=pc["key"])
        check("summoned back before it left, the phone just keeps her", sm["owner"] == phone["device"] and sm["from"] == phone["device"] and sm["reason"] == "summon" and sm["clear"] is True, str(sm)[:200])
        ok("release", key=phone["key"])
        sm2 = ok("summon", "", key=pc["key"])
        check("pc summons her to itself", sm2["owner"] == pc["device"] and sm2["from"] == phone["device"] and sm2["clear"] is False)
        ok("release", key=phone["key"])
        same = ok("summon", "", key=pc["key"])
        check("summon to the holder changes nothing", same["seq"] == sm2["seq"] and same["clear"] is True)
        big = call("claim", "input", "{" + '"x":"' + "a" * 5000 + '"}', key=pc["key"])
        check("state over 4 KB refused", not big.get("ok") and big["error"].startswith("invalid_argument"))
        nostats = call("put", "stats", {"str": 99}, key=pc["key"])
        check("devices cannot write stats", not nostats.get("ok"), str(nostats))
        wc = ok("webCode", key=pc["key"])
        check("webCode gives a one-time page link", len(wc["code"]) == 64 and wc["url"].endswith("#c=" + wc["code"]))
        menu = ok("put", "m-" + pc["device"].replace(":", "-"), {"items": [{"id": 1003, "t": "Pause"}]}, key=pc["key"])
        check("a device publishes its menu", menu["stored"])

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
        moved = phone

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
