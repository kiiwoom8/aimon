#!/usr/bin/env python3
"""Aimon operations on the Oracle VM (docs/SERVER.md "Operations"): daily backups of every account document and the
coin ledger with rotation, a restore with a dry run, and a health check of the API, the web page and the relay. Python 3
standard library only. Run by the systemd timers web/aimon-backup.timer and web/aimon-health.timer, installed as
/opt/aimon/aimon-ops.py by web/vm_setup.sh and tools/deploy_web.sh.

    aimon-ops.py backup                      one backup now (daily file; also the week's file; rotation)
    aimon-ops.py health                      check API, web page and relay (3 tries each), the synthetic API and relay
                                             round trips; log failures and alerts, write status
    aimon-ops.py status                      print the status file
    aimon-ops.py restore --list              the backups on disk
    aimon-ops.py restore FILE                DRY RUN: what the file holds and how it differs from the live server
    aimon-ops.py restore FILE --account ID [--apply]    one account (a dry run unless --apply)
    aimon-ops.py restore FILE --all [--apply]           every account in the file

The API is the VM's own (web/api/aimon-api.mjs: `local` mode serves its store, `proxy` mode forwards to Apps Script, which
then stays the authority); a backup also keeps the store's snapshot and log (/var/lib/aimon-api) as api-store/*.tar.gz. Backup, restore and status calls are signed with the secret in
/etc/aimon/backup-secret (HMAC-SHA256; the same secret is BACKUP_SECRET in the server's secret.js). There is no alert
channel: failures go to the log and the status file, and the status is pushed to the server so the web page's admin
view shows it. A restore first saves a fresh backup of the live server as pre-restore-*.json.gz.
"""
import argparse
import gzip
import hashlib
import hmac
import json
import io
import os
import secrets as _secrets
import shutil
import sys
import tarfile
import time
import urllib.request
from datetime import datetime, timezone

API = os.environ.get("AIMON_API", "https://aimon-132-145-120-208.sslip.io/api")
PAGE = os.environ.get("AIMON_PAGE", "https://aimon-132-145-120-208.sslip.io/")
RELAY = os.environ.get("AIMON_RELAY", "http://127.0.0.1:8787/relay/ping")
RELAY_BASE = os.environ.get("AIMON_RELAY_BASE") or RELAY.rsplit("/", 1)[0]   # .../relay: send and wait of the synthetic probe
API_STORE = os.environ.get("AIMON_API_DATA", "/var/lib/aimon-api")           # the API's snapshot and log (web/api/store.mjs)
API_ALERT_FAILS = 3        # consecutive health runs whose API round trip failed
RELAY_ALERT_MS = int(os.environ.get("AIMON_RELAY_ALERT_MS", "2000"))   # a relay send + wait slower than this alerts
SECRET_FILE = os.environ.get("AIMON_SECRET_FILE", "/etc/aimon/backup-secret")
BACKUPS = os.environ.get("AIMON_BACKUPS", "/var/backups/aimon")
STATE = os.environ.get("AIMON_STATE", "/var/lib/aimon")
# the public status page's /status.json (Caddy serves this folder for that one path): times and up/down only
PUBLIC = os.environ.get("AIMON_PUBLIC", "/var/lib/aimon-public")
KEEP_DAILY, KEEP_WEEKLY = 14, 8
UA = "aimon-ops"
STATUS_MAX = 5500
FAST = bool(os.environ.get("AIMON_FAST"))   # tests: no waiting between tries


def now_ms() -> int:
    return int(time.time() * 1000)


def log(line: str) -> None:
    """One line in ops.log (kept to the last 2000 lines) and on stderr (the journal)."""
    stamp = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%SZ")
    text = f"{stamp} {line}"
    print(text, file=sys.stderr)
    path = os.path.join(STATE, "ops.log")
    try:
        os.makedirs(STATE, exist_ok=True)
        with open(path, "a", encoding="utf-8") as f:
            f.write(text + "\n")
        if os.path.getsize(path) > 400_000:
            with open(path, encoding="utf-8") as f:
                tail = f.readlines()[-2000:]
            with open(path, "w", encoding="utf-8") as f:
                f.writelines(tail)
    except OSError:
        pass


