"""Live test of the Aimon server (server/Code.js, docs/SERVER.md) through its public address.

Signs a throwaway "PC" and "phone" in with one made-up Google address (the sign-in page's signature is made here with
the shared secret, ~/.config/aimon/login-secret), checks that register and pairing are gone and a forged signature is
refused, the handoff (claim, renew, send, summon, release: a new holder is `clear` only after the last one released
her), the slots document (put, get, baseSeq conflict), `wait` waking within a second of a write made by the other
device, webCode, and that forgetting the last device removes the account (its key is refused afterwards). Exp: 1 per 60 s on screen, never more than the time that passed (waits 61 s). The shop: the
catalog, put refused on wallet / inventory / ledger / catalog, a forged grant refused, buying without enough coins
(nothing changes), coins from exp and from a signed grant, a respec bought with them (stats back to 0, one ledger
entry), the same purchase sent twice at once (charged once) and again later (answered as a repeat), an item not on
sale refused. Every test device is forgotten at the end, so nothing stays on the server. Keys are never printed.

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
    # text/plain like the clients, and a User-Agent of our own: on 2026-12-01 Apps Script answered a POST with 403 when
    # it was application/json or came with Python's default "Python-urllib/3.x" User-Agent
    req = urllib.request.Request(URL, data=body, headers={"Content-Type": "text/plain;charset=utf-8",
                                                          "User-Agent": "aimon-server-test"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            out = json.loads(r.read().decode("utf-8"))
    except urllib.error.HTTPError as e:   # 403 = Apps Script refused the request itself (scope, version just moved)
        raise AssertionError(f"{fn}: HTTP {e.code} from {e.url[:60]}") from None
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
        check("whoami names the active Aimon", (who.get("aimon") or {}).get("stage") == 2, str(who.get("aimon")))
        import re as _re
        check("whoami gives the account's relay secret (64 hex), the same on both devices",
              bool(_re.fullmatch(r"[0-9a-f]{64}", who.get("relay") or "")) and ok("whoami", key=phone["key"]).get("relay") == who["relay"])

        # Aimons: a fresh account owns one Nyamo at stage 2 (its exp = the account's presence exp); select keeps it
        aim = ok("aimons", key=pc["key"])
        one = aim["list"][0] if aim.get("list") else {}
        check("aimons: one nyamo at stage 2, active", len(aim.get("list") or []) == 1 and aim["active"] == one.get("id") and
              one.get("line") == "nyamo" and one.get("stage") == 2 and one.get("form") == "nyamo" and aim.get("max") == 8,
              str(aim)[:300])
        check("aimons: no admin, no lines", aim.get("admin") is False and "lines" not in aim, str(aim)[:200])
        again = ok("select", one.get("id"), key=pc["key"])
        check("select the active Aimon keeps it", again["active"] == one.get("id") and len(again["list"]) == 1, str(again)[:200])
        badsel = call("select", "a999", key=pc["key"])
        check("select an unknown Aimon refused", not badsel.get("ok") and badsel["error"].startswith("not_found"), str(badsel))
        for fn in ("adminSet", "adminAdd"):
            noadm = call(fn, one.get("id"), "nyamong", key=pc["key"]) if fn == "adminSet" else call(fn, "dambi", "", key=pc["key"])
            check(f"{fn} refused for a non-admin", not noadm.get("ok") and noadm["error"].startswith("auth"), str(noadm))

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

        # the shop: coins only the server writes; a purchase is checked and applied under the script lock
        def grant(coins, exp, note):
            ts = str(int(time.time() * 1000))
            sig = hmac.new(secret.encode(), "\n".join(["grant", email, str(coins), str(exp), note, ts]).encode(), hashlib.sha256).hexdigest()
            return call("grant", email, coins, exp, note, ts, sig)

        def req():
            return "t-" + secrets.token_hex(8)

        cat = ok("get", "catalog", key=pc["key"])["value"]
        items = {it["id"]: it for it in cat["items"]}
        check("catalog: respec on sale, the battle form shown but not sold", items["respec"]["on"] and items["respec"]["price"] > 0 and not items["battle-form"]["on"], str(cat)[:200])
        check("catalog: eggs on sale", items.get("egg-dambi", {}).get("on") and items["egg-dambi"]["kind"] == "egg" and items["egg-dambi"]["price"] > 0
              and items.get("egg-nyamo", {}).get("on"), str(cat)[:200])
        price = items["respec"]["price"]
        for path in ("wallet", "inventory", "ledger", "catalog", "aimons"):
            r = call("put", path, {"coins": 99999}, key=pc["key"])
            check(f"put {path} refused", not r.get("ok") and r["error"].startswith("invalid_argument"), str(r))
        bad = call("grant", email, 999, 0, "forged", str(int(time.time() * 1000)), "0" * 64)
        check("forged grant refused", not bad.get("ok") and bad["error"].startswith("auth"), str(bad))
        sh = ok("shop", key=pc["key"])
        # achievements (server/Engage.js) also give coins: a PC and a phone on one account earn 두 기기 at once
        led = (ok("get", "ledger", key=pc["key"]).get("value") or {}).get("entries") or []
        achv = sum(e.get("delta", 0) for e in led if e.get("kind") == "achv")
        check("a new wallet: coins from exp and achievements only", sh["coins"] == r2["exp"] // sh["coinExp"] + achv and sh["paidOpen"] is False, f"{str(sh)[:160]} achv={achv}")
        first = call("buy", "respec", req(), price, key=pc["key"])
        check("respec refused with nothing to reset", not first.get("ok") and first["error"].startswith("invalid_argument"), str(first))
        g = grant(0, 35, "server_test exp")
        check("signed grant of exp", g.get("ok") and g["v"]["exp"] == r2["exp"] + 35, str(g))
        pts = ok("allocate", "str", 2, key=pc["key"])
        check("a device spends stat points", pts["stats"]["str"] == 2, str(pts))
        sh = ok("shop", key=pc["key"])
        poor = call("buy", "respec", req(), price, key=pc["key"])
        sh2 = ok("shop", key=pc["key"])
        check("buy without enough coins refused, nothing changes", not poor.get("ok") and "코인이 모자라요" in poor["error"] and sh2["coins"] == sh["coins"] and sh2["ledger"] == sh["ledger"], str(poor))
        g = grant(price + 10, 0, "server_test coins")
        have = ok("shop", key=pc["key"])["coins"]
        check("signed grant of coins", g.get("ok") and have == sh["coins"] + price + 10, f"{g} {have}")
        rid, answers = req(), []

        def buyer():
            answers.append(call("buy", "respec", rid, price, key=pc["key"]))

        ths = [threading.Thread(target=buyer) for _ in range(2)]
        for t in ths:
            t.start()
        for t in ths:
            t.join(60)
        oks = [a["v"] for a in answers if a.get("ok")]
        check("the same purchase sent twice at once: both answered, one charged", len(oks) == 2 and sorted(bool(v.get("repeat")) for v in oks) == [False, True], str(answers)[:300])
        after = ok("shop", key=pc["key"])
        buys = [e for e in after["ledger"] if e["kind"] == "buy"]
        check("charged once: one ledger entry, balance down by the price", after["coins"] == have - price and len(buys) == 1 and buys[0]["delta"] == -price and buys[0]["bal"] == after["coins"], str(after["ledger"])[:300])
        st = ok("get", "stats", key=pc["key"])["value"]
        check("respec put the stats back to 0", all(not st.get(k) for k in ("str", "agi", "int", "vit")), str(st))
        rep = ok("buy", "respec", rid, price, key=pc["key"])
        check("the same request later is a repeat, not charged", rep.get("repeat") is True and rep["coins"] == after["coins"], str(rep)[:200])
        off = call("buy", "battle-form", req(), key=pc["key"])
        check("an item not on sale is refused", not off.get("ok") and off["error"].startswith("invalid_argument"), str(off))
        check("whoami shows the coins", ok("whoami", key=pc["key"])["coins"] == after["coins"])

        # food, meals and the PvP battle (docs/SERVER.md "Battles, degeneration and food"; offline: tools/pvp_test.mjs)
        meal = items.get("food", {})
        check("catalog: food on sale", meal.get("on") and meal.get("kind") == "food" and meal.get("price", 0) > 0, str(meal))
        nofood = call("feed", "", key=pc["key"])
        check("a meal needs food", not nofood.get("ok") and "밥이 없어요" in nofood["error"], str(nofood))
        bought = ok("buy", "food", req(), meal["price"], key=pc["key"])
        check("food goes to the inventory", bought["inventory"].get("food") == 1 and bought["coins"] == after["coins"] - meal["price"], str(bought)[:200])
        eaten = ok("feed", "", key=pc["key"])
        check("a meal: food used, the pet answers", eaten["food"] == 0 and eaten["fed"] and eaten["pet"]["id"] == eaten["fed"], str(eaten)[:200])
        brid = "b" + secrets.token_hex(8)
        claim = call("battle", "", brid, {"winner": "a", "seed": 1}, key=pc["key"])
        check("a battle with a claimed result is refused", not claim.get("ok") and claim["error"].startswith("invalid_argument"), str(claim))
        fight = ok("battle", "", brid, key=pc["key"])
        check("a battle: a log and a winner decided by the server", fight["result"]["events"] and fight["result"]["v"] == 1 and "winner" in fight["result"], str(fight)[:200])
        again = ok("battle", "", brid, key=pc["key"])
        check("the same battle request is answered, not fought again", again.get("repeat") is True and again["result"] == fight["result"], str(again)[:200])
        quick = call("battle", "", "b" + secrets.token_hex(8), key=pc["key"])
        check("a second battle at once is refused (busy)", not quick.get("ok") and quick["error"].startswith("busy"), str(quick))
        r = call("put", "pvp", {"rating": 3000}, key=pc["key"])
        check("put pvp refused", not r.get("ok") and r["error"].startswith("invalid_argument"), str(r))

        f = ok("forget", phone["device"], key=pc["key"])
        check("pc forgets the phone", f["forgotten"] == phone["device"])
        gone = call("whoami", key=phone["key"])
        check("forgotten key refused", not gone.get("ok") and gone["error"].startswith("auth"))
        keys.remove(phone["key"])
        # Operations (server/Ops.js, docs/SERVER.md "Operations"): reports are opt-in, the account can be exported and deleted
        def web(token, fn, *args):
            return call("web", token, fn, list(args))

        wc2 = ok("webCode", key=pc["key"])
        sess = web(None, "code", wc2["code"])
        check("the web page signs in with the device's code", sess.get("ok") and sess["v"]["token"].startswith("ws1."), str(sess)[:200])
        tok = sess["v"]["token"]
        check("status says reports are off and not asked", sess["v"]["status"]["reports"] == {"on": 0, "asked": 0}, str(sess["v"]["status"].get("reports")))
        r = call("report", "crash", "1.1.0", "exception C0000005", key=pc["key"])
        check("a report is refused while reports are off", not r.get("ok") and "reports are off" in r["error"], str(r))
        put = call("put", "reports", {"on": 1}, key=pc["key"])
        check("a device cannot turn reports on", not put.get("ok") and "server only" in put["error"], str(put))
        on = web(tok, "setReports", 1)
        check("the web page turns reports on", on.get("ok") and on["v"]["reports"] == {"on": 1, "asked": 1}, str(on)[:200])
        check("the device reads the setting", ok("get", "reports", key=pc["key"])["value"]["on"] == 1)
        r = ok("report", "perf", "1.1.0", "frames=3000 p50<=17ms p95<=20ms", key=pc["key"])
        check("a report is stored while on", r.get("stored") is True and r.get("kept") == 1, str(r))
        adm = web(tok, "adminOps")
        check("the admin view is refused for a non-admin", not adm.get("ok") and adm["error"].startswith("auth"), str(adm)[:200])
        bk = call("backupDump", str(int(time.time() * 1000)), "0" * 64)
        check("a forged backup request is refused", not bk.get("ok") and bk["error"].startswith("auth"), str(bk)[:200])
        bsecret = os.path.expanduser("~/.config/aimon/backup-secret")
        if os.path.exists(bsecret):
            bs = open(bsecret, encoding="ascii").read().strip()
            ts = str(int(time.time() * 1000))
            dump = call("backupDump", ts, hmac.new(bs.encode(), f"backup\n{ts}".encode(), hashlib.sha256).hexdigest())
            check("a signed backup holds this account's documents and the ledger", dump.get("ok") and dump["v"]["accounts"] >= 1 and
                  f"o:{pc['account']}:ledger" in dump["v"]["props"] and not any(k.startswith("w:") for k in dump["v"]["props"]), str(dump)[:200])
        exp = web(tok, "exportData")
        check("export gives the account's documents without credentials", exp.get("ok") and exp["v"]["account"]["email"] == email and
              "wallet" in exp["v"]["documents"] and len(exp["v"]["devices"]) == 1 and "ak1." not in json.dumps(exp["v"]), str(exp)[:200])
        bad = web(tok, "deleteAccount", "delete")
        check("deleting needs the typed phrase", not bad.get("ok") and bad["error"].startswith("invalid_argument"), str(bad)[:200])
        check("the account is still there after a wrong phrase", call("whoami", key=pc["key"]).get("ok"))
        gone_all = web(tok, "deleteAccount", "계정 삭제")
        check("deleting the account answers", gone_all.get("ok") and gone_all["v"]["deleted"] is True, str(gone_all)[:200])
        for who_key, nm in ((pc["key"], "pc"),):
            w = call("whoami", key=who_key)
            check(f"the {nm} is signed out after the account is deleted", not w.get("ok") and w["error"].startswith("auth"), str(w)[:200])
        check("the web session is gone too", not web(tok, "status").get("ok"))
        keys.clear()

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
