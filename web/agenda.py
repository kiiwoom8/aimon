#!/usr/bin/env python3
"""Aimon agenda: the 일정 알림 (Google Calendar) and 날씨 기분 (weather) modules' server side (docs/SERVER.md "Modules").

It runs beside web/relay.py on the web page's VM, behind Caddy (/agenda/*), and uses the same bearer: the account's relay
channel (64 hex, given only to a signed-in device and a web session by server/Code.js). It knows no account and logs no
channel; tokens are kept under the SHA-256 of the channel. Python 3 standard library only.

    POST /agenda/state       {ch}                -> {ok, configured, connected}
    POST /agenda/connect     {ch, hint?}         -> {ok, url}      Google's consent page for calendar.readonly only
    GET  /agenda/callback?code=&state=           -> a small HTML page; stores the refresh token (Google redirects here)
    POST /agenda/disconnect  {ch}                -> {ok}           revokes and forgets the token
    POST /agenda/events      {ch, ack?}          -> {ok, now, events: [{id, title, start, seen}]}   the next few
    POST /agenda/gcal        {ch, tok?, min, ops, get?} -> {ok, tok, reset, items, results}   the calendar of 달력 (see "gcal")
    POST /agenda/weather     {ch, city}          -> {ok, now, name, temp, kind, mood, text}   from Open-Meteo, cached 1 h
    GET  /agenda/ping                            -> {ok: true}

The calendar scope is asked only when the user turns the module on (`connect`, incremental consent): the sign-in itself
stays userinfo.email. `events` lists the signed-in account's primary calendar from now to 24 h ahead, timed events only
(no all-day, cancelled or declined ones), at most 5, and caches the answer for 2 minutes; `ack` marks one event (id@start)
as shown so the account's other devices do not show it again (kept in memory, the last 64 per channel). `weather` finds
the city with Open-Meteo's geocoder (cached), reads the current weather (cached 1 h per city) and answers a Korean line
(`text`, "맑음 12°"), `kind` (clear, cloud, fog, rain, snow, storm) and `mood` ("rain" = she rests and grooms more, "clear" =
daytime and clear: she plays more, "" = no effect). The city typed on the web page is sent to Open-Meteo.

gcal (2026-12-11, docs/SERVER.md "달력"): the sync of the calendar tab with Google Calendar. Speaks Google only; every rule (what to
send, who wins) is server/Cal.js, and web/api/cal-cycle.mjs on the API host runs the cycle. `connect {write: true}` asks for
calendar.events (read and write events) instead of calendar.readonly; `state` answers `write`. A call does `ops` in order, then lists
what changed: {op: 'put', id (the Google id), etag?, body, ref} is a PATCH with If-Match when an etag is given, else an insert with that
id (a 409, the id was ours before, fetches the event and PATCHes it with its own etag, which also revives a cancelled one); {op: 'del', id,
etag?, ref} deletes. Each answers {ref, kind, status, etag, updated} with Google's own status (412 = the etag is old: nothing was
written). The list uses `tok` (a sync token; a 410 starts over and answers reset: true) or, with none, everything from `min` on
(YYYY-MM-DD); `get` names events to fetch whatever the token says. At most 40 ops, 20 pages of 250 events.

Settings: /etc/aimon/google-oauth.json {"client_id", "client_secret", "redirect_uri"} (AIMON_AGENDA_CONF), made from a
Google Cloud OAuth client of type Web application; without it `connect` answers `unavailable:`. Tokens:
/var/lib/aimon-agenda/tokens.json (AIMON_AGENDA_STATE; mode 600, written by this program only).
"""
import hashlib
import html
import json
import os
import re
import secrets
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
PORT = 8788
CONF = os.environ.get("AIMON_AGENDA_CONF", "/etc/aimon/google-oauth.json")
STATE = os.environ.get("AIMON_AGENDA_STATE", "/var/lib/aimon-agenda/tokens.json")
OAUTH_AUTH = os.environ.get("AIMON_AGENDA_AUTH", "https://accounts.google.com/o/oauth2/v2/auth")
OAUTH_TOKEN = os.environ.get("AIMON_AGENDA_TOKEN", "https://oauth2.googleapis.com/token")
OAUTH_REVOKE = os.environ.get("AIMON_AGENDA_REVOKE", "https://oauth2.googleapis.com/revoke")
CAL_API = os.environ.get("AIMON_AGENDA_CAL", "https://www.googleapis.com/calendar/v3")
GEO_API = os.environ.get("AIMON_AGENDA_GEO", "https://geocoding-api.open-meteo.com/v1/search")
FORECAST_API = os.environ.get("AIMON_AGENDA_FORECAST", "https://api.open-meteo.com/v1/forecast")
SCOPE = "https://www.googleapis.com/auth/calendar.readonly"
SCOPE_W = "https://www.googleapis.com/auth/calendar.events"

