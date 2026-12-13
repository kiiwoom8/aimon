#!/usr/bin/env python3
"""Aimon agenda: the 날씨 기분 (weather) module's server side (docs/SERVER.md "Modules").

It runs beside web/relay.py on the web page's VM, behind Caddy (/agenda/*), and uses the same bearer: the account's relay
channel (64 hex, given only to a signed-in device and a web session by server/Code.js). It knows no account and logs no
channel. Python 3 standard library only.

    POST /agenda/weather     {ch, city}          -> {ok, now, name, temp, kind, mood, text}   from Open-Meteo, cached 1 h
    GET  /agenda/ping                            -> {ok: true}

`weather` finds the city with Open-Meteo's geocoder (cached), reads the current weather (cached 1 h per city) and answers a
Korean line (`text`, "맑음 12°"), `kind` (clear, cloud, fog, rain, snow, storm) and `mood` ("rain" = she rests and grooms more,
"clear" = daytime and clear: she plays more, "" = no effect). The city typed on the web page is sent to Open-Meteo.

Google Calendar is not read here any more (2026-12-14: its sensitive scope needs a domain of ours that Google verifies, and
this host is a sslip.io name): this program holds no Google token and reads no Google client.
"""
import hashlib
import json
import os
import re
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
PORT = 8788
GEO_API = os.environ.get("AIMON_AGENDA_GEO", "https://geocoding-api.open-meteo.com/v1/search")
FORECAST_API = os.environ.get("AIMON_AGENDA_FORECAST", "https://api.open-meteo.com/v1/forecast")

MAX_BODY = 2048
WEATHER_TTL = 3600.0        # seconds a city's weather is reused (Open-Meteo updates every 15 minutes at best)
GEO_MAX = 500               # cities kept (geocoding results never change much)
WEATHER_MAX = 500
NEW_CITIES_PER_HOUR = 300   # distinct uncached cities per hour, whole service: Open-Meteo's free tier is generous, not unlimited
CALLS_PER_MIN = 40          # per channel
CH_RE = re.compile(r"^[0-9a-f]{64}$")

lock = threading.RLock()
geo_cache = {}              # normalised city -> (lat, lon, name)
weather_cache = {}          # normalised city -> (monotonic, answer)
new_cities = []             # monotonic times of uncached lookups
calls = {}                  # sha256(ch) -> [monotonic times]


class Bad(Exception):
    def __init__(self, status, text):
        Exception.__init__(self, text)
        self.status = status
        self.text = text


# ------------------------------------------------------------------ languages (docs/I18N.md)
# Korean is the source text. A client names its language in the body (`l`: ko, en, ja); an error keeps its kind prefix
# ("unavailable: ...") and only the words after it change.
TEXTS = {
    "외부 서비스에 연결할 수 없어요": ("Could not reach the outside service", "外部サービスに接続できません"),
    "잠시 뒤에 다시 해 주세요": ("Please try again in a moment", "しばらくしてからもう一度お試しください"),
    "날씨를 가져오지 못했어요": ("Could not get the weather", "天気を取得できませんでした"),
    "도시를 찾지 못했어요": ("City not found", "都市が見つかりませんでした"),
    "도시 이름은 1~40자로 써 주세요": ("City names are 1 to 40 characters", "都市名は1〜40文字で入力してください"),
    "맑음": ("Clear", "晴れ"), "구름 많음": ("Mostly cloudy", "くもり時々晴れ"), "흐림": ("Cloudy", "くもり"),
    "안개": ("Fog", "霧"), "이슬비": ("Drizzle", "霧雨"), "비": ("Rain", "雨"), "눈": ("Snow", "雪"), "뇌우": ("Thunderstorm", "雷雨"),
}
LANGS = ("ko", "en", "ja")


def lang_of(v):
    """a language code from the body's `l` or an Accept-Language header: ko when nothing fits"""
    for part in str(v or "").split(","):
        c = part.strip().lower()[:2]
        if c in LANGS:
            return c
    return "ko"


