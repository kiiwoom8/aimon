#!/usr/bin/env python3
"""Builds the Aimon web page for its own host (docs/SERVER.md "The web page"): server/web.html with the Apps Script
template parts filled in (the sign-in address, server/community.html, server/social.html, server/notes.html, server/alarms.html), the page's address of the API
(window.AIMON_API, so the page posts {fn: 'web'} instead of google.script.run), a title, the viewport, the icons and the
web app manifest; plus everything in web/static/. Standard library only, except the pet pictures (Pillow, optional).

Speed (docs/SERVER.md "The web page"): the page's two font stylesheets (Pretendard from jsDelivr, the Material Symbols
icons from Google Fonts) are fetched here and inlined, their font files served by this host as /fonts/<hash>.woff2, so
the page asks no other server before it draws; each pet's sit pose and reference are fitted (the page's fitPet: cropped
to the drawing, a square with 12 % air) into 256 px WebP files /p/<hash>.webp, listed in window.AIMON_PICS; the empty-state pictures and the welcome hero (assets/ui/*.png) become WebP /p/<hash>.webp, listed in window.AIMON_ART. Names carry
the content's hash, so the Caddyfile lets browsers keep them a year. Downloads are kept in build/web-cache. A font that
cannot be fetched leaves its stylesheet link as it was; without Pillow the page takes the pictures from GitHub as before.

    python tools/build_web.py [out_dir]        (default build/web)
"""
import hashlib
import io
import html
import json
import os
import pathlib
import re
import shutil
import sys
import urllib.parse
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent


def const(code: str, name: str, empty: bool = False) -> str:
    m = re.search(r"\b%s:\s*'([^']%s)'" % (name, "*" if empty else "+"), code)
    if not m:
        sys.exit("server/Code.js: no %s" % name)
    return m.group(1)


def sign_in_page(code: str, api: str, out: pathlib.Path) -> str:
    """web/login.html -> <out>/login.html with the API address and the Google client id (A.GOOGLE_CLIENT_ID; empty = the
    page says sign-in is not ready). Returns the address the clients open to sign in, as server/Code.js loginUrl_ does:
    this page once the client id is set, else the Apps Script page (A.LOGIN_URL)."""
    client = const(code, "GOOGLE_CLIENT_ID", empty=True)
    page = (ROOT / "web" / "login.html").read_text(encoding="utf-8")
    icon = re.search(r"g: '(data:image/png;base64,[A-Za-z0-9+/=]+)'", (ROOT / "server" / "gicons.html").read_text(encoding="utf-8"))
    if not icon:
        sys.exit("server/gicons.html: no G picture")
    page = with_scales(page, "web/login.html")
    for key, value in (('"__AIMON_API__"', api), ('"__GOOGLE_CLIENT_ID__"', client), ('"__GICON_G__"', icon.group(1))):
        if page.count(key) != 1:
            sys.exit("web/login.html: expected one %s" % key)
        page = page.replace(key, _js(value))
    (out / "login.html").write_text(page, encoding="utf-8", newline="\n")
    return const(code, "WEB_PAGE") + "login.html" if client else const(code, "LOGIN_URL")


SCALES_MARK = "/*@aimon-scales*/"
SCALES_RE = r"/\* aimon-scales:begin \*/\n(.*?)\n[ \t]*/\* aimon-scales:end \*/"


def scales() -> str:
    """The Aimon UI 2 scales (space, radius, type, elevation, motion): one block in server/web.html between
    `aimon-scales:begin` and `:end`, copied here into every standalone page at `/*@aimon-scales*/` (docs/DESIGN.md).
    The Apps Script page cannot include a file, so web.html holds the block itself."""
    m = re.search(SCALES_RE, (ROOT / "server" / "web.html").read_text(encoding="utf-8"), re.S)
    if not m:
        sys.exit("server/web.html: no aimon-scales block")
    return "\n".join(l.strip() for l in m.group(1).splitlines())


