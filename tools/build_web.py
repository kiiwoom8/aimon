#!/usr/bin/env python3
"""Builds the Aimon web page for its own host (docs/SERVER.md "The web page"): server/web.html with the Apps Script
template parts filled in (the sign-in address, server/community.html, server/social.html, server/notes.html), the page's address of the API
(window.AIMON_API, so the page posts {fn: 'web'} instead of google.script.run), a title, the viewport, the icons and the
web app manifest; plus everything in web/static/. Standard library only.

    python tools/build_web.py [out_dir]        (default build/web)
"""
import html
import json
import os
import pathlib
import re
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def const(code: str, name: str) -> str:
    m = re.search(r"\b%s:\s*'([^']+)'" % name, code)
    if not m:
        sys.exit("server/Code.js: no %s" % name)
    return m.group(1)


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


def build(out: pathlib.Path) -> pathlib.Path:
    code = (ROOT / "server" / "Code.js").read_text(encoding="utf-8")
    api, login = const(code, "API_URL"), const(code, "LOGIN_URL")   # the API on the VM (docs/SERVER.md "The API on the VM")
    page = (ROOT / "server" / "web.html").read_text(encoding="utf-8")
    community = (ROOT / "server" / "community.html").read_text(encoding="utf-8")
    social = (ROOT / "server" / "social.html").read_text(encoding="utf-8")
    notes = (ROOT / "server" / "notes.html").read_text(encoding="utf-8")

    def fill(text: str, old: str, new: str) -> str:
        if text.count(old) != 1:
            sys.exit("server/web.html: expected one %r" % old)
        return text.replace(old, new)

    page = fill(page, "<?= loginUrl ?>", html.escape(login, quote=True))
    i18n = (ROOT / "server" / "i18n.html").read_text(encoding="utf-8")
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('i18n').getContent() ?>", i18n)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('community').getContent() ?>", community)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('social').getContent() ?>", social)
    page = fill(page, "<?!= HtmlService.createHtmlOutputFromFile('notes').getContent() ?>", notes)
    head = ('<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">\n'
            '<title>아이몬</title>\n'
            '<meta name="theme-color" content="#f4f5f7" media="(prefers-color-scheme: light)">\n'
            '<meta name="theme-color" content="#0b0c0f" media="(prefers-color-scheme: dark)">\n'
            '<link rel="icon" href="/favicon.png" type="image/png">\n'
            '<link rel="apple-touch-icon" href="/apple-touch-icon.png">\n'
            '<link rel="manifest" href="/manifest.webmanifest">\n'
            '<script>window.AIMON_API = %s;</script>' % _js(api))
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
        status.write_text(text.replace("__AIMON_API__", api), encoding="utf-8", newline="\n")
    (out / "index.html").write_text(page, encoding="utf-8", newline="\n")
    for name in ("privacy.html", "privacy.en.html", "privacy.ja.html"):   # the policy in Korean (the original), English, Japanese
        policy = (ROOT / "web" / name).read_text(encoding="utf-8")
        if policy.count("{{CONTACT}}") != 1:
            sys.exit("web/%s: expected one {{CONTACT}}" % name)
        (out / name).write_text(policy.replace("{{CONTACT}}", html.escape(contact())), encoding="utf-8", newline="\n")
    welcome(out)
    return out / "index.html"


def welcome(out: pathlib.Path) -> None:
    """The landing page /welcome/ (web/welcome/: template.html + strings.json): the Korean original at
    welcome/index.html, English at welcome/en.html, Japanese at welcome/ja.html. The demo video
    welcome/demo.mp4 is never built: the owner puts it on the VM, the page shows it only when it exists."""
    src = ROOT / "web" / "welcome"
    template = (src / "template.html").read_text(encoding="utf-8")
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
        for other in ("ko", "en", "ja"):
            values["cur_" + other] = ' aria-current="page"' if other == lang else ""
        for k, v in strings[lang].items():
            values[k] = html.escape(v, quote=True)
        text = re.sub(r"\{\{(\w+)\}\}", lambda m: values[m.group(1)] if m.group(1) in values else sys.exit(
            "web/welcome/template.html: no value for {{%s}}" % m.group(1)), template)
        (dest / name).write_text(text, encoding="utf-8", newline="\n")


def _js(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("<", "\\u003c") + '"'


if __name__ == "__main__":
    target = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build" / "web"
    print(build(target))