def secret() -> str:
    try:
        s = open(SECRET_FILE, encoding="ascii").read().strip()
    except OSError:
        raise RuntimeError(f"no {SECRET_FILE}")
    if len(s) != 64 or any(c not in "0123456789abcdef" for c in s):
        raise RuntimeError(f"{SECRET_FILE}: expected 64 hex digits")
    return s


def sign(*lines: str) -> str:
    return hmac.new(secret().encode(), "\n".join(lines).encode("utf-8"), hashlib.sha256).hexdigest()


def sha(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def api(fn: str, *args, timeout: int = 90):
    body = json.dumps({"fn": fn, "args": list(args)}).encode("utf-8")
    req = urllib.request.Request(API, data=body, headers={"Content-Type": "text/plain;charset=utf-8", "User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout) as r:   # Apps Script answers the POST with a redirect (followed as GET)
        out = json.loads(r.read().decode("utf-8"))
    if not out.get("ok"):
        raise RuntimeError(str(out.get("error")))
    return out["v"]


def retry(what: str, fn, tries: int = 3, pause: float = 8.0):
    last = None
    for i in range(tries):
        try:
            return fn()
        except Exception as e:   # noqa: BLE001 - any failure is retried and logged
            last = e
            log(f"{what}: try {i + 1}/{tries} failed: {e}")
            if i + 1 < tries:
                time.sleep(0 if FAST else pause * (i + 1))
    raise RuntimeError(str(last))


# ------------------------------------------------------------------ status file

def load_status() -> dict:
    try:
        with open(os.path.join(STATE, "status.json"), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_status(st: dict, push: bool = True) -> None:
    st["at"] = now_ms()
    text = json.dumps(st, ensure_ascii=False, separators=(",", ":"))
    os.makedirs(STATE, exist_ok=True)
    tmp = os.path.join(STATE, "status.json.tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(tmp, os.path.join(STATE, "status.json"))
    save_public(st)
    if push and len(text) <= STATUS_MAX:
        try:   # for the web page's admin view; fails quietly when the API is the thing that is down
            ts = str(now_ms())
            api("opsStatus", ts, text, sign("status", ts, sha(text)), timeout=40)
        except Exception as e:   # noqa: BLE001
            log(f"status: not sent to the server: {e}")


def public_status(st: dict) -> dict:
    """What anyone may read (web/static/status.html): when the VM last checked and the last good backup's time, no
    file names, counts, errors or account data."""
    b = st.get("backup") or {}
    last = b.get("at") if b.get("ok") else b.get("lastOk")
    out = {"checked": int(st.get("at") or now_ms()) // 1000,
           "backup": {"last": int(last or 0) // 1000, "ok": bool(b.get("ok")) if b else None}}
    if st.get("synthetic"):   # the synthetic round trips: only whether any alerts (server-monitor/Code.js mails on it)
        out["probes"] = {"ok": not st["synthetic"].get("alert")}
    return out


def save_public(st: dict) -> None:
    try:
        tmp = os.path.join(PUBLIC, "status.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(public_status(st), f, separators=(",", ":"))
        os.chmod(tmp, 0o644)
        os.replace(tmp, os.path.join(PUBLIC, "status.json"))
    except OSError as e:   # the public page then says "unknown"; the private status above is what counts
        log(f"status: public copy not written: {e}")


# ------------------------------------------------------------------ backup

def files(kind: str):
    d = os.path.join(BACKUPS, kind)
    if not os.path.isdir(d):
        return []
    return sorted(f for f in os.listdir(d) if f.endswith(".json.gz"))


def write_backup(path: str, dump: dict) -> int:
    os.makedirs(os.path.dirname(path), mode=0o700, exist_ok=True)
    tmp = path + ".tmp"
    with gzip.open(tmp, "wt", encoding="utf-8", compresslevel=9) as f:
        json.dump(dump, f, ensure_ascii=False, separators=(",", ":"))
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)
    return os.path.getsize(path)


def rotate() -> None:
    for kind, keep in (("daily", KEEP_DAILY), ("weekly", KEEP_WEEKLY)):
        names = files(kind)
        for old in names[:-keep]:
            os.remove(os.path.join(BACKUPS, kind, old))
            log(f"backup: rotated out {kind}/{old}")


def fetch_dump() -> dict:
    ts = str(now_ms())
    dump = api("backupDump", ts, sign("backup", ts))
    if not isinstance(dump, dict) or not isinstance(dump.get("props"), dict) or not dump.get("accounts"):
        raise RuntimeError("the dump holds no accounts")
    return dump


def backup_api_store(st: dict) -> None:
    """The API's snapshot and log as one tar.gz a day (14 kept). A consistent pair: the snapshot is replaced by a rename when the
    service folds its log in, so the pair is read again until the snapshot did not change meanwhile; a torn last log line is
    ignored by the service's recovery. Nothing to do while the store is empty (proxy mode)."""
    snap, logf = os.path.join(API_STORE, "snapshot.json"), os.path.join(API_STORE, "log.jsonl")
    if not os.path.isdir(API_STORE):
        return
    try:
        for _ in range(6):
            def sig():
                try:
                    x = os.stat(snap)
                    return (x.st_ino, x.st_mtime_ns, x.st_size)
                except OSError:
                    return None
            before = sig()
            data = {}
            for path in (snap, logf):
                try:
                    with open(path, "rb") as f:
                        data[os.path.basename(path)] = f.read()
                except FileNotFoundError:
                    pass
            if sig() == before:
                break
        else:
            raise RuntimeError("the store kept compacting during the copy")
        if not any(data.values()):
            st["apiStore"] = {"ok": True, "empty": True, "at": now_ms()}
            return
        d = os.path.join(BACKUPS, "api-store")
        os.makedirs(d, mode=0o700, exist_ok=True)
        name = f"aimon-api-{datetime.now(timezone.utc):%Y-%m-%d}.tar.gz"
        tmp = os.path.join(d, name + ".tmp")
        with tarfile.open(tmp, "w:gz", compresslevel=9) as tf:
            for fname, blob in data.items():
                ti = tarfile.TarInfo(fname)
                ti.size, ti.mtime, ti.mode = len(blob), int(time.time()), 0o600
                tf.addfile(ti, io.BytesIO(blob))
        os.chmod(tmp, 0o600)
        os.replace(tmp, os.path.join(d, name))
        for old in sorted(f for f in os.listdir(d) if f.endswith(".tar.gz"))[:-KEEP_DAILY]:
            os.remove(os.path.join(d, old))
        st["apiStore"] = {"ok": True, "at": now_ms(), "file": name, "bytes": os.path.getsize(os.path.join(d, name))}
        log(f"backup: {name} (the API store's snapshot and log) {st['apiStore']['bytes']} bytes")
    except Exception as e:   # noqa: BLE001
        st["apiStore"] = {"ok": False, "at": now_ms(), "error": str(e)[:200]}
        log(f"backup: the API store was not copied: {e}")


def cmd_backup(args) -> int:
    st = load_status()
    try:
        dump = retry("backup", fetch_dump)
        today = datetime.now(timezone.utc)
        name = f"aimon-{today:%Y-%m-%d}.json.gz"
        size = write_backup(os.path.join(BACKUPS, "daily", name), dump)
        iso = today.isocalendar()
        weekly = f"aimon-{iso[0]}-W{iso[1]:02d}.json.gz"
        if weekly not in files("weekly"):
            os.makedirs(os.path.join(BACKUPS, "weekly"), mode=0o700, exist_ok=True)
            shutil.copyfile(os.path.join(BACKUPS, "daily", name), os.path.join(BACKUPS, "weekly", weekly))
            os.chmod(os.path.join(BACKUPS, "weekly", weekly), 0o600)
        rotate()
        st["backup"] = {"ok": True, "at": now_ms(), "file": name, "accounts": dump["accounts"], "props": dump["count"], "bytes": size}
        log(f"backup: {name} {size} bytes, {dump['accounts']} accounts, {dump['count']} properties")
        rc = 0
    except Exception as e:   # noqa: BLE001
        prev = st.get("backup") or {}
        st["backup"] = {"ok": False, "at": now_ms(), "error": str(e)[:200], "lastOk": prev.get("lastOk") or (prev.get("at") if prev.get("ok") else 0)}
        log(f"backup: FAILED: {e}")
        rc = 1
    backup_api_store(st)
    st["backups"] = {"daily": len(files("daily")), "weekly": len(files("weekly"))}
    save_status(st)
    return rc


# ------------------------------------------------------------------ health

def http_get(url: str, timeout: int = 20) -> tuple:
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.status, r.read(400_000)


def check_api():
    v = api("hello", timeout=40)
    if v.get("server") != "aimon":
        raise RuntimeError("unexpected hello")


def check_web():
    code, body = http_get(PAGE)
    if code != 200 or b"window.AIMON_API" not in body:
        raise RuntimeError(f"HTTP {code}, no Aimon page")
    code, body = http_get(PAGE + "privacy.html")
    if code != 200:
        raise RuntimeError(f"privacy page HTTP {code}")


def check_relay():
    code, body = http_get(RELAY, timeout=8)
    if code != 200 or b'"ok":true' not in body.replace(b" ", b""):
        raise RuntimeError(f"relay HTTP {code}")


def probe_api() -> int:
    """One `hello` through the public address (Caddy, the service, and Apps Script in proxy mode): ms"""
    t0 = time.time()
    v = api("hello", timeout=20)
    if v.get("server") != "aimon":
        raise RuntimeError("unexpected hello")
    return int((time.time() - t0) * 1000)


def relay_post(path: str, obj: dict, timeout: int = 8) -> dict:
    req = urllib.request.Request(f"{RELAY_BASE}/{path}", data=json.dumps(obj).encode("utf-8"),
                                 headers={"Content-Type": "text/plain;charset=utf-8", "User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        out = json.loads(r.read().decode("utf-8"))
    if not out.get("ok"):
        raise RuntimeError(str(out.get("error")))
    return out


def probe_relay() -> int:
    """send, then wait, on a throwaway 64-hex channel nobody else knows: ms from the send to the message in hand"""
    ch = _secrets.token_hex(32)
    last = relay_post("wait", {"ch": ch, "after": -1, "ms": 0})["last"]
    t0 = time.time()
    relay_post("send", {"ch": ch, "m": {"t": "probe"}})
    got = relay_post("wait", {"ch": ch, "after": last, "ms": 3000}, timeout=10)
    ms = int((time.time() - t0) * 1000)
    if not got.get("msgs"):
        raise RuntimeError("the probe message did not come back")
    return ms


def synthetic(st: dict) -> int:
    """The synthetic monitor (docs/SERVER.md "Status page and alerts"): an API round trip and a relay round trip every run, with
    latency, in status.json. Alert (log line, status `synthetic.alert`, the public status's `probes.ok`, which the
    server-monitor mails on): the API failed API_ALERT_FAILS runs in a row, or the relay round trip failed or took over
    RELAY_ALERT_MS."""
    syn = st.get("synthetic") or {}
    alert = []
    for name, fn in (("api", probe_api), ("relay", probe_relay)):
        prev, t0 = syn.get(name) or {}, time.time()
        try:
            ms, err = fn(), None
        except Exception as e:   # noqa: BLE001
            ms, err = int((time.time() - t0) * 1000), str(e)[:160]
        e = {"ok": err is None, "ms": ms, "at": now_ms(), "fails": 0 if err is None else int(prev.get("fails") or 0) + 1}
        if err:
            e["err"] = err
        syn[name] = e
        bad = (e["fails"] >= API_ALERT_FAILS) if name == "api" else (err is not None or ms > RELAY_ALERT_MS)
        if bad:
            alert.append(name)
            log(f"health: ALERT {name} round trip {'failed ' + str(e['fails']) + ' run(s) in a row: ' + err if err else 'took ' + str(ms) + ' ms'}")
        elif prev.get("alert"):
            log(f"health: {name} round trip is back ({ms} ms)")
        e["alert"] = bad
    syn["alert"] = alert
    st["synthetic"] = syn
    return 1 if alert else 0


def cmd_health(args) -> int:
    st = load_status()
    checks = st.get("checks") or {}
    failed = 0
    for name, fn in (("relay", check_relay), ("web", check_web), ("api", check_api)):
        t0 = time.time()
        err = None
        for i in range(3):   # retried before it counts as down
            try:
                fn()
                err = None
                break
            except Exception as e:   # noqa: BLE001
                err = str(e)[:160]
                if i < 2:
                    time.sleep(0 if FAST else 5)
        prev = checks.get(name) or {}
        ms = int((time.time() - t0) * 1000)
        if err is None:
            checks[name] = {"ok": True, "ms": ms, "at": now_ms(), "fails": 0}
            if prev.get("fails"):
                log(f"health: {name} is back after {prev['fails']} failed check(s)")
        else:
            failed += 1
            checks[name] = {"ok": False, "ms": ms, "at": now_ms(), "err": err, "fails": int(prev.get("fails") or 0) + 1}
            log(f"health: {name} FAILED (3 tries): {err}")
    st["checks"] = checks
    failed += synthetic(st)
    st["host"] = os.uname().nodename if hasattr(os, "uname") else "vm"
    try:
        st["disk"] = {"freeMb": shutil.disk_usage(BACKUPS if os.path.isdir(BACKUPS) else "/").free // (1 << 20)}
    except OSError:
        pass
    st["backups"] = {"daily": len(files("daily")), "weekly": len(files("weekly"))}
    b = st.get("backup")
    if b and b.get("ok") and now_ms() - b.get("at", 0) > 36 * 3600 * 1000:
        log("health: the last good backup is older than 36 hours")
        b["stale"] = True
    save_status(st)
    return 1 if failed else 0


# ------------------------------------------------------------------ restore

def read_backup(path: str) -> dict:
    with gzip.open(path, "rt", encoding="utf-8") as f:
        d = json.load(f)
    if not isinstance(d.get("props"), dict):
        raise RuntimeError(f"{path}: not an Aimon backup")
    return d


def resolve(name: str) -> str:
    if os.path.isfile(name):
        return name
    for kind in ("daily", "weekly", "."):
        p = os.path.join(BACKUPS, kind, name)
        if os.path.isfile(p):
            return p
    raise RuntimeError(f"no backup {name}")


def key_ok(aid: str, key: str, raw: str) -> bool:
    """The same rule as the server's restoreKeyOk_: only this account's own keys."""
    if key in (f"a:{aid}", f"q:{aid}", f"pc:{aid}") or key.startswith(f"o:{aid}:"):
        return True
    if key.startswith("g:"):
        return raw == aid
    if key.startswith("d:"):
        try:
            return json.loads(raw).get("a") == aid
        except ValueError:
            return False
    return False


def accounts_of(props: dict) -> dict:
    out = {}
    for k, raw in props.items():
        if k.startswith("a:"):
            try:
                out[k[2:]] = json.loads(raw)
            except ValueError:
                pass
    return out


def summary(aid: str, acct: dict, props: dict) -> dict:
    mine = {k: v for k, v in props.items() if key_ok(aid, k, v)}
    docs = [k for k in mine if k.startswith(f"o:{aid}:")]
    coins = ledger = None
    try:
        coins = json.loads(props[f"o:{aid}:wallet"])["value"]["coins"]
    except (KeyError, ValueError, TypeError):
        pass
    try:
        ledger = len(json.loads(props[f"o:{aid}:ledger"])["value"]["entries"])
    except (KeyError, ValueError, TypeError):
        pass
    return {"email": acct.get("email", ""), "devices": len(acct.get("devs", {})), "docs": len(docs), "keys": len(mine),
            "coins": coins, "ledger": ledger}


def cmd_restore(args) -> int:
    if args.list or not args.file:
        for kind in ("daily", "weekly"):
            for n in files(kind):
                p = os.path.join(BACKUPS, kind, n)
                print(f"{kind}/{n}  {os.path.getsize(p)} bytes  {datetime.fromtimestamp(os.path.getmtime(p)):%Y-%m-%d %H:%M}")
        return 0
    path = resolve(args.file)
    backup = read_backup(path)
    props = backup["props"]
    accts = accounts_of(props)
    print(f"{path}: made {datetime.fromtimestamp(backup.get('at', 0) / 1000, timezone.utc):%Y-%m-%d %H:%M}Z, "
          f"{backup.get('accounts', len(accts))} accounts, {len(props)} properties")
    chosen = list(accts) if args.all else ([args.account] if args.account else [])
    if args.account and args.account not in accts:
        print(f"account {args.account} is not in this backup")
        return 2
    live = None
    try:
        live = fetch_dump()["props"]
    except Exception as e:   # noqa: BLE001
        print(f"(could not read the live server for the comparison: {e})")
    live_accts = accounts_of(live) if live is not None else {}
    for aid, acct in sorted(accts.items(), key=lambda kv: kv[1].get("email", "")):
        s = summary(aid, acct, props)
        mark = "*" if aid in chosen else " "
        diff = ""
        if live is not None:
            if aid not in live_accts:
                diff = "NOT on the live server"
            else:
                mine = {k: v for k, v in props.items() if k.startswith(f"o:{aid}:")}
                changed = sum(1 for k, v in mine.items() if live.get(k) != v)
                missing = sum(1 for k in mine if k not in live)
                extra = sum(1 for k in live if k.startswith(f"o:{aid}:") and k not in mine)
                diff = f"live differs in {changed} of {len(mine)} documents ({missing} missing live, {extra} only live)"
        print(f"{mark} {aid}  {s['email'] or '(no address)'}  devices {s['devices']}  docs {s['docs']}  coins {s['coins']}  "
              f"ledger {s['ledger']}  {diff}")
    if not chosen:
        print("dry run: nothing written. Add --account ID or --all (and --apply) to restore.")
        return 0
    if not args.apply:
        print(f"dry run: would write the properties of {len(chosen)} account(s). Add --apply to do it.")
        return 0
    if live is not None:   # a way back from the restore itself
        pre = os.path.join(BACKUPS, "pre-restore", f"pre-restore-{datetime.now(timezone.utc):%Y%m%d-%H%M%S}.json.gz")
        write_backup(pre, {"v": 1, "at": now_ms(), "count": len(live), "accounts": len(live_accts), "props": live})
        print(f"saved the live state first: {pre}")
    rc = 0
    for aid in chosen:
        mine = {k: v for k, v in props.items() if key_ok(aid, k, v)}
        text = json.dumps(mine, ensure_ascii=False, separators=(",", ":"))
        ts = str(now_ms())
        try:
            r = api("backupRestore", ts, aid, text, sign("restore", ts, aid, sha(text)), timeout=120)
            print(f"restored {aid}: {r['restored']} properties")
            log(f"restore: {aid} {r['restored']} properties from {os.path.basename(path)}")
        except Exception as e:   # noqa: BLE001
            print(f"FAILED {aid}: {e}")
            rc = 1
    return rc


def cmd_status(args) -> int:
    print(json.dumps(load_status(), ensure_ascii=False, indent=2))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("backup").set_defaults(fn=cmd_backup)
    sub.add_parser("health").set_defaults(fn=cmd_health)
    sub.add_parser("status").set_defaults(fn=cmd_status)
    r = sub.add_parser("restore")
    r.add_argument("file", nargs="?")
    r.add_argument("--list", action="store_true")
    r.add_argument("--account")
    r.add_argument("--all", action="store_true")
    r.add_argument("--apply", action="store_true")
    r.set_defaults(fn=cmd_restore)
    args = ap.parse_args()
    try:
        return args.fn(args)
    except Exception as e:   # noqa: BLE001
        log(f"{args.cmd}: error: {e}")
        print(f"error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