ROLE_NAMES = "bg surface surface-2 surface-3 ink ink-2 ink-3 line line-strong acc acc-ink acc-soft ok warn bad gold".split()


def roles(mode: str) -> dict:
    """The colour roles of web.html's `aimon-colors:<mode>` block (written by tools/design_tokens.py): {name: value}"""
    m = re.search(r"/\* aimon-colors:%s:begin \*/\n(.*?)[ \t]*/\* aimon-colors:%s:end \*/" % (mode, mode),
                  (ROOT / "server" / "web.html").read_text(encoding="utf-8"), re.S)
    if not m:
        sys.exit("server/web.html: no aimon-colors:%s block" % mode)
    found = dict(re.findall(r"--([\w-]+):([^;]+);", m.group(1)))
    missing = [r for r in ROLE_NAMES if r not in found]
    if missing:
        sys.exit("server/web.html: aimon-colors:%s lacks %s" % (mode, " ".join(missing)))
    return {r: found[r] for r in ROLE_NAMES}


def with_scales(text: str, name: str) -> str:
    """The standalone pages take the scales (`/*@aimon-scales*/`) and the colour roles (`/*@aimon-roles*/` in :root,
    `/*@aimon-roles-dark*/` in the dark rule, `@BG_LIGHT@` / `@BG_DARK@` for a theme-color meta) from web.html, so one
    set of values (tools/design_tokens.py) moves every page."""
    marks = (SCALES_MARK, "/*@aimon-roles*/", "/*@aimon-roles-dark*/")
    for mark in marks:
        if text.count(mark) != 1:
            sys.exit("%s: expected one %s" % (name, mark))
    light, dark = roles("light"), roles("dark")
    decl = lambda r: "".join("--%s:%s;" % (k, v) for k, v in r.items())
    text = text.replace(SCALES_MARK, "\n" + scales() + "\n").replace("/*@aimon-roles*/", decl(light)).replace("/*@aimon-roles-dark*/", decl(dark))
    return text.replace("@BG_LIGHT@", light["bg"]).replace("@BG_DARK@", dark["bg"])


def check_studio() -> None:
    """studio/studio.html is read from GitHub by z, not built: its copy of the scales must be this block"""
    m = re.search(SCALES_RE, (ROOT / "studio" / "studio.html").read_text(encoding="utf-8"), re.S)
    if not m or "\n".join(l.strip() for l in m.group(1).splitlines()) != scales():
        sys.exit("studio/studio.html: its aimon-scales block differs from server/web.html (copy it over)")


def contact() -> str:
    """The privacy page's contact: the owner's account address (the admin config, never in git): AIMON_CONTACT, else
    the first address of ~/.config/aimon/admins (the file deploy_server.sh reads)."""
    mail = os.environ.get("AIMON_CONTACT", "").strip()
    if not mail:
        f = pathlib.Path.home() / ".config" / "aimon" / "admins"
        if f.is_file():
            for line in f.read_text(encoding="utf-8").splitlines():
                if line.strip():
                    mail = line.strip()
                    break
    if not re.fullmatch(r"[^@\s<>&\"']+@[^@\s<>&\"']+", mail):
        return "아이몬 관리자 (이메일을 아직 정하지 않았어요)"
    return mail.lower()


CACHE = ROOT / "build" / "web-cache"
# Google Fonts answers WOFF2 (and the icon subset) to a current browser only
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0 Safari/537.36"


def fetch(url: str) -> bytes:
    """url's bytes, from build/web-cache when fetched before (the font addresses carry their version)"""
    f = CACHE / hashlib.sha256(url.encode("utf-8")).hexdigest()
    if f.is_file():
        return f.read_bytes()
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=30) as r:
        data = r.read()
    CACHE.mkdir(parents=True, exist_ok=True)
    tmp = f.with_suffix(".tmp")
    tmp.write_bytes(data)
    tmp.replace(f)
    return data


