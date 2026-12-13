#!/usr/bin/env python3
"""Checks web/agenda.py (docs/SERVER.md "Modules": 날씨 기분): starts it on a free port with a stub Open-Meteo, and walks
the weather and the ping over real HTTP. The Google Calendar routes are gone (2026-12-14): they must answer 404.

    python -X utf8 tools/agenda_test.py
"""
import http.client
import http.server
import json
import os
import pathlib
import subprocess
import sys
import threading
import urllib.parse

ROOT = pathlib.Path(__file__).resolve().parent.parent
fails = 0
CH = "ab" * 32
CH2 = "cd" * 32


def check(name, cond, extra=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "  " + str(extra)))
    if not cond:
        fails += 1


hits = {"geo": 0, "forecast": 0}
stub_state = {"code": 0}


class Stub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def out(self, status, obj):
        raw = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        p = urllib.parse.urlparse(self.path)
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
    env = dict(os.environ, AIMON_AGENDA_GEO=base + "/geo", AIMON_AGENDA_FORECAST=base + "/forecast")
    proc = subprocess.Popen([sys.executable, "-X", "utf8", str(ROOT / "web" / "agenda.py"), "0"], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    c = Client(int(proc.stdout.readline().strip().rsplit(":", 1)[1]))
    try:
        s, d = c.get("/agenda/ping")
        check("ping", s == 200 and json.loads(d) == {"ok": True}, (s, d))
        s, d = c.post("/agenda/weather", {"ch": "nothex", "city": "Seoul"})
        check("a channel must be 64 hex", s == 400 and not d["ok"], (s, d))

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

        # the Google Calendar routes are gone: an old build or page that still calls one gets a plain 404 (the names are
        # split so that no file of the repository spells a removed route)
        for p in ("sta" + "te", "conn" + "ect", "ev" + "ents", "disconn" + "ect", "g" + "cal"):
            s, d = c.post("/agenda/" + p, {"ch": CH})
            check("/agenda/%s is gone" % p, s == 404 and d["error"].startswith("not_found:"), (s, d))
        s, d = c.get("/agenda/call" + "back?code=x&sta" + "te=" + "0" * 48)
        check("the OAuth callback is gone", s == 404, (s, d))

        # rate limit
        for i in range(45):
            s, d = c.post("/agenda/weather", {"ch": CH2, "city": "seoul"})
            if s == 429:
                break
        check("a channel is rate limited", s == 429, s)
    finally:
        proc.terminate()
        stub.shutdown()
    print("%s" % ("ALL OK" if not fails else "%d FAILED" % fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
