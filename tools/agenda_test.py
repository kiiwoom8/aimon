#!/usr/bin/env python3
"""Checks web/agenda.py (docs/SERVER.md "Modules": 일정 알림 and 날씨 기분): starts it on a free port with stub Google and
Open-Meteo servers, and walks the consent, the events, the acknowledgements and the weather over real HTTP.

    python -X utf8 tools/agenda_test.py
"""
import http.client
import http.server
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

ROOT = pathlib.Path(__file__).resolve().parent.parent
fails = 0
CH = "ab" * 32
CH2 = "cd" * 32
CH3 = "ef" * 32


def check(name, cond, extra=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "  " + str(extra)))
    if not cond:
        fails += 1


hits = {"token": 0, "cal": 0, "geo": 0, "forecast": 0, "revoke": 0}
stub_state = {"grant": "good", "code": 0, "city": "Seoul"}
gcal = {"events": {}, "seq": 0, "token": 0, "log": [], "gone_token": False, "fail": 0}   # the fake Google Calendar of the write grant


def iso(offset_s, zone="+09:00"):
    t = time.time() + offset_s + 9 * 3600
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(t)) + zone


class Stub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def out(self, status, obj):
        raw = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def gcal_etag(self, ev):
        gcal["seq"] += 1
        ev["etag"] = '"e%d"' % gcal["seq"]
        ev["updated"] = "2026-12-11T10:00:%02d.000Z" % (gcal["seq"] % 60)
        gcal["token"] += 1
        ev["_t"] = gcal["token"]

    def gcal_write(self, method, raw):
        """insert / patch / delete of the fake calendar; every call is logged as (method, id, If-Match)"""
        p = urllib.parse.urlparse(self.path).path
        gid = urllib.parse.unquote(p.rsplit("/", 1)[1]) if p.rstrip("/") != "/cal/calendars/primary/events" else ""
        body = json.loads(raw.decode() or "{}") if raw else {}
        im = self.headers.get("If-Match")
        gcal["log"].append((method, gid or body.get("id"), im))
        if gcal["fail"]:
            gcal["fail"] -= 1
            return self.out(500, {})
        ev = gcal["events"].get(gid or body.get("id"))
        if method == "POST":
            if ev is not None:
                return self.out(409, {"error": {"code": 409}})
            ev = dict(body)
            gcal["events"][ev["id"]] = ev
            self.gcal_etag(ev)
            return self.out(200, ev)
        if ev is None:
            return self.out(404, {})
        if im and im != ev["etag"]:
            return self.out(412, {})
        if method == "DELETE":
            ev["status"] = "cancelled"
            self.gcal_etag(ev)
            return self.out(200, {})
        ev.update(body)
        ev["status"] = body.get("status", "confirmed")
        self.gcal_etag(ev)
        return self.out(200, ev)

    def do_PATCH(self):
        n = int(self.headers.get("Content-Length", "0"))
        self.gcal_write("PATCH", self.rfile.read(n))

    def do_DELETE(self):
        self.gcal_write("DELETE", b"")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(n)
        if self.path.startswith("/cal/"):
            return self.gcal_write("POST", raw)
        form = urllib.parse.parse_qs(raw.decode())
        if self.path == "/token":
            hits["token"] += 1
            if form.get("grant_type") == ["authorization_code"]:
                if form.get("code") == ["bad"]:
                    return self.out(400, {"error": "invalid_grant"})
                scope = "https://www.googleapis.com/auth/calendar.readonly"
                if form.get("code") == ["narrow"]:
                    scope = "openid"
                if form.get("code") == ["write"]:
                    return self.out(200, {"access_token": "atw", "expires_in": 3600, "refresh_token": "rtw",
                                          "scope": "https://www.googleapis.com/auth/calendar.events"})
                return self.out(200, {"access_token": "at1", "expires_in": 3600, "refresh_token": "rt1", "scope": scope})
            if stub_state["grant"] == "revoked":
                return self.out(400, {"error": "invalid_grant"})
            if form.get("refresh_token") == ["rtw"]:
                return self.out(200, {"access_token": "atw", "expires_in": 3600})
            return self.out(200, {"access_token": "at2", "expires_in": 3600})
        if self.path == "/revoke":
            hits["revoke"] += 1
            return self.out(200, {})
        self.out(404, {})

    def do_GET(self):
        p = urllib.parse.urlparse(self.path)
        if p.path.startswith("/cal/calendars/primary/events") and self.headers.get("Authorization") == "Bearer atw":
            q = urllib.parse.parse_qs(p.query)
            if p.path != "/cal/calendars/primary/events":
                ev = gcal["events"].get(urllib.parse.unquote(p.path.rsplit("/", 1)[1]))
                return self.out(200, {k: v for k, v in ev.items() if k != "_t"}) if ev else self.out(404, {})
            tok = q.get("syncToken", [""])[0]
            if tok and (gcal["gone_token"] or not tok.startswith("t")):
                gcal["gone_token"] = False
                return self.out(410, {})
            since = int(tok[1:]) if tok else 0
            items = [{k: v for k, v in e.items() if k != "_t"} for e in gcal["events"].values() if e["_t"] > since
                     and (tok or e.get("status") != "cancelled")]
            return self.out(200, {"items": items, "nextSyncToken": "t%d" % gcal["token"]})
        if p.path == "/cal/calendars/primary/events":
            hits["cal"] += 1
            if self.headers.get("Authorization") not in ("Bearer at1", "Bearer at2"):
                return self.out(401, {})
            return self.out(200, {"items": [
                {"id": "far", "summary": "Later", "start": {"dateTime": iso(7200)}},
                {"id": "soon", "summary": "  Team   sync ", "start": {"dateTime": iso(540)}},
                {"id": "day", "summary": "All day", "start": {"date": "2030-01-01"}},
                {"id": "gone", "summary": "Cancelled", "status": "cancelled", "start": {"dateTime": iso(300)}},
                {"id": "no", "summary": "Declined", "start": {"dateTime": iso(400)},
                 "attendees": [{"self": True, "responseStatus": "declined"}]},
                {"id": "past", "summary": "Past", "start": {"dateTime": iso(-3600)}},
                {"id": "utc", "start": {"dateTime": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 9000))}},
            ]})
        if p.path == "/geo":
            hits["geo"] += 1
            q = urllib.parse.parse_qs(p.query)
            if q.get("name") == ["Nowhere"]:
                return self.out(200, {"generationtime_ms": 0.1})
            return self.out(200, {"results": [{"name": "Seoul", "latitude": 37.57, "longitude": 126.98}]})
        if p.path == "/forecast":
            hits["forecast"] += 1
            return self.out(200, {"current": {"temperature_2m": 11.6, "weather_code": stub_state["code"], "is_day": 1}})
        self.out(404, {})