MAX_BODY = 2048
BIG_BODY = {"/agenda/gcal": 512 * 1024}   # a push of up to 40 events
GCAL_OPS = 40
GCAL_PAGES = 20
GID_RE = re.compile(r"^[a-v0-9]{5,100}$")
GCAL_KEYS = ("summary", "description", "status", "start", "end", "recurrence", "colorId", "reminders", "extendedProperties")
EVENTS_TTL = 120.0          # seconds a channel's event list is reused
WEATHER_TTL = 3600.0        # seconds a city's weather is reused (Open-Meteo updates every 15 minutes at best)
GEO_MAX = 500               # cities kept (geocoding results never change much)
WEATHER_MAX = 500
NEW_CITIES_PER_HOUR = 300   # distinct uncached cities per hour, whole service: Open-Meteo's free tier is generous, not unlimited
CALLS_PER_MIN = 40          # per channel
SEEN_KEEP = 64
STATE_TTL = 600.0           # a consent link is good for 10 minutes
HORIZON_S = 24 * 3600
IDLE_S = float(os.environ.get("AIMON_AGENDA_IDLE_S", 30 * 86400))   # a token unused this long is revoked and dropped
PRUNE_S = float(os.environ.get("AIMON_AGENDA_PRUNE_S", 3600))       # how often that is checked (and once at start)
CH_RE = re.compile(r"^[0-9a-f]{64}$")