def tr(text, lang):
    row = TEXTS.get(text)
    if not row or lang == "ko":
        return text
    return row[LANGS.index(lang) - 1]


def tr_err(text, lang):
    """"kind: 한국어" -> the same kind with the text in `lang`"""
    head, sep, rest = text.partition(": ")
    return head + sep + tr(rest, lang) if sep else text


def now_ms():
    return int(time.time() * 1000)


def chash(ch):
    return hashlib.sha256(ch.encode("ascii")).hexdigest()


def check_ch(body):
    ch = body.get("ch")
    if not isinstance(ch, str) or not CH_RE.match(ch):
        raise Bad(400, "invalid_argument: ch must be 64 hex digits")
    h = chash(ch)
    t = time.monotonic()
    with lock:
        lst = [x for x in calls.get(h, []) if t - x < 60]
        if len(lst) >= CALLS_PER_MIN:
            calls[h] = lst
            raise Bad(429, "rate: too many calls")
        lst.append(t)
        calls[h] = lst
        if len(calls) > 4000:
            for k in [k for k, v in calls.items() if not v or t - v[-1] > 60]:
                del calls[k]
    return h


# ------------------------------------------------------------------ HTTP out

def fetch(url, timeout=10):
    """-> (status, parsed JSON or None); never raises for an HTTP error status"""
    req = urllib.request.Request(url)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            raw, status = r.read(4 << 20), r.status
    except urllib.error.HTTPError as e:
        raw, status = e.read(1 << 16), e.code
    except (urllib.error.URLError, OSError, ValueError):
        raise Bad(503, "unavailable: 외부 서비스에 연결할 수 없어요")
    try:
        return status, json.loads(raw.decode("utf-8")) if raw else None
    except ValueError:
        return status, None


# ------------------------------------------------------------------ weather

# WMO weather code -> (kind, Korean words)
def classify(code):
    if code in (0, 1):
        return "clear", "맑음"
    if code == 2:
        return "cloud", "구름 많음"
    if code == 3:
        return "cloud", "흐림"
    if code in (45, 48):
        return "fog", "안개"
    if 51 <= code <= 57:
        return "rain", "이슬비"
    if 61 <= code <= 67 or 80 <= code <= 82:
        return "rain", "비"
    if 71 <= code <= 77 or code in (85, 86):
        return "snow", "눈"
    if 95 <= code <= 99:
        return "storm", "뇌우"
    return "cloud", "흐림"


def norm_city(city):
    return " ".join(str(city).split()).casefold()


def budget():
    t = time.monotonic()
    with lock:
        new_cities[:] = [x for x in new_cities if t - x < 3600]
        if len(new_cities) >= NEW_CITIES_PER_HOUR:
            raise Bad(429, "rate: 잠시 뒤에 다시 해 주세요")
        new_cities.append(t)


def geocode(city, key):
    with lock:
        g = geo_cache.get(key)
    if g:
        return g
    budget()
    q = {"name": city, "count": "1", "language": "ko", "format": "json"}
    status, d = fetch(GEO_API + "?" + urllib.parse.urlencode(q))
    if status != 200 or not isinstance(d, dict):
        raise Bad(503, "unavailable: 날씨를 가져오지 못했어요")
    res = d.get("results")
    if not isinstance(res, list) or not res or not isinstance(res[0], dict):
        raise Bad(404, "not_found: 도시를 찾지 못했어요")
    r = res[0]
    try:
        g = (float(r["latitude"]), float(r["longitude"]), str(r.get("name") or city)[:40])
    except (KeyError, TypeError, ValueError):
        raise Bad(404, "not_found: 도시를 찾지 못했어요")
    with lock:
        if len(geo_cache) >= GEO_MAX:
            geo_cache.clear()
        geo_cache[key] = g
    return g


def weather_out(out, lang):
    """the cached answer (the Korean words under `_w`) with its `text` in `lang`"""
    o = {k: v for k, v in out.items() if k != "_w"}
    o["now"] = now_ms()
    o["text"] = "%s %d°" % (tr(out["_w"], lang), out["temp"])
    return o