class Client:
    def __init__(self, port):
        self.c = http.client.HTTPConnection("127.0.0.1", port, timeout=20)

    def post(self, path, obj):
        self.c.request("POST", path, body=json.dumps(obj), headers={"Content-Type": "text/plain;charset=utf-8"})
        r = self.c.getresponse()
        return r.status, json.loads(r.read())

    def get(self, path, headers=None):
        self.c.request("GET", path, headers=headers or {})
        r = self.c.getresponse()
        return r.status, r.read().decode("utf-8")


def main():
    stub = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Stub)
    threading.Thread(target=stub.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d" % stub.server_address[1]
    tmp = tempfile.mkdtemp()
    conf = os.path.join(tmp, "oauth.json")
    state = os.path.join(tmp, "state", "tokens.json")
    env = dict(os.environ, AIMON_AGENDA_CONF=conf, AIMON_AGENDA_STATE=state, AIMON_AGENDA_AUTH=base + "/auth",
               AIMON_AGENDA_TOKEN=base + "/token", AIMON_AGENDA_REVOKE=base + "/revoke", AIMON_AGENDA_CAL=base + "/cal",
               AIMON_AGENDA_GEO=base + "/geo", AIMON_AGENDA_FORECAST=base + "/forecast")

    def start():
        proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "agenda.py"), "0"], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        port = int(proc.stdout.readline().strip().rsplit(":", 1)[1])
        return proc, Client(port)

    proc, c = start()
    try:
        s, d = c.get("/agenda/ping")
        check("ping", s == 200 and json.loads(d) == {"ok": True}, (s, d))
        s, d = c.post("/agenda/state", {"ch": "nothex"})
        check("a channel must be 64 hex", s == 400 and not d["ok"], (s, d))
        s, d = c.post("/agenda/state", {"ch": CH})
        check("not configured, not connected", s == 200 and d == {"ok": True, "configured": False, "connected": False, "write": False}, d)
        s, d = c.post("/agenda/connect", {"ch": CH})
        check("connect without a Google client says unavailable", s == 503 and d["error"].startswith("unavailable:"), d)

        pathlib.Path(conf).write_text(json.dumps({"client_id": "cid", "client_secret": "sec",
                                                  "redirect_uri": "https://example.test/agenda/callback"}))
        s, d = c.post("/agenda/events", {"ch": CH})
        check("events before connecting: not_connected", s == 401 and d["error"].startswith("not_connected:"), (s, d))
        s, d = c.post("/agenda/connect", {"ch": CH, "hint": "kim@example.com"})
        q = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query) if s == 200 else {}
        check("connect: only the calendar.readonly scope, offline, incremental",
              q.get("scope") == ["https://www.googleapis.com/auth/calendar.readonly"] and q.get("access_type") == ["offline"]
              and q.get("include_granted_scopes") == ["true"] and q.get("client_id") == ["cid"]
              and q.get("login_hint") == ["kim@example.com"], d)
        state_nonce = q["state"][0]

        s, page = c.get("/agenda/callback?code=x&state=" + "0" * 48)
        check("an unknown state is refused", s == 400, page)
        s, page = c.get("/agenda/callback?code=x&state=" + "0" * 48, {"Accept-Language": "ja,en;q=0.8"})
        check("the callback page follows Accept-Language", s == 400 and "リンクの有効期限が切れました" in page and "lang=ja" in page, page)
        s, page = c.get("/agenda/callback?error=access_denied&state=" + state_nonce)
        check("a refused consent connects nothing", s == 200 and "연결하지 않았어요" in page, page)
        s, d = c.post("/agenda/state", {"ch": CH})
        check("still not connected", d["connected"] is False, d)

        s, d = c.post("/agenda/connect", {"ch": CH})
        state_nonce = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query)["state"][0]
        s, page = c.get("/agenda/callback?code=narrow&state=" + state_nonce)
        check("a grant without the calendar scope is refused", s == 400 and "권한" in page, page)
        s, d = c.post("/agenda/connect", {"ch": CH})
        state_nonce = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query)["state"][0]
        s, page = c.get("/agenda/callback?code=good&state=" + state_nonce)
        check("the consent connects", s == 200 and "연결했어요" in page, (s, page))
        s, page2 = c.get("/agenda/callback?code=good&state=" + state_nonce)
        check("a state works once", s == 400, page2)
        s, d = c.post("/agenda/state", {"ch": CH})
        check("connected", d["connected"] is True, d)
        s, d = c.post("/agenda/state", {"ch": CH2})
        check("another channel is not", d["connected"] is False, d)
        mode = os.stat(state).st_mode & 0o777
        check("the token file is private", os.name == "nt" or mode == 0o600, oct(mode))
        check("the refresh token is stored under the channel's hash, not the channel",
              CH not in pathlib.Path(state).read_text() and "rt1" in pathlib.Path(state).read_text())

        s, d = c.post("/agenda/events", {"ch": CH})
        ids = [e["id"] for e in d.get("events", [])]
        check("events: timed, upcoming, sorted; all-day, cancelled, declined and past ones left out",
              s == 200 and ids == ["soon", "far", "utc"], d)
        check("the title is cleaned and a missing one named", d["events"][0]["title"] == "Team sync"
              and d["events"][2]["title"] == "(제목 없음)", d)
        check("start is ms", abs(d["events"][0]["start"] - (time.time() + 540) * 1000) < 5000, d)
        check("nothing seen yet", not any(e["seen"] for e in d["events"]), d)
        n = hits["cal"]
        s, d = c.post("/agenda/events", {"ch": CH})
        check("events are cached for two minutes", hits["cal"] == n, hits)
        key = "soon@%d" % d["events"][0]["start"]
        s, d = c.post("/agenda/events", {"ch": CH, "ack": key})
        check("an acknowledged event is marked seen for everyone on the channel",
              d["events"][0]["seen"] and not d["events"][1]["seen"], d)
        s, d = c.post("/agenda/events", {"ch": CH2})
        check("the other account is not connected", s == 401, (s, d))

        proc.terminate()
        proc.wait(5)
        proc, c = start()
        s, d = c.post("/agenda/state", {"ch": CH})
        check("the connection survives a restart", d["connected"] is True, d)
        s, d = c.post("/agenda/events", {"ch": CH})
        check("events after a restart", s == 200 and d["events"][0]["id"] == "soon" and not d["events"][0]["seen"], (s, d))

        # weather
        stub_state["code"] = 61
        s, d = c.post("/agenda/weather", {"ch": CH2, "city": " Seoul "})
        check("weather: rain", s == 200 and d["kind"] == "rain" and d["mood"] == "rain" and d["text"] == "비 12°"
              and d["name"] == "Seoul", (s, d))
        g, f = hits["geo"], hits["forecast"]
        stub_state["code"] = 0
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "seoul"})
        check("weather is cached an hour per city (any spelling of the case)", d["kind"] == "rain" and hits["geo"] == g
              and hits["forecast"] == f, (d, hits))
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "seoul", "l": "en"})
        check("the cached weather speaks the client's language", d["text"] == "Rain 12°" and d["kind"] == "rain" and "_w" not in d, d)
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "seoul", "l": "ja"})
        check("... in Japanese too", d["text"] == "雨 12°", d)
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "Nowhere", "l": "en"})
        check("an error keeps its kind and takes the language", s == 404 and d["error"] == "not_found: City not found", (s, d))
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "", "l": "ja"})
        check("... and the Japanese one", s == 400 and d["error"].startswith("invalid_argument:"), (s, d))
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "Seoul Station"})
        check("a new city: clear in the day is the clear mood", d["kind"] == "clear" and d["mood"] == "clear"
              and d["text"] == "맑음 12°", d)
        stub_state["code"] = 3
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "Busan"})
        check("clouds have no mood", d["kind"] == "cloud" and d["mood"] == "", d)
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "Nowhere"})
        check("an unknown city", s == 404 and d["error"].startswith("not_found:"), (s, d))
        s, d = c.post("/agenda/weather", {"ch": CH, "city": ""})
        check("an empty city", s == 400, (s, d))
        s, d = c.post("/agenda/weather", {"ch": CH, "city": "x" * 41})
        check("a long city", s == 400, (s, d))

        # rate limit
        for i in range(45):
            s, d = c.post("/agenda/state", {"ch": CH2})
            if s == 429:
                break
        check("a channel is rate limited", s == 429, s)

        # gcal: the calendar tab's two-way sync (write scope)
        s, d = c.post("/agenda/connect", {"ch": CH3, "write": True})
        q = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query) if s == 200 else {}
        check("connect with write asks for calendar.events", q.get("scope") == ["https://www.googleapis.com/auth/calendar.events"], d)
        c.get("/agenda/callback?code=write&state=" + q["state"][0])
        s, d = c.post("/agenda/state", {"ch": CH3})
        check("state says the grant can write", d.get("connected") is True and d.get("write") is True, d)
        s, d = c.post("/agenda/state", {"ch": CH})
        check("a read-only grant can not write", d.get("connected") is True and d.get("write") is False, d)
        s, d = c.post("/agenda/gcal", {"ch": CH, "ops": [], "min": "2026-01-01"})
        check("gcal needs the write grant", s == 401 and d["error"].startswith("not_connected:"), (s, d))

        body = {"summary": "Dentist", "start": {"dateTime": "2026-12-12T10:00:00+09:00"}, "end": {"dateTime": "2026-12-12T11:00:00+09:00"},
                "bogus": 1}
        s, d = c.post("/agenda/gcal", {"ch": CH3, "min": "2026-12-01", "ops": [
            {"op": "put", "id": "ama1b2c3", "ref": "a", "body": body},
            {"op": "put", "id": "NOT VALID!", "ref": "x", "body": body}]})
        r = d.get("results", [])
        check("an insert answers its status and etag; a bad id is skipped", s == 200 and len(r) == 1 and r[0]["ref"] == "a"
              and r[0]["status"] == 200 and r[0]["etag"] == '"e1"', (s, d))
        check("only the known fields reach Google", "bogus" not in gcal["events"]["ama1b2c3"], gcal["events"])
        check("the list answers the changed events and a sync token", [x["id"] for x in d["items"]] == ["ama1b2c3"]
              and d["tok"] == "t1" and d["reset"] is False, d)
        gcal["log"].clear()
        s, d = c.post("/agenda/gcal", {"ch": CH3, "min": "2026-12-01", "ops": [{"op": "put", "id": "ama1b2c3", "ref": "a", "body": body}]})
        check("a retried insert (answer lost) is a 409 that hands back what Google holds, and writes nothing", d["results"][0]["status"] == 409
              and d["results"][0]["cur"]["etag"] == '"e1"' and d["results"][0]["cur"]["summary"] == "Dentist"
              and [x[0] for x in gcal["log"]] == ["POST"], (d["results"], gcal["log"]))
        gcal["log"].clear()
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t2", "ops": [{"op": "put", "id": "ama1b2c3", "etag": '"e1"', "ref": "a", "body": body}]})
        check("the update that follows carries the etag it was handed", d["results"][0]["status"] == 200 and gcal["log"][-1][:3] == ("PATCH", "ama1b2c3", '"e1"'), (d["results"], gcal["log"]))
        gcal["log"].clear()
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t2", "ops": [
            {"op": "put", "id": "ama1b2c3", "etag": '"e1"', "ref": "a", "body": {"summary": "Old"}}]})
        check("a stale etag is a 412, nothing written, and the answer says so", d["results"][0]["status"] == 412
              and gcal["events"]["ama1b2c3"]["summary"] == "Dentist" and gcal["log"][0][2] == '"e1"', (d, gcal["log"]))
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t2", "ops": [
            {"op": "put", "id": "ama1b2c3", "etag": gcal["events"]["ama1b2c3"]["etag"], "ref": "a", "body": {"summary": "New"}}]})
        check("a patch with the current etag lands", d["results"][0]["status"] == 200 and gcal["events"]["ama1b2c3"]["summary"] == "New"
              and gcal["events"]["ama1b2c3"]["end"]["dateTime"].startswith("2026-12-12T11"), d)
        gcal["events"]["remote1"] = {"id": "remote1", "summary": "From Google", "start": {"date": "2026-12-20"}, "end": {"date": "2026-12-21"}}
        gcal["seq"] += 1
        gcal["token"] += 1
        gcal["events"]["remote1"].update(etag='"r1"', updated="2026-12-11T09:00:00.000Z", _t=gcal["token"])
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t%d" % (gcal["token"] - 2), "ops": [], "get": ["ama1b2c3", "vvvvv9"]})
        check("the list brings what changed since the token; get names are fetched (an unknown one skipped)",
              {x["id"] for x in d["items"]} >= {"remote1", "ama1b2c3"} and d["missing"] == ["vvvvv9"], d)
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t1", "ops": [{"op": "del", "id": "ama1b2c3", "etag": "\"old\"", "ref": "d"}]})
        check("a delete carries If-Match too (412 on a stale one)", d["results"][0]["status"] == 412 and gcal["log"][-1][2] == '"old"', d)
        gcal["log"].clear()
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t1", "ops": [{"op": "del", "id": "ama1b2c3", "ref": "d"}]})
        check("a delete without an etag is refused (428) and never reaches Google", d["results"][0]["status"] == 428
              and not any(x[0] == "DELETE" for x in gcal["log"]) and gcal["events"]["ama1b2c3"].get("status") != "cancelled", (d, gcal["log"]))
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "t1", "ops": [{"op": "del", "id": "ama1b2c3", "etag": gcal["events"]["ama1b2c3"]["etag"], "ref": "d"}]})
        check("a delete with the current etag lands", d["results"][0]["status"] == 200 and gcal["events"]["ama1b2c3"]["status"] == "cancelled", d)
        s, d = c.post("/agenda/gcal", {"ch": CH3, "tok": "stale", "min": "2026-12-01", "ops": []})
        check("a gone sync token (410) starts the remote snapshot over", s == 200 and d["reset"] is True and d["tok"].startswith("t"), (s, d))
        s, d = c.post("/agenda/gcal", {"ch": CH3, "ops": [{"op": "put", "id": "amb2c3d4", "ref": "n", "body": body}] * 41})
        check("at most 40 ops a call", len(d["results"]) == 40, len(d.get("results", [])))
        gcal["fail"] = 1
        s, d = c.post("/agenda/gcal", {"ch": CH3, "ops": [{"op": "put", "id": "amc3d4e5", "ref": "f", "body": body}]})
        check("a Google error is reported as that op's status, not hidden", s == 200 and d["results"][0]["status"] == 500, (s, d))
        try:
            s, d = c.post("/agenda/gcal", {"ch": CH3, "ops": "x" * 1000000})
        except OSError:
            s, d = 413, {}   # the server closes the connection on a body that is too big
        c.c.close()
        check("a body over 512 KB is refused", s in (400, 413), (s, d))

        # disconnect, and a grant Google took back
        s, d = c.post("/agenda/disconnect", {"ch": CH})
        check("disconnect", s == 200 and hits["revoke"] == 1, (s, d, hits))
        s, d = c.post("/agenda/events", {"ch": CH})
        check("events after disconnecting", s == 401, (s, d))
        check("the token file forgot it", "rt1" not in pathlib.Path(state).read_text())
        s, d = c.post("/agenda/connect", {"ch": CH})
        nonce = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query)["state"][0]
        c.get("/agenda/callback?code=good&state=" + nonce)
        stub_state["grant"] = "revoked"
        s, d = c.post("/agenda/events", {"ch": CH})
        check("a grant revoked at Google forgets the token", s == 401 and "rt1" not in pathlib.Path(state).read_text(), (s, d))

        # the backstop: a token unused for the idle limit is revoked and dropped (a deleted account's web page also
        # calls /agenda/disconnect first; both leave no token)
        proc.terminate()
        proc.wait()
        stub_state["grant"] = "good"
        env["AIMON_AGENDA_IDLE_S"] = "3"
        env["AIMON_AGENDA_PRUNE_S"] = "1"
        proc, c = start()
        s, d = c.post("/agenda/connect", {"ch": CH2})
        nonce = urllib.parse.parse_qs(urllib.parse.urlparse(d["url"]).query)["state"][0]
        c.get("/agenda/callback?code=good&state=" + nonce)
        s, d = c.post("/agenda/state", {"ch": CH2})
        check("a fresh token is kept", d.get("connected") is True, d)
        revoked = hits["revoke"]
        time.sleep(1.5)
        c.post("/agenda/events", {"ch": CH2})   # a read counts as use
        time.sleep(1.8)
        s, d = c.post("/agenda/state", {"ch": CH2})
        check("a token in use survives the idle limit", d.get("connected") is True, d)
        time.sleep(4.5)
        s, d = c.post("/agenda/state", {"ch": CH2})
        check("an idle token is dropped", d.get("connected") is False and hits["revoke"] == revoked + 2, (d, hits))   # and the write grant of the gcal checks, idle too
        check("and gone from the file", "rt1" not in pathlib.Path(state).read_text())
        s, d = c.post("/agenda/state", {"ch": CH3})
        check("an idle write grant forgets its write flag too", d.get("connected") is False and d.get("write") is False
              and json.loads(pathlib.Path(state + ".rw").read_text()) == [], d)
    finally:
        proc.terminate()
        stub.shutdown()
    print("%s" % ("ALL OK" if not fails else "%d FAILED" % fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
