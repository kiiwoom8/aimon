#!/usr/bin/env python3
"""Moves the Aimon API's data from Apps Script to the VM, and back (docs/SERVER.md "The API on the VM").

    python -X utf8 tools/api_cutover.py status
    python -X utf8 tools/api_cutover.py cutover [--yes]
    python -X utf8 tools/api_cutover.py rollback [--yes]

Needs the VM service in `proxy` mode (web/api/aimon-api.mjs, installed by tools/deploy_web.sh) and ~/.config/aimon/backup-secret
(the BACKUP_SECRET of server/secret.js; every call here is signed with it, like server/Ops.js and the VM's backups).
Standard library only. Nothing is written to the repository; the dump (all Script Properties, mode 600) is kept in
~/.config/aimon/api-cutover-<time>.json until you delete it.

cutover   0 refuse while a client source of this checkout still holds the Apps Script address
          1 freeze Apps Script (`moved`: every other call now answers "moved: <vm address>", clients retry later)
          2 take a full signed dump of its Script Properties (`propsDump`)
          3 load it into the VM store (`storeLoad`, replaces the store; the VM still proxies)
          4 check the VM's key count and digest against the dump
          5 switch the VM to `local` (`apiMode`; no restart: the next request is served from the store)
          6 check the VM answers and holds every account of the dump
          A failure before step 5 unfreezes Apps Script again and changes nothing else.
rollback  freezes the VM (`moved`, address = Apps Script), dumps it, loads it into Apps Script (`propsLoad`, which refuses
          unless that server is frozen, and which Script Properties' 500 KB can only hold while the store is small),
          checks the count, switches the VM back to `proxy` and unfreezes Apps Script: writes made on the VM since the
          cutover come back with it.
"""
import argparse
import hashlib
import hmac
import json
import os
import pathlib
import sys
import time
import urllib.error
import urllib.request

APPS = "https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec"
VM = "https://aimon-132-145-120-208.sslip.io/api"
CONFIG = pathlib.Path.home() / ".config" / "aimon"
FREEZE_WAIT = 4.0   # seconds after the freeze: calls already running finish
ROOT = pathlib.Path(__file__).resolve().parent.parent
# Client sources. After the cutover Apps Script answers only `moved:`, so no client may still call it (2026-12-04 the new
# extension and Mac app still did). web/api/ is the VM's own upstream; server/ and tools/ are not clients.
CLIENT_DIRS = ("extension", "macos", "android/app/src/main/java", "web")
CLIENT_SUFFIXES = {".c", ".h", ".m", ".java", ".kt", ".mjs", ".js", ".json", ".html", ".py", ".xml"}


class Fail(Exception):
    pass


def digest(props: dict) -> str:
    """sha-256 over the keys sorted by UTF-8 bytes, 'key NUL value LF' each: the VM's Store.digest()"""
    h = hashlib.sha256()
    for k in sorted(props, key=lambda k: k.encode("utf-8")):
        h.update((k + "\0" + props[k] + "\n").encode("utf-8"))
    return h.hexdigest()