lock = threading.RLock()
tokens = {}                 # sha256(ch) -> refresh token
writers = set()             # sha256(ch) that granted calendar.events (kept in STATE + ".rw")
used = {}                   # sha256(ch) -> unix time of its last connect or events read (kept in STATE + ".used")
access = {}                 # sha256(ch) -> (access token, expires monotonic)
events_cache = {}           # sha256(ch) -> (monotonic, [events])
seen = {}                   # sha256(ch) -> [keys]
pending = {}                # state nonce -> (sha256(ch), expires monotonic)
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
# Korean is the source text. A client names its language in the body (`l`: ko, en, ja; the callback page uses the browser's
# Accept-Language); an error keeps its kind prefix ("unavailable: ...") and only the words after it change.
TEXTS = {
    "외부 서비스에 연결할 수 없어요": ("Could not reach the outside service", "外部サービスに接続できません"),
    "일정 알림은 아직 준비 중이에요": ("Agenda alerts are not ready yet", "予定の通知はまだ準備中です"),
    "잠시 뒤에 다시 해 주세요": ("Please try again in a moment", "しばらくしてからもう一度お試しください"),
    "구글 캘린더를 연결해 주세요": ("Please connect Google Calendar", "Googleカレンダーを接続してください"),
    "구글 캘린더 연결이 풀렸어요. 다시 연결해 주세요": ("The Google Calendar connection was lost. Please connect again", "Googleカレンダーの接続が切れました。もう一度接続してください"),
    "Google 캘린더를 읽지 못했어요": ("Could not read Google Calendar", "Googleカレンダーを読み込めませんでした"),
    "날씨를 가져오지 못했어요": ("Could not get the weather", "天気を取得できませんでした"),
    "도시를 찾지 못했어요": ("City not found", "都市が見つかりませんでした"),
    "도시 이름은 1~40자로 써 주세요": ("City names are 1 to 40 characters", "都市名は1〜40文字で入力してください"),
    "(제목 없음)": ("(no title)", "（タイトルなし）"),
    "맑음": ("Clear", "晴れ"), "구름 많음": ("Mostly cloudy", "くもり時々晴れ"), "흐림": ("Cloudy", "くもり"),
    "안개": ("Fog", "霧"), "이슬비": ("Drizzle", "霧雨"), "비": ("Rain", "雨"), "눈": ("Snow", "雪"), "뇌우": ("Thunderstorm", "雷雨"),
}
PAGES = {
    "링크가 만료됐어요": ("The link expired", "リンクの有効期限が切れました"),
    "아이몬 메뉴의 모듈 탭에서 다시 연결해 주세요.": ("Connect again from the Modules tab of Aimon menu.", "アイモンメニューのモジュールタブからもう一度接続してください。"),
    "연결하지 않았어요": ("Not connected", "接続しませんでした"),
    "일정 알림은 꺼진 채로 있어요. 아이몬 메뉴로 돌아가세요.": ("Agenda alerts stay off. Go back to Aimon menu.", "予定の通知はオフのままです。アイモンメニューに戻ってください。"),
    "준비 중이에요": ("Not ready yet", "準備中です"),
    "잠시 뒤에 다시 해 주세요.": ("Please try again in a moment.", "しばらくしてからもう一度お試しください。"),
    "연결하지 못했어요": ("Could not connect", "接続できませんでした"),
    "Google에 연결할 수 없어요. 잠시 뒤에 다시 해 주세요.": ("Could not reach Google. Please try again in a moment.", "Googleに接続できません。しばらくしてからもう一度お試しください。"),
    "Google이 허락을 주지 않았어요. 아이몬 메뉴에서 다시 해 주세요.": ("Google did not allow it. Please try again from Aimon menu.", "Googleが許可しませんでした。アイモンメニューからもう一度お試しください。"),
    "일정을 볼 수 있는 권한이 없어요": ("No permission to see events", "予定を見る権限がありません"),
    "캘린더 읽기 권한을 허용해야 해요.": ("Calendar read access must be allowed.", "カレンダーの読み取り権限を許可する必要があります。"),
    "연결했어요": ("Connected", "接続しました"),
    "이 창을 닫고 아이몬 메뉴로 돌아가세요.": ("Close this window and go back to Aimon menu.", "このウィンドウを閉じてアイモンメニューに戻ってください。"),
}
LANGS = ("ko", "en", "ja")


def lang_of(v):
    """a language code from the body's `l` or an Accept-Language header: ko when nothing fits"""
    for part in str(v or "").split(","):
        c = part.strip().lower()[:2]
        if c in LANGS:
            return c
    return "ko"


def tr(text, lang, table=TEXTS):
    row = table.get(text)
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


# ------------------------------------------------------------------ storage

def load_tokens():
    try:
        with open(STATE, "r", encoding="utf-8") as f:
            d = json.load(f)
        if isinstance(d, dict):
            tokens.update({k: v for k, v in d.items() if isinstance(k, str) and isinstance(v, str)})
    except (OSError, ValueError):
        pass


def writers_path():
    return STATE + ".rw"


def load_writers():
    try:
        with open(writers_path(), "r", encoding="utf-8") as f:
            d = json.load(f)
        if isinstance(d, list):
            writers.update(x for x in d if isinstance(x, str))
    except (OSError, ValueError):
        pass


def save_writers():
    tmp = writers_path() + ".tmp"
    try:
        os.makedirs(os.path.dirname(STATE) or ".", exist_ok=True)
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(sorted(writers), f)
        os.replace(tmp, writers_path())
    except OSError:
        pass


def used_path():
    return STATE + ".used"


