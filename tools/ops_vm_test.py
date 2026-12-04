"""Test of web/aimon-ops.py (the VM's backup, restore and health program; docs/SERVER.md "Operations") against a fake
server on localhost that checks the signatures the way server/Ops.js does: a backup with rotation (14 daily, 8 weekly),
a failing API (logged, retried, status says so), the health check of API / page / relay (an outage is logged and counted,
a recovery is noticed), the restore dry run (writes nothing), restore of one account (only its keys, a pre-restore backup
first) and a forged secret refused. Standard library only; no live server and no VM is touched.

    python -X utf8 tools/ops_vm_test.py
"""
import gzip
import hashlib
import hmac
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROG = os.path.join(ROOT, "web", "aimon-ops.py")
SECRET = "ab" * 32
sha = lambda t: hashlib.sha256(t.encode("utf-8")).hexdigest()
sig = lambda *lines: hmac.new(SECRET.encode(), "\n".join(lines).encode("utf-8"), hashlib.sha256).hexdigest()

A1, A2 = "1" * 16, "2" * 16
props = {
    f"a:{A1}": json.dumps({"email": "a@example.com", "devs": {"pc:x": {"k": "kk"}}}),
    f"o:{A1}:wallet": json.dumps({"seq": 1, "value": {"coins": 5}}),
    f"o:{A1}:ledger": json.dumps({"seq": 1, "value": {"entries": [{"n": 1}]}}),
    f"d:kk": json.dumps({"a": A1, "id": "pc:x"}),
    f"g:ggg": A1,
    f"a:{A2}": json.dumps({"email": "b@example.com", "devs": {}}),
    f"o:{A2}:wallet": json.dumps({"seq": 1, "value": {"coins": 9}}),
}
state = {"relay_down": False, "relay_delay": 0.0, "relay": {}, "relay_id": 100}
state.update({"props": dict(props), "api_down": False, "page_down": False, "used": set(), "pushed": None, "restored": []})


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/relay/ping":
            return self.send(200, '{"ok":true}')
        if state["page_down"]:
            return self.send(503, "down")
        if self.path in ("/", "/privacy.html"):
            return self.send(200, "<html>window.AIMON_API</html>", "text/html")
        self.send(404, "no")

    def relay(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])).decode("utf-8"))
        if state["relay_down"]:
            return self.send(500, "down")
        time.sleep(state["relay_delay"])
        msgs = state["relay"].setdefault(body["ch"], [])
        if self.path == "/relay/send":
            state["relay_id"] += 1
            msgs.append({"id": state["relay_id"], **body["m"]})
            return self.send(200, json.dumps({"ok": True, "id": state["relay_id"]}))
        last = msgs[-1]["id"] if msgs else state["relay_id"]
        return self.send(200, json.dumps({"ok": True, "last": last, "msgs": [m for m in msgs if m["id"] > body["after"]]}))

    def do_POST(self):
        if self.path.startswith("/relay/"):
            return self.relay()
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])).decode("utf-8"))
        if state["api_down"]:
            return self.send(500, "down")
        fn, a = body["fn"], body["args"]

        def ok(v): self.send(200, json.dumps({"ok": True, "v": v}))
        def no(e): self.send(200, json.dumps({"ok": False, "error": e}))
        def verify(lines, ts, s):
            if abs(time.time() * 1000 - int(ts)) > 300000 or not hmac.compare_digest(s, sig(*lines)) or s in state["used"]:
                return False
            state["used"].add(s)
            return True
        if fn == "hello":
            return ok({"server": "aimon"})
        if fn == "backupDump":
            if not verify(["backup", a[0]], a[0], a[1]):
                return no("auth: the request could not be verified")
            p = state["props"]
            return ok({"v": 1, "at": int(time.time() * 1000), "count": len(p), "accounts": sum(k.startswith("a:") for k in p), "props": p})
        if fn == "opsStatus":
            if not verify(["status", a[0], sha(a[1])], a[0], a[2]):
                return no("auth: the request could not be verified")
            state["pushed"] = json.loads(a[1])
            return ok({"stored": True})
        if fn == "backupRestore":
            if not verify(["restore", a[0], a[1], sha(a[2])], a[0], a[3]):
                return no("auth: the request could not be verified")
            mine = json.loads(a[2])
            state["restored"].append((a[1], sorted(mine)))
            state["props"].update(mine)
            return ok({"restored": len(mine), "skipped": 0, "account": a[1]})
        no("not_found: no function")


srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
base = f"http://127.0.0.1:{srv.server_port}"
tmp = tempfile.mkdtemp()
secret_file = os.path.join(tmp, "backup-secret")
open(secret_file, "w").write(SECRET)
os.makedirs(os.path.join(tmp, "public"))
env = dict(os.environ, AIMON_API=base + "/api", AIMON_PAGE=base + "/", AIMON_RELAY=base + "/relay/ping", AIMON_SECRET_FILE=secret_file,
           AIMON_BACKUPS=os.path.join(tmp, "backups"), AIMON_STATE=os.path.join(tmp, "state"), AIMON_PUBLIC=os.path.join(tmp, "public"), AIMON_FAST="1", PYTHONUTF8="1",
           AIMON_RELAY_ALERT_MS="150", AIMON_API_DATA=os.path.join(tmp, "api-store"))
fails = []


def run(*args, e=None):
    return subprocess.run([sys.executable, "-X", "utf8", PROG, *args], env=e or env, capture_output=True, text=True, encoding="utf-8")


def check(name, cond, detail=""):
    print(("ok   " if cond else "FAIL ") + name + (f"  ({detail})" if detail and not cond else ""))
    if not cond:
        fails.append(name)


def status():
    return json.load(open(os.path.join(tmp, "state", "status.json"), encoding="utf-8"))


def public():
    return json.load(open(os.path.join(tmp, "public", "status.json"), encoding="utf-8"))