def hashed(out: pathlib.Path, folder: str, data: bytes, ext: str) -> str:
    name = hashlib.sha256(data).hexdigest()[:20] + ext
    (out / folder).mkdir(parents=True, exist_ok=True)
    (out / folder / name).write_bytes(data)
    return "/%s/%s" % (folder, name)


UI_ART = {"empty-notes": (426, 320), "empty-alarms": (426, 320), "empty-calendar": (426, 320), "empty-community": (426, 320),
          "empty-parcels": (426, 320), "empty-offline": (426, 320), "welcome-hero": (640, 480)}


def ui_art(out: pathlib.Path) -> dict:
    """{"empty-notes": "/p/<hash>.webp", ...}: the empty-state pictures and the welcome hero in assets/ui/<name>.png (4:3,
    from ChatGPT or Gemini, never edited here), scaled to 2x of what the page shows (213x160, the hero 320x240) as WebP with
    their alpha. A picture that is not there yet (or no Pillow) is left out and the page draws the empty state without art."""
    found = {n: ROOT / "assets" / "ui" / (n + ".png") for n in UI_ART}
    found = {n: f for n, f in found.items() if f.is_file()}
    if not found:
        return {}
    try:
        from PIL import Image
    except ImportError:
        print("build_web: no Pillow, the empty states have no pictures", file=sys.stderr)
        return {}
    art = {}
    for name, f in sorted(found.items()):
        im = Image.open(f).convert("RGBA").resize(UI_ART[name], Image.LANCZOS)
        buf = io.BytesIO()
        im.save(buf, "WEBP", quality=90, method=6)
        art[name] = hashed(out, "p", buf.getvalue(), ".webp")
    return art


def own_fonts(page: str, out: pathlib.Path) -> str:
    """the page's external font stylesheets inlined, their fonts on this host; the icon font preloaded"""
    links = re.findall(r'<link rel="stylesheet" href="(https://[^"]+)">\n', page)
    if not links:
        return page
    try:
        styles, preload = [], []
        for href in links:
            url = html.unescape(href)
            css = re.sub(r"/\*.*?\*/", "", fetch(url).decode("utf-8"), flags=re.S)
            files = []

            def local(m):
                src = urllib.parse.urljoin(url, m.group(1).strip("'\""))
                path = hashed(out, "fonts", fetch(src), ".woff2")
                files.append(path)
                return "url(%s)" % path
            css = re.sub(r"url\(([^)]+)\)", local, css)
            if not files:
                raise ValueError("no font in " + url)
            if len(files) == 1:   # one file for every glyph (the icons): ask for it with the page
                preload.append('<link rel="preload" href="%s" as="font" type="font/woff2" crossorigin>' % files[0])
            styles.append(re.sub(r"\s*\n\s*", " ", css).strip())
    except Exception as e:   # the page keeps the CDN links: slower, never broken
        print("build_web: fonts stay on their CDNs (%s)" % e, file=sys.stderr)
        return page
    block = "".join(x + "\n" for x in preload) + "<style>\n" + "\n".join(styles) + "\n</style>\n"
    for i, href in enumerate(links):   # the styles go where the first link was
        page = page.replace('<link rel="stylesheet" href="%s">\n' % href, block if i == 0 else "", 1)
    return re.sub(r'<link rel="preconnect" href="https://[^"]+"( crossorigin)?>\n', "", page)