def load_used():
    try:
        with open(used_path(), "r", encoding="utf-8") as f:
            d = json.load(f)
        if isinstance(d, dict):
            used.update({k: float(v) for k, v in d.items() if isinstance(k, str) and isinstance(v, (int, float))})
    except (OSError, ValueError):
        pass


def save_used():
    tmp = used_path() + ".tmp"
    try:
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump({k: v for k, v in used.items() if k in tokens}, f)
        os.replace(tmp, used_path())
    except OSError:
        pass


def prune_idle():
    """a refresh token nobody has used for IDLE_S (an account deleted, devices gone) is revoked at Google and forgotten"""
    now = time.time()
    with lock:
        for h in tokens:
            used.setdefault(h, now)   # a token from before this list: its clock starts now
        gone = [(h, tokens[h]) for h in list(tokens) if now - used.get(h, now) > IDLE_S]
        for h, _ in gone:
            writers.discard(h)
            tokens.pop(h, None)
            used.pop(h, None)
            access.pop(h, None)
            events_cache.pop(h, None)
            seen.pop(h, None)
        if gone:
            save_writers()
            save_tokens()
        for h in list(used):
            if h not in tokens:
                used.pop(h, None)
        save_used()
    for _, rt in gone:
        try:
            post_form(OAUTH_REVOKE, {"token": rt})
        except Bad:
            pass


def prune_loop():
    while True:
        try:
            prune_idle()
        except Exception as e:   # never ends the loop
            print("agenda: prune %s" % type(e).__name__, file=sys.stderr, flush=True)
        time.sleep(PRUNE_S)


def save_tokens():
    """atomic, mode 600: the refresh tokens are the only secret this program keeps"""
    d = os.path.dirname(STATE)
    if d:
        os.makedirs(d, exist_ok=True)
    tmp = STATE + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(tokens, f)
    os.replace(tmp, STATE)


def conf():
    try:
        with open(CONF, "r", encoding="utf-8") as f:
            c = json.load(f)
        if all(isinstance(c.get(k), str) and c[k] for k in ("client_id", "client_secret", "redirect_uri")):
            return c
    except (OSError, ValueError, AttributeError):
        pass
    return None


# ------------------------------------------------------------------ HTTP out

def fetch(url, data=None, headers=None, timeout=10, method=None):
    """-> (status, parsed JSON or None); never raises for an HTTP error status"""
    req = urllib.request.Request(url, data=data, headers=headers or {}, method=method)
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


def post_form(url, form):
    return fetch(url, urllib.parse.urlencode(form).encode("ascii"),
                 {"Content-Type": "application/x-www-form-urlencoded"})


# ------------------------------------------------------------------ calendar

def do_state(body):
    h = check_ch(body)
    with lock:
        return {"ok": True, "configured": conf() is not None, "connected": h in tokens, "write": h in tokens and h in writers}


def do_connect(body):
    h = check_ch(body)
    c = conf()
    if not c:
        raise Bad(503, "unavailable: 일정 알림은 아직 준비 중이에요")
    state = secrets.token_hex(24)
    t = time.monotonic()
    with lock:
        for k in [k for k, v in pending.items() if v[1] < t]:
            del pending[k]
        if len(pending) > 500:
            raise Bad(503, "busy: 잠시 뒤에 다시 해 주세요")
        pending[state] = (h, t + STATE_TTL, body.get("write") is True)
    q = {"client_id": c["client_id"], "redirect_uri": c["redirect_uri"], "response_type": "code", "scope": SCOPE_W if body.get("write") is True else SCOPE,
         "access_type": "offline", "prompt": "consent", "include_granted_scopes": "true", "state": state}
    hint = body.get("hint")
    if isinstance(hint, str) and re.match(r"^[^\s@]{1,64}@[^\s@]{1,128}$", hint):
        q["login_hint"] = hint
    return {"ok": True, "url": OAUTH_AUTH + "?" + urllib.parse.urlencode(q)}