class Api:
    def __init__(self, name, url, secret):
        self.name, self.url, self.secret = name, url, secret

    def sign(self, *lines):
        return hmac.new(self.secret.encode(), "\n".join(lines).encode("utf-8"), hashlib.sha256).hexdigest()

    def call(self, fn, *args, timeout=120):
        body = json.dumps({"fn": fn, "args": list(args)}, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(self.url, data=body, headers={"Content-Type": "text/plain;charset=utf-8", "User-Agent": "aimon-cutover"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:   # urllib follows Apps Script's 302 like the clients do
                return json.loads(r.read().decode("utf-8"))
        except urllib.error.HTTPError as e:
            raise Fail(f"{self.name} {fn}: HTTP {e.code}") from None
        except (urllib.error.URLError, OSError, ValueError) as e:
            raise Fail(f"{self.name} {fn}: {e}") from None

    def ok(self, fn, *args):
        out = self.call(fn, *args)
        if not out.get("ok"):
            raise Fail(f"{self.name} {fn}: {out.get('error')}")
        return out["v"]

    def ts(self):
        return str(int(time.time() * 1000))

    # ---- Apps Script and VM server calls (server/Ops.js)
    def moved(self, url):
        ts = self.ts()
        return self.ok("moved", ts, url, self.sign("moved", ts, url))

    def props_dump(self):
        ts = self.ts()
        return self.ok("propsDump", ts, self.sign("propsDump", ts))

    def props_load(self, props_json):
        ts = self.ts()
        return self.ok("propsLoad", ts, props_json, self.sign("propsLoad", ts, hashlib.sha256(props_json.encode("utf-8")).hexdigest()))

    # ---- the VM's host calls (web/api/aimon-api.mjs)
    def status(self):
        ts = self.ts()
        return self.ok("apiStatus", ts, self.sign("apiStatus", ts))

    def store_load(self, props_json):
        ts = self.ts()
        return self.ok("storeLoad", ts, props_json, self.sign("storeLoad", ts, hashlib.sha256(props_json.encode("utf-8")).hexdigest()))

    def mode(self, mode, force=False):
        ts = self.ts()
        return self.ok("apiMode", ts, mode, 1 if force else 0, self.sign("apiMode", ts, mode, "1" if force else "0"))

    def is_frozen(self):
        out = self.call("hello")
        return (not out.get("ok")) and str(out.get("error", "")).startswith("moved:")


def stale_clients(root=ROOT):
    """client source files of this checkout that still hold the Apps Script API address"""
    dep = APPS.split("/s/")[1].split("/")[0].encode()
    files = list(root.glob("*.[ch]"))   # the PC
    for d in CLIENT_DIRS:
        files += [f for f in (root / d).rglob("*") if f.suffix in CLIENT_SUFFIXES and f.is_file()]
    rel = (f.relative_to(root).as_posix() for f in files if dep in f.read_bytes())
    return sorted(r for r in rel if not r.startswith("web/api/"))


def secret_of(path):
    s = pathlib.Path(path).read_text(encoding="ascii").strip()
    if len(s) != 64 or any(c not in "0123456789abcdef" for c in s):
        raise Fail(f"{path}: expected 64 hex digits")
    return s


def save_dump(dump, tag):
    CONFIG.mkdir(parents=True, exist_ok=True)
    f = CONFIG / f"api-cutover-{tag}-{time.strftime('%Y%m%d-%H%M%S')}.json"
    f.write_text(json.dumps(dump, ensure_ascii=False), encoding="utf-8")
    try:
        os.chmod(f, 0o600)
    except OSError:
        pass
    return f


def say(msg):
    print(msg, flush=True)


def cmd_status(apps, vm, args):
    say(f"Apps Script: {'FROZEN (moved)' if apps.is_frozen() else 'live'}")
    s = vm.status()
    say(f"VM: mode {s['mode']}, {s['keys']} keys, {s['accounts']} accounts, store loaded: {s.get('loaded')}, up {s['uptime']} s, "
        f"{s['waiters']} waiting, log {s['logBytes']} bytes")
    if not apps.is_frozen():
        d = apps.props_dump()
        say(f"Apps Script holds {d['count']} properties; digest {'equal' if digest(d['props']) == s['digest'] else 'differs'} from the VM store")


def cmd_cutover(apps, vm, args):
    stale = stale_clients()
    if stale:
        raise Fail("these clients still call Apps Script, which answers only 'moved:' after the cutover: " + ", ".join(stale))
    s = vm.status()
    if s["mode"] != "proxy":
        raise Fail(f"the VM is in {s['mode']} mode: a cutover starts from proxy (already moved? try rollback)")
    if apps.is_frozen():
        raise Fail("Apps Script is already frozen (moved): unfreeze it first, or finish a cutover by hand (see docs/SERVER.md)")
    if not args.yes:
        say(f"Cutover: freeze {apps.url[:60]}..., dump it, load {vm.url}, switch the VM to local.")
        if input("type 'move' to go on: ").strip() != "move":
            raise Fail("not confirmed")
    switched = False
    try:
        say("1 freezing Apps Script ...")
        apps.moved(vm.url)
        if not apps.is_frozen():
            raise Fail("Apps Script does not answer 'moved' after the freeze")
        time.sleep(args.wait)
        say("2 dumping its Script Properties ...")
        dump = apps.props_dump()
        props = dump["props"]
        if not props or dump["count"] != len(props):
            raise Fail("the dump is empty or its count is wrong")
        f = save_dump(dump, "dump")
        say(f"  {len(props)} properties, {sum(1 for k in props if k.startswith('a:'))} accounts, saved to {f}")
        say("3 loading it into the VM ...")
        text = json.dumps(props, ensure_ascii=False, separators=(",", ":"))
        info = vm.store_load(text)
        say(f"  VM store: {info['keys']} keys")
        say("4 checking the VM store ...")
        want, st = digest(props), vm.status()
        if st["keys"] != len(props) or st["digest"] != want:
            raise Fail(f"the VM store differs from the dump (keys {st['keys']} vs {len(props)}, digest {st['digest'][:12]} vs {want[:12]})")
        say("  same key count and digest")
        say("5 switching the VM to local ...")
        vm.mode("local")
        switched = True
        say("6 checking the VM serves it ...")
        h = vm.ok("hello")
        mine = vm.props_dump()["props"]
        lost = [k for k in props if k.startswith("a:") and k not in mine]
        if h.get("server") != "aimon" or lost:
            raise Fail(f"the VM answers wrongly or lacks {len(lost)} accounts: roll back (python tools/api_cutover.py rollback)")
        say(f"  hello ok; the VM holds all {sum(1 for k in props if k.startswith('a:'))} accounts ({len(mine)} properties now)")
    except BaseException as e:
        if not switched:
            try:
                apps.moved("")
                say("Apps Script unfrozen again; the VM still proxies: nothing changed.")
            except Fail as e2:
                say(f"COULD NOT UNFREEZE Apps Script ({e2}): run `python tools/api_cutover.py rollback` or call `moved` with an empty address")
        raise
    say("Done. Clients that still use the Apps Script address get 'moved' and retry; every client address is the VM's.")
    say("Keep the dump file until a few days of the VM's own backups exist.")


def cmd_rollback(apps, vm, args):
    s = vm.status()
    if s["mode"] != "local":
        say(f"the VM is in {s['mode']} mode: nothing to carry back; unfreezing Apps Script")
        apps.moved("")
        return
    if not args.yes:
        say("Rollback: freeze the VM, copy its data into Apps Script, switch the VM to proxy, unfreeze Apps Script.")
        if input("type 'rollback' to go on: ").strip() != "rollback":
            raise Fail("not confirmed")
    if not apps.is_frozen():
        say("Apps Script is not frozen: freezing it first (its own data is replaced by the VM's)")
        apps.moved(vm.url)
    say("1 freezing the VM ...")
    vm.moved(apps.url)
    time.sleep(args.wait)
    say("2 dumping the VM store ...")
    dump = vm.props_dump()
    props = dump["props"]
    text = json.dumps(props, ensure_ascii=False, separators=(",", ":"))
    f = save_dump(dump, "rollback")
    say(f"  {len(props)} properties saved to {f}")
    if len(text) > 600000:
        vm.moved("")
        raise Fail(f"the store is {len(text)} characters: Script Properties hold 500 KB, a rollback is no longer possible; the VM is unfrozen and stays")
    say("3 loading it into Apps Script ...")
    apps.props_load(text)
    back = apps.props_dump()
    if back["count"] != len(props) or digest(back["props"]) != digest(props):
        raise Fail("Apps Script does not hold the VM's data after the load: the VM stays frozen, Apps Script frozen; inspect before going on")
    say("4 switching the VM to proxy, unfreezing Apps Script ...")
    vm.mode("proxy")
    apps.moved("")
    if apps.is_frozen():
        raise Fail("Apps Script still answers 'moved'")
    say("Done: Apps Script is live with the VM's data; the VM proxies to it.")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("command", choices=["status", "cutover", "rollback"])
    ap.add_argument("--apps-url", default=APPS)
    ap.add_argument("--vm-url", default=VM)
    ap.add_argument("--secret-file", default=str(CONFIG / "backup-secret"))
    ap.add_argument("--wait", type=float, default=FREEZE_WAIT, help="seconds between the freeze and the dump")
    ap.add_argument("--yes", action="store_true", help="do not ask")
    args = ap.parse_args()
    try:
        secret = secret_of(args.secret_file)
        apps, vm = Api("apps", args.apps_url, secret), Api("vm", args.vm_url, secret)
        {"status": cmd_status, "cutover": cmd_cutover, "rollback": cmd_rollback}[args.command](apps, vm, args)
    except Fail as e:
        print("FAILED: " + str(e), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