def pet_pictures(out: pathlib.Path) -> dict:
    """{"<line>/<form>": {"sit": "/p/..webp", "ref": "/p/..webp"}}: each picture cropped to the drawing (alpha above 24),
    centred in a square 1.12 times its longer side, 256 px, as the page's fitPet draws it"""
    try:
        from PIL import Image
    except ImportError:
        print("build_web: no Pillow, the page takes the pet pictures from GitHub", file=sys.stderr)
        return {}
    pics = {}
    art = ROOT / "assets" / "species"
    found = [(f, "ref", f.parts[-4], f.parts[-2]) for f in art.glob("*/art/*/reference@4x.png")]
    found += [(f, "sit", f.parts[-5], f.parts[-3]) for f in art.glob("*/art/*/hubs/sit@4x.png")]
    for f, kind, line, form in sorted(found):
        raw = f.read_bytes()
        kept = CACHE / ("pic-" + hashlib.sha256(raw + b"fit-256-q90-v1").hexdigest())   # the same drawing is fitted once
        if kept.is_file():
            data = kept.read_bytes()
        else:
            im = Image.open(io.BytesIO(raw)).convert("RGBA")
            box = im.getchannel("A").point(lambda v: 255 if v > 24 else 0).getbbox()
            if not box:
                continue
            x0, y0, x1, y1 = box
            bw, bh = x1 - x0, y1 - y0
            side = max(1, round(max(bw, bh) * 1.12))
            sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
            sq.paste(im.crop(box), ((side - bw) // 2, (side - bh) // 2))
            small = sq.convert("RGBa").resize((256, 256), Image.LANCZOS, reducing_gap=3.0).convert("RGBA")
            buf = io.BytesIO()
            small.save(buf, "WEBP", quality=90, method=4)
            data = buf.getvalue()
            CACHE.mkdir(parents=True, exist_ok=True)
            kept.write_bytes(data)
        pics.setdefault(line + "/" + form, {})[kind] = hashed(out, "p", data, ".webp")
    return pics


def build(out: pathlib.Path) -> pathlib.Path:
    check_studio()
    code = (ROOT / "server" / "Code.js").read_text(encoding="utf-8")
    api = const(code, "API_URL")   # the API on the VM (docs/SERVER.md "The API on the VM")
    out.mkdir(parents=True, exist_ok=True)
    login = sign_in_page(code, api, out)   # the Google sign-in page (docs/SERVER.md "Google sign-in")
    page = (ROOT / "server" / "web.html").read_text(encoding="utf-8")
    community = (ROOT / "server" / "community.html").read_text(encoding="utf-8")
    social = (ROOT / "server" / "social.html").read_text(encoding="utf-8")
    notes = (ROOT / "server" / "notes.html").read_text(encoding="utf-8")
    alarms = (ROOT / "server" / "alarms.html").read_text(encoding="utf-8")
    gicons = (ROOT / "server" / "gicons.html").read_text(encoding="utf-8")

    def fill(text: str, old: str, new: str) -> str:
        if text.count(old) != 1:
            sys.exit("server/web.html: expected one %r" % old)
        return text.replace(old, new)

    page = fill(page, "<?= loginUrl ?>", html.escape(login, quote=True))
    i18n = (ROOT / "server" / "i18n.html").read_text(encoding="utf-8")
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('i18n').getContent() ?>", i18n)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('gicons').getContent() ?>", gicons)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('community').getContent() ?>", community)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('social').getContent() ?>", social)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('notes').getContent() ?>", notes)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('alarms').getContent() ?>", alarms)
    out.mkdir(parents=True, exist_ok=True)
    for old in ("fonts", "p"):   # only this build's files go to the host
        shutil.rmtree(out / old, ignore_errors=True)
    page = own_fonts(page, out)
    pics = pet_pictures(out)
    art = ui_art(out)
    head = ('<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">\n'
            '<title>아이몬</title>\n'
            '<meta name="theme-color" content="%s" media="(prefers-color-scheme: light)">\n'
            '<meta name="theme-color" content="%s" media="(prefers-color-scheme: dark)">\n'
            '<link rel="icon" href="/favicon.png" type="image/png">\n'
            '<link rel="apple-touch-icon" href="/apple-touch-icon.png">\n'
            '<link rel="manifest" href="/manifest.webmanifest">\n'
            '<script>window.AIMON_API = %s; window.AIMON_PICS = %s; window.AIMON_ART = %s;</script>' % (roles("light")["bg"], roles("dark")["bg"], _js(api), _json(pics), _json(art)))
    page = fill(page, '<meta charset="utf-8">', head)
    if "<?" in page:
        sys.exit("server/web.html: an Apps Script template tag is left: %s" % page[page.index("<?"):][:60])

    out.mkdir(parents=True, exist_ok=True)
    static = ROOT / "web" / "static"
    if static.is_dir():
        for f in static.rglob("*"):
            if f.is_file():
                dest = out / f.relative_to(static)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(f, dest)
    # the public status page asks the API itself (docs/SERVER.md "Status page and alerts")
    status = out / "status.html"
    if status.is_file():
        text = status.read_text(encoding="utf-8")
        if text.count("__AIMON_API__") != 1:
            sys.exit("web/static/status.html: expected one __AIMON_API__")
        status.write_text(with_scales(text.replace("__AIMON_API__", api), "web/static/status.html"), encoding="utf-8", newline="\n")
    (out / "index.html").write_text(page, encoding="utf-8", newline="\n")
    for name in ("privacy.html", "privacy.en.html", "privacy.ja.html"):   # the policy in Korean (the original), English, Japanese
        policy = (ROOT / "web" / name).read_text(encoding="utf-8")
        if policy.count("{{CONTACT}}") != 1:
            sys.exit("web/%s: expected one {{CONTACT}}" % name)
        (out / name).write_text(with_scales(policy.replace("{{CONTACT}}", html.escape(contact())), "web/" + name), encoding="utf-8", newline="\n")
    welcome(out, art)
    return out / "index.html"