# the fake's API path: urllib posts to /api (any path answers)
r = run("backup")
check("backup runs", r.returncode == 0, r.stderr[-300:])
daily = os.listdir(os.path.join(tmp, "backups", "daily"))
weekly = os.listdir(os.path.join(tmp, "backups", "weekly"))
check("one daily and one weekly file", len(daily) == 1 and len(weekly) == 1, f"{daily} {weekly}")
d = json.load(gzip.open(os.path.join(tmp, "backups", "daily", daily[0]), "rt", encoding="utf-8"))
check("the backup holds every property", d["props"] == props and d["accounts"] == 2)
check("status says backup ok and was pushed", status()["backup"]["ok"] and state["pushed"] and state["pushed"]["backup"]["accounts"] == 2)
pub = public()
check("the public status has the backup's time and nothing else", set(pub) == {"checked", "backup"} and set(pub["backup"]) == {"last", "ok"}
      and pub["backup"]["ok"] is True and abs(pub["backup"]["last"] - status()["backup"]["at"] // 1000) <= 1, str(pub))
if os.name == "posix":
    check("the file is private", oct(os.stat(os.path.join(tmp, "backups", "daily", daily[0])).st_mode & 0o777) == "0o600")

# rotation: 20 old dailies and 12 old weeklies leave 14 and 8
for i in range(20):
    open(os.path.join(tmp, "backups", "daily", f"aimon-2020-01-{i + 1:02d}.json.gz"), "wb").write(b"x")
for i in range(12):
    open(os.path.join(tmp, "backups", "weekly", f"aimon-2020-W{i + 1:02d}.json.gz"), "wb").write(b"x")
run("backup")
nd, nw = len(os.listdir(os.path.join(tmp, "backups", "daily"))), len(os.listdir(os.path.join(tmp, "backups", "weekly")))
check("rotation keeps 14 daily and 8 weekly", nd == 14 and nw == 8, f"{nd} {nw}")
check("today's backup survives the rotation", daily[0] in os.listdir(os.path.join(tmp, "backups", "daily")))
pub = public()   # the last good backup is now this one

# a failing API: logged, retried, status says so, the old backups stay
state["api_down"] = True
r = run("backup")
check("a failed backup exits 1", r.returncode == 1)
check("status says the backup failed", status()["backup"]["ok"] is False and "error" in status()["backup"])
check("the public status keeps the last good backup's time, without the error",
      public()["backup"]["ok"] is False and public()["backup"]["last"] == pub["backup"]["last"] and "error" not in json.dumps(public()), str(public()))
log = open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read()
check("the failure is logged with its 3 tries", log.count("backup: try") >= 3 and "backup: FAILED" in log)
check("the old backups stay", len(os.listdir(os.path.join(tmp, "backups", "daily"))) == 14)
state["api_down"] = False

# health: all good, then the page and API down, then back
r = run("health")
check("health is fine", r.returncode == 0 and all(c["ok"] for c in status()["checks"].values()), r.stderr[-300:])
state["page_down"] = True; state["api_down"] = True
r = run("health")
st = status()
check("health notices the outage", r.returncode == 1 and not st["checks"]["web"]["ok"] and not st["checks"]["api"]["ok"] and st["checks"]["relay"]["ok"])
r = run("health")
check("consecutive failures are counted", status()["checks"]["web"]["fails"] == 2)
log = open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read()
check("the outage is logged", "health: web FAILED" in log and "health: api FAILED" in log)
state["page_down"] = False; state["api_down"] = False
r = run("health")
check("recovery is noticed", r.returncode == 0 and status()["checks"]["web"]["fails"] == 0 and "health: web is back" in open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read())
check("the admin view gets the status", state["pushed"] and state["pushed"]["checks"]["api"]["ok"])

# the synthetic monitor: an API and a relay round trip each run, with latency
syn = status()["synthetic"]
check("health records the API and relay round trips", syn["api"]["ok"] and syn["relay"]["ok"] and isinstance(syn["api"]["ms"], int) and syn["alert"] == [], str(syn))
check("a probe channel is throwaway and 64 hex", all(len(c) == 64 for c in state["relay"]) and len(state["relay"]) >= 1)
check("the public status says the probes are fine", public().get("probes") == {"ok": True}, str(public()))
state["api_down"] = True
codes = [run("health").returncode for _ in range(3)]
syn = status()["synthetic"]
log = open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read()
check("the API fails 3 runs in a row: alert", syn["api"]["fails"] == 3 and syn["alert"] == ["api"] and "ALERT api" in log, str(syn))
check("the alert reaches the public status and the admin view", public()["probes"] == {"ok": False} and state["pushed"] is not None)
state["api_down"] = False
run("health")
check("the API probe recovers", status()["synthetic"]["alert"] == [] and public()["probes"] == {"ok": True} and "api round trip is back" in open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read())
state["api_down"] = True
codes = [run("health").returncode for _ in range(2)]
check("two API failures in a row do not alert yet", status()["synthetic"]["api"]["fails"] == 2 and status()["synthetic"]["alert"] == [])
state["api_down"] = False
state["relay_delay"] = 0.2
r = run("health")
check("a relay round trip over the limit alerts at once", r.returncode == 1 and status()["synthetic"]["alert"] == ["relay"] and status()["synthetic"]["relay"]["ms"] > 150, str(status()["synthetic"]))
state["relay_delay"] = 0.0
state["relay_down"] = True
run("health")
check("a failing relay probe alerts", status()["synthetic"]["alert"] == ["relay"] and status()["synthetic"]["relay"]["err"])
state["relay_down"] = False
run("health")
check("the relay probe recovers", status()["synthetic"]["alert"] == [])

# the API store's snapshot and log are in the backup
api_store = os.path.join(tmp, "api-store"); os.makedirs(api_store)
open(os.path.join(api_store, "snapshot.json"), "w").write('{"v":1,"props":{"a":"1"}}')
open(os.path.join(api_store, "log.jsonl"), "wb").write(b'{"s":{"b":"2"}}\n')
import tarfile
r = run("backup")
tars = os.listdir(os.path.join(tmp, "backups", "api-store")) if os.path.isdir(os.path.join(tmp, "backups", "api-store")) else []
check("the backup keeps the API store's snapshot and log", r.returncode == 0 and len(tars) == 1 and status()["apiStore"]["ok"], r.stderr[-300:])
with tarfile.open(os.path.join(tmp, "backups", "api-store", tars[0])) as tf:
    check("the tar holds both files", sorted(tf.getnames()) == ["log.jsonl", "snapshot.json"] and tf.extractfile("log.jsonl").read() == b'{"s":{"b":"2"}}\n')
os.remove(os.path.join(api_store, "snapshot.json")); os.remove(os.path.join(api_store, "log.jsonl"))

# restore: dry run writes nothing; one account; the pre-restore backup
backup_name = daily[0]
state["props"][f"o:{A1}:wallet"] = json.dumps({"seq": 2, "value": {"coins": 0}})   # the live server lost the coins
r = run("restore", backup_name)
check("a dry run lists the accounts and the difference", r.returncode == 0 and A1 in r.stdout and "differs in 1" in r.stdout and not state["restored"], r.stdout[-500:])
r = run("restore", backup_name, "--account", A1)
check("a dry run of one account writes nothing", "dry run" in r.stdout and not state["restored"])
r = run("restore", backup_name, "--account", A1, "--apply")
check("--apply restores the account", r.returncode == 0 and state["restored"] and state["restored"][0][0] == A1, r.stdout + r.stderr)
check("only that account's keys were sent", all(f"{A2}" not in k for k in state["restored"][0][1]) and f"d:kk" in state["restored"][0][1] and f"g:ggg" in state["restored"][0][1])
check("the live coins are back", json.loads(state["props"][f"o:{A1}:wallet"])["value"]["coins"] == 5)
check("a pre-restore backup was saved", len(os.listdir(os.path.join(tmp, "backups", "pre-restore"))) == 1)
r = run("restore", "--list")
check("--list shows the files", "daily/" in r.stdout and "weekly/" in r.stdout)
open(secret_file, "w").write("cd" * 32)
state["api_down"] = False
r = run("backup")
check("a wrong secret is refused by the server", r.returncode == 1 and "auth" in open(os.path.join(tmp, "state", "ops.log"), encoding="utf-8").read().splitlines()[-3])

srv.shutdown()
print("FAILED: " + ", ".join(fails) if fails else "all checks passed")
sys.exit(1 if fails else 0)