def do_weather(body):
    lang = lang_of(body.get("l"))
    check_ch(body)
    city = body.get("city")
    if not isinstance(city, str):
        raise Bad(400, "invalid_argument: city")
    city = " ".join(city.split())
    if not (1 <= len(city) <= 40) or any(ord(c) < 32 for c in city):
        raise Bad(400, "invalid_argument: 도시 이름은 1~40자로 써 주세요")
    key = norm_city(city)
    t = time.monotonic()
    with lock:
        c = weather_cache.get(key)
    if c and t - c[0] < WEATHER_TTL:
        return weather_out(c[1], lang)
    lat, lon, name = geocode(city, key)
    q = {"latitude": "%.4f" % lat, "longitude": "%.4f" % lon, "current": "temperature_2m,weather_code,is_day",
         "timezone": "auto"}
    status, d = fetch(FORECAST_API + "?" + urllib.parse.urlencode(q))
    cur = d.get("current") if isinstance(d, dict) else None
    try:
        code, temp, day = int(cur["weather_code"]), float(cur["temperature_2m"]), int(cur.get("is_day", 1))
    except (KeyError, TypeError, ValueError):
        raise Bad(503, "unavailable: 날씨를 가져오지 못했어요")
    if status != 200:
        raise Bad(503, "unavailable: 날씨를 가져오지 못했어요")
    kind, words = classify(code)
    mood = "rain" if kind in ("rain", "storm") else "clear" if kind == "clear" and day else ""
    t_round = int(round(temp))
    out = {"ok": True, "now": now_ms(), "name": name, "temp": t_round, "kind": kind, "mood": mood, "_w": words}
    with lock:
        if len(weather_cache) >= WEATHER_MAX:
            weather_cache.clear()
        weather_cache[key] = (t, out)
    return weather_out(out, lang)


ROUTES = {"/agenda/weather": do_weather}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "aimon-agenda"
    sys_version = ""
    timeout = 30

    def log_message(self, *a):   # no request line is logged
        pass

    def send(self, status, data, ctype="text/plain; charset=utf-8"):
        raw = data.encode("utf-8") if isinstance(data, str) else data
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(raw)

    def reply(self, status, obj):
        self.send(status, json.dumps(obj, separators=(",", ":"), ensure_ascii=False))

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Access-Control-Max-Age", "86400")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        path = self.path.partition("?")[0]
        lang = lang_of(self.headers.get("Accept-Language"))
        try:
            if path == "/agenda/ping":
                self.reply(200, {"ok": True})
            else:
                raise Bad(404, "not_found: no such path")
        except Bad as e:
            self.reply(e.status, {"ok": False, "error": tr_err(e.text, lang)})
        except Exception as e:
            print("agenda: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})

    def do_POST(self):
        path = self.path.split("?", 1)[0]
        lang = "ko"
        try:
            try:
                n = int(self.headers.get("Content-Length", "-1"))
            except ValueError:
                n = -1
            if n < 0 or n > MAX_BODY:
                self.close_connection = True
                raise Bad(400, "invalid_argument: body too large or unsized")
            raw = self.rfile.read(n) if n else b""
            fn = ROUTES.get(path)
            if not fn:
                raise Bad(404, "not_found: no such path")
            try:
                body = json.loads(raw.decode("utf-8"))
            except (ValueError, UnicodeDecodeError):
                raise Bad(400, "invalid_argument: body is not JSON")
            if not isinstance(body, dict):
                raise Bad(400, "invalid_argument: body must be an object")
            lang = lang_of(body.get("l"))
            self.reply(200, fn(body))
        except Bad as e:
            self.reply(e.status, {"ok": False, "error": tr_err(e.text, lang)})
        except Exception as e:   # never takes the server down; the text carries no channel
            print("agenda: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    srv = ThreadingHTTPServer((HOST, port), Handler)
    srv.daemon_threads = True
    print("agenda: listening on %s:%d" % (HOST, srv.server_address[1]), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