def page(title, text, good, lang="ko"):
    title, text = tr(title, lang, PAGES), tr(text, lang, PAGES)
    return ("<!doctype html><html lang=%s><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            "<title>%s</title><body style=\"font:16px system-ui,'Malgun Gothic',sans-serif;max-width:26em;margin:15vh auto;"
            "padding:0 1.2em;color:#101216\"><h2 style='color:%s'>%s</h2><p>%s</p>"
            % (lang, html.escape(title), "#0b8f80" if good else "#c2410c", html.escape(title), html.escape(text)))


def do_callback(query, lang="ko"):
    """Google's redirect: -> (status, html)"""
    q = urllib.parse.parse_qs(query)
    state, code, err = (q.get(k, [""])[0] for k in ("state", "code", "error"))
    t = time.monotonic()
    with lock:
        ent = pending.pop(state, None)
    if not ent or ent[1] < t:
        return 400, page("링크가 만료됐어요", "아이몬 메뉴의 모듈 탭에서 다시 연결해 주세요.", False, lang)
    if err or not code:
        return 200, page("연결하지 않았어요", "일정 알림은 꺼진 채로 있어요. 아이몬 메뉴로 돌아가세요.", False, lang)
    c = conf()
    if not c:
        return 503, page("준비 중이에요", "잠시 뒤에 다시 해 주세요.", False, lang)
    try:
        status, d = post_form(OAUTH_TOKEN, {"code": code, "client_id": c["client_id"], "client_secret": c["client_secret"],
                                            "redirect_uri": c["redirect_uri"], "grant_type": "authorization_code"})
    except Bad:
        return 503, page("연결하지 못했어요", "Google에 연결할 수 없어요. 잠시 뒤에 다시 해 주세요.", False, lang)
    rt = d.get("refresh_token") if isinstance(d, dict) else None
    if status != 200 or not isinstance(rt, str) or not rt:
        return 400, page("연결하지 못했어요", "Google이 허락을 주지 않았어요. 아이몬 메뉴에서 다시 해 주세요.", False, lang)
    granted = str(d.get("scope", "")).split()
    if SCOPE not in granted and SCOPE_W not in granted:
        return 400, page("일정을 볼 수 있는 권한이 없어요", "캘린더 읽기 권한을 허용해야 해요.", False, lang)
    if len(ent) > 2 and ent[2] and SCOPE_W not in granted:
        return 400, page("일정을 볼 수 있는 권한이 없어요", "캘린더 읽기 권한을 허용해야 해요.", False, lang)
    with lock:
        if SCOPE_W in granted:
            writers.add(ent[0])
        else:
            writers.discard(ent[0])
        save_writers()
        tokens[ent[0]] = rt
        used[ent[0]] = time.time()
        access.pop(ent[0], None)
        events_cache.pop(ent[0], None)
        save_tokens()
    return 200, page("연결했어요", "이 창을 닫고 아이몬 메뉴로 돌아가세요.", True, lang)


def access_token(h):
    """a live access token for the channel, or Bad(auth) when it is not connected (or Google took the grant back)"""
    t = time.monotonic()
    with lock:
        rt = tokens.get(h)
        a = access.get(h)
    if not rt:
        raise Bad(401, "not_connected: 구글 캘린더를 연결해 주세요")
    if a and a[1] > t + 30:
        return a[0]
    c = conf()
    if not c:
        raise Bad(503, "unavailable: 일정 알림은 아직 준비 중이에요")
    status, d = post_form(OAUTH_TOKEN, {"refresh_token": rt, "client_id": c["client_id"],
                                        "client_secret": c["client_secret"], "grant_type": "refresh_token"})
    if status == 400 and isinstance(d, dict) and d.get("error") == "invalid_grant":
        with lock:   # revoked in the user's Google account: forget it
            tokens.pop(h, None)
            access.pop(h, None)
            if h in writers:
                writers.discard(h)
                save_writers()
            save_tokens()
        raise Bad(401, "not_connected: 구글 캘린더 연결이 풀렸어요. 다시 연결해 주세요")
    tok = d.get("access_token") if isinstance(d, dict) else None
    if status != 200 or not isinstance(tok, str):
        raise Bad(503, "unavailable: Google 캘린더를 읽지 못했어요")
    try:
        life = float(d.get("expires_in", 3000))
    except (TypeError, ValueError):
        life = 3000.0
    with lock:
        access[h] = (tok, t + life)
    return tok