def welcome(out: pathlib.Path, art: dict) -> None:
    """The landing page /welcome/ (web/welcome/: template.html + strings.json): the Korean original at
    welcome/index.html, English at welcome/en.html, Japanese at welcome/ja.html. The demo video
    welcome/demo.mp4 is never built: the owner puts it on the VM, the page shows it only when it exists."""
    src = ROOT / "web" / "welcome"
    template = with_scales((src / "template.html").read_text(encoding="utf-8"), "web/welcome/template.html")
    strings = json.loads((src / "strings.json").read_text(encoding="utf-8"))
    keys = set(strings["ko"])
    shared = {"pic": "https://raw.githubusercontent.com/kiiwoom8/aimon-releases/main/species",
              "rel": "https://github.com/kiiwoom8/aimon-releases"}
    dest = out / "welcome"
    dest.mkdir(parents=True, exist_ok=True)
    for lang, name in (("ko", "index.html"), ("en", "en.html"), ("ja", "ja.html")):
        if set(strings[lang]) != keys:
            sys.exit("web/welcome/strings.json: %s differs from ko in %s" % (lang, sorted(set(strings[lang]) ^ keys)))
        values = dict(shared, lang=lang)
        values["hero_art"] = ('<img class="hero-art" src="%s" alt="" width="320" height="240" fetchpriority="high" decoding="async">' % art["welcome-hero"]) if "welcome-hero" in art else ""
        for other in ("ko", "en", "ja"):
            values["cur_" + other] = ' aria-current="page"' if other == lang else ""
        for k, v in strings[lang].items():
            values[k] = html.escape(v, quote=True)
        text = re.sub(r"\{\{(\w+)\}\}", lambda m: values[m.group(1)] if m.group(1) in values else sys.exit(
            "web/welcome/template.html: no value for {{%s}}" % m.group(1)), template)
        (dest / name).write_text(text, encoding="utf-8", newline="\n")


def _json(v) -> str:
    return json.dumps(v, separators=(",", ":"), sort_keys=True).replace("<", "\\u003c")


def _js(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("<", "\\u003c") + '"'


if __name__ == "__main__":
    target = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build" / "web"
    print(build(target))