def parse_start(ev):
    """ms of a timed event's start, or None (all-day, cancelled, declined, unreadable)"""
    if not isinstance(ev, dict) or ev.get("status") == "cancelled":
        return None
    st = ev.get("start")
    s = st.get("dateTime") if isinstance(st, dict) else None
    if not isinstance(s, str):
        return None
    m = re.match(r"^(\d{4})-(\d\d)-(\d\d)T(\d\d):(\d\d):(\d\d)(?:\.\d+)?(Z|[+-]\d\d:\d\d)$", s)
    if not m:
        return None
    y, mo, d, hh, mi, ss = (int(x) for x in m.groups()[:6])
    off = 0
    if m.group(7) != "Z":
        sign = 1 if m.group(7)[0] == "+" else -1
        off = sign * (int(m.group(7)[1:3]) * 60 + int(m.group(7)[4:6]))
    import calendar
    secs = calendar.timegm((y, mo, d, hh, mi, ss)) - off * 60
    for a in ev.get("attendees") or []:
        if isinstance(a, dict) and a.get("self") and a.get("responseStatus") == "declined":
            return None
    return secs * 1000


def read_events(h):
    tok = access_token(h)
    t0 = time.time()
    q = {"timeMin": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0 - 60)),
         "timeMax": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0 + HORIZON_S)),
         "singleEvents": "true", "orderBy": "startTime", "maxResults": "10",
         "fields": "items(id,summary,status,start,attendees(self,responseStatus))"}
    status, d = fetch(CAL_API + "/calendars/primary/events?" + urllib.parse.urlencode(q),
                      headers={"Authorization": "Bearer " + tok})
    if status in (401, 403):
        with lock:
            access.pop(h, None)
        raise Bad(401, "not_connected: 구글 캘린더 연결이 풀렸어요. 다시 연결해 주세요")
    if status != 200 or not isinstance(d, dict):
        raise Bad(503, "unavailable: Google 캘린더를 읽지 못했어요")
    out = []
    for ev in d.get("items") or []:
        start = parse_start(ev)
        if start is None or start < (t0 - 60) * 1000:
            continue
        title = " ".join(str(ev.get("summary") or "").split())[:80] or "(제목 없음)"
        out.append({"id": str(ev.get("id") or "")[:80], "title": title, "start": start})
    return sorted(out, key=lambda e: e["start"])[:5]


def do_events(body):
    lang = lang_of(body.get("l"))
    h = check_ch(body)
    ack = body.get("ack")
    t = time.monotonic()
    with lock:
        if h in tokens:
            used[h] = time.time()
        if isinstance(ack, str) and 0 < len(ack) <= 120:
            lst = seen.setdefault(h, [])
            if ack not in lst:
                lst.append(ack)
                del lst[:-SEEN_KEEP]
        c = events_cache.get(h)
    if c is None or t - c[0] > EVENTS_TTL:
        evs = read_events(h)
        with lock:
            events_cache[h] = (t, evs)
            if len(events_cache) > 2000:
                for k in [k for k, v in events_cache.items() if t - v[0] > EVENTS_TTL]:
                    del events_cache[k]
    else:
        evs = c[1]
    with lock:
        lst = list(seen.get(h, []))
    return {"ok": True, "now": now_ms(), "events": [
        {"id": e["id"], "title": tr(e["title"], lang), "start": e["start"], "seen": ("%s@%d" % (e["id"], e["start"])) in lst}
        for e in evs]}


def do_disconnect(body):
    h = check_ch(body)
    with lock:
        rt = tokens.pop(h, None)
        if h in writers:
            writers.discard(h)
            save_writers()
        used.pop(h, None)
        access.pop(h, None)
        events_cache.pop(h, None)
        seen.pop(h, None)
        if rt is not None:
            save_tokens()
    if rt:
        try:
            post_form(OAUTH_REVOKE, {"token": rt})
        except Bad:
            pass   # forgotten here either way
    return {"ok": True}


# ------------------------------------------------------------------ gcal (the calendar tab)

GFIELDS = ("id,status,etag,updated,summary,description,start,end,recurrence,recurringEventId,originalStartTime,colorId,reminders")


def gcal_headers(tok, extra=None):
    h = {"Authorization": "Bearer " + tok, "Content-Type": "application/json"}
    h.update(extra or {})
    return h


def gcal_lapsed(status, d, h):
    """401, or a 403 about the grant itself (the scope was taken back): the user connects again"""
    reason = ""
    try:
        reason = d["error"]["errors"][0]["reason"]
    except (KeyError, IndexError, TypeError):
        pass
    if status == 401 or (status == 403 and reason in ("insufficientPermissions", "authError")):
        with lock:
            access.pop(h, None)
        raise Bad(401, "not_connected: 구글 캘린더 연결이 풀렸어요. 다시 연결해 주세요")


def gcal_result(op, status, d):
    out = {"ref": op.get("ref"), "kind": op["op"], "status": status}
    if isinstance(d, dict):
        if isinstance(d.get("etag"), str):
            out["etag"] = d["etag"]
        if isinstance(d.get("updated"), str):
            out["updated"] = d["updated"]
    return out


def gcal_op(tok, h, op):
    base = CAL_API + "/calendars/primary/events"
    gid = op["id"]
    url = base + "/" + urllib.parse.quote(gid, safe="")
    etag = op.get("etag") if isinstance(op.get("etag"), str) and 0 < len(op["etag"]) <= 120 else ""
    if op["op"] == "del":
        if not etag:   # never a blind delete: the caller fetches the etag first
            return gcal_result(op, 428, None)
        status, d = fetch(url, headers=gcal_headers(tok, {"If-Match": etag}), method="DELETE")
        gcal_lapsed(status, d, h)
        return gcal_result(op, status, d)
    body = {k: v for k, v in (op.get("body") or {}).items() if k in GCAL_KEYS}
    raw = json.dumps(body, separators=(",", ":")).encode("utf-8")
    if etag:
        status, d = fetch(url, raw, gcal_headers(tok, {"If-Match": etag}), method="PATCH")
        gcal_lapsed(status, d, h)
        return gcal_result(op, status, d)
    ins = dict(body, id=gid)
    status, d = fetch(base, json.dumps(ins, separators=(",", ":")).encode("utf-8"), gcal_headers(tok), method="POST")
    gcal_lapsed(status, d, h)
    out = gcal_result(op, status, d)
    if status == 409:   # the id is taken: ours from an earlier try whose answer was lost, or a cancelled one; hand back what is there, the calendar decides (the newer edit wins)
        s2, cur = fetch(url + "?fields=" + urllib.parse.quote(GFIELDS), headers=gcal_headers(tok), method="GET")
        gcal_lapsed(s2, cur, h)
        if s2 == 200 and isinstance(cur, dict) and isinstance(cur.get("etag"), str):
            out["cur"] = cur
    return out


def gcal_list(tok, h, sync_token, min_day):
    """-> (items, next sync token or "", reset)"""
    reset = False
    while True:
        items, page_token, nxt = [], "", ""
        for _ in range(GCAL_PAGES):
            q = {"maxResults": "250", "showDeleted": "false" if not sync_token else "true", "singleEvents": "false", "fields": "nextPageToken,nextSyncToken,items(%s)" % GFIELDS}
            if sync_token:
                q["syncToken"] = sync_token
            elif re.match(r"^\d{4}-\d\d-\d\d$", min_day or ""):
                q["timeMin"] = min_day + "T00:00:00Z"
            if page_token:
                q["pageToken"] = page_token
            status, d = fetch(CAL_API + "/calendars/primary/events?" + urllib.parse.urlencode(q), headers=gcal_headers(tok), timeout=30)
            gcal_lapsed(status, d, h)
            if status == 410 and sync_token:   # the token is gone: only the remote snapshot starts over
                sync_token, reset = "", True
                break
            if status != 200 or not isinstance(d, dict):
                raise Bad(503, "unavailable: Google 캘린더를 읽지 못했어요")
            items.extend(x for x in (d.get("items") or []) if isinstance(x, dict))
            page_token = d.get("nextPageToken") or ""
            if not page_token:
                nxt = d.get("nextSyncToken") if isinstance(d.get("nextSyncToken"), str) else ""
                return items, nxt, reset
        else:
            raise Bad(503, "unavailable: Google 캘린더를 읽지 못했어요")


def do_gcal(body):
    h = check_ch(body)
    with lock:
        ok = h in tokens and h in writers
        if ok:
            used[h] = time.time()
    if not ok:
        raise Bad(401, "not_connected: 구글 캘린더를 연결해 주세요")
    ops = body.get("ops")
    ops = ops if isinstance(ops, list) else []
    clean = []
    for o in ops[:GCAL_OPS]:
        if isinstance(o, dict) and o.get("op") in ("put", "del") and isinstance(o.get("id"), str) and GID_RE.match(o["id"]):
            clean.append(o)
    get = [g for g in (body.get("get") if isinstance(body.get("get"), list) else [])[:GCAL_OPS] if isinstance(g, str) and GID_RE.match(g)]
    tok = access_token(h)
    results = [gcal_op(tok, h, o) for o in clean]
    sync_token = body.get("tok") if isinstance(body.get("tok"), str) and len(body["tok"]) <= 2000 else ""
    items, nxt, reset = gcal_list(tok, h, sync_token, body.get("min"))
    have = {x.get("id") for x in items}
    missing = []
    for g in get:
        if g in have:
            continue
        status, d = fetch(CAL_API + "/calendars/primary/events/" + urllib.parse.quote(g, safe="") + "?fields=" + urllib.parse.quote(GFIELDS),
                          headers=gcal_headers(tok))
        gcal_lapsed(status, d, h)
        if status == 200 and isinstance(d, dict):
            items.append(d)
        elif status in (404, 410):
            missing.append(g)   # the one answer that lets the calendar forget a tombstone
    return {"ok": True, "now": now_ms(), "tok": nxt, "reset": reset, "items": items, "results": results, "missing": missing}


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


ROUTES = {"/agenda/state": do_state, "/agenda/connect": do_connect, "/agenda/disconnect": do_disconnect,
          "/agenda/events": do_events, "/agenda/weather": do_weather, "/agenda/gcal": do_gcal}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "aimon-agenda"
    sys_version = ""
    timeout = 30

    def log_message(self, *a):   # no request line is logged: the callback's query holds a one-time code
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
        path, _, query = self.path.partition("?")
        lang = lang_of(self.headers.get("Accept-Language"))
        try:
            if path == "/agenda/ping":
                self.reply(200, {"ok": True})
            elif path == "/agenda/callback":
                status, doc = do_callback(query, lang)
                self.send(status, doc, "text/html; charset=utf-8")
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
            if n < 0 or n > BIG_BODY.get(path, MAX_BODY):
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
        except Exception as e:   # never takes the server down; the text carries no channel or token
            print("agenda: internal %s" % type(e).__name__, file=sys.stderr, flush=True)
            self.reply(500, {"ok": False, "error": "internal: error"})


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    load_tokens()
    load_used()
    load_writers()
    threading.Thread(target=prune_loop, daemon=True).start()
    srv = ThreadingHTTPServer((HOST, port), Handler)
    srv.daemon_threads = True
    print("agenda: listening on %s:%d" % (HOST, srv.server_address[1]), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
