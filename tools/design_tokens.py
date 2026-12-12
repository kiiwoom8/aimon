"""Applies the Aimon UI 2 colour tokens (docs/DESIGN.md "Colour") to every platform from one file.

    python -X utf8 tools/design_tokens.py [tokens.json]                 # web.html + studio.html, after the contrast check
    python -X utf8 tools/design_tokens.py [tokens.json] --print java    # the rows PetBubble.java wants, on stdout
    python -X utf8 tools/design_tokens.py [tokens.json] --print c       # the rows aimon_theme.h wants, on stdout
    python -X utf8 tools/design_tokens.py [tokens.json] --check         # writes nothing; exit 1 when a file is not what the tokens give

tokens.json defaults to assets/ui/tokens.json. Keys: light, dark ({role: colour}), accents (6 x {name, light, dark,
optional lightInk / darkInk}), themes (optional until the colours exist: {night, cherry, mint, mono: {role: colour}}; without them web.html keeps today's theme lines and --print skips the theme rows; a theme may also carry accLight, accDark,
accInkLight, accInkDark when its one palette does not read on the other page mode). Roles: bg surface surface2 surface3 ink
ink2 ink3 line lineStrong acc accInk accSoft ok warn bad gold. Radius, shadow and type keys are ignored (docs/DESIGN.md owns them).

Order: tools/design_check.py runs first and a miss stops everything (--skip-check is for comparing against today's values
only). Then, with no --print, it rewrites between the markers

  server/web.html   /* aimon-colors:light:begin */ ... :end */  in :root, and  aimon-colors:dark  in the dark :root
  studio/studio.html  the three  --acc-ink:/*aimon-ink:light|dark*/#rrggbb  values (studio keeps its own palette)
  web/static/manifest.webmanifest  background_color = the light bg
build_web.py copies web.html's role values into login, welcome, status and the privacy pages (/*@aimon-roles*/), so they move with it.

web.html keeps its non-role colours (notes, Google button, on-fill) by hand. The phone and the PC are not edited here: 기주
owns PetBubble.java and 지우 owns aimon_theme.h, so --print gives them the rows to paste (the numbers are the same ones).
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import design_check as dc   # noqa: E402  (parse, ratio)

ROLES = dc.ROLES
CSS = {"bg": "bg", "surface": "surface", "surface2": "surface-2", "surface3": "surface-3", "ink": "ink", "ink2": "ink-2",
       "ink3": "ink-3", "line": "line", "lineStrong": "line-strong", "acc": "acc", "accInk": "acc-ink", "accSoft": "acc-soft",
       "ok": "ok", "warn": "warn", "bad": "bad", "gold": "gold"}
THEME_ORDER = ["night", "cherry", "mint", "mono"]       # Aware.THEME_IDS 1-4
THEME_WEB = {"night": "night", "cherry": "sakura", "mint": "mint", "mono": "mono"}   # web.html's keys (THEME_KEY)


def fail(msg):
    print("design_tokens: " + msg, file=sys.stderr)
    sys.exit(1)


def css(c):
    """a colour as CSS: '#RRGGBB' -> '#rrggbb'; rgba() kept, spaces squeezed"""
    c = c.strip()
    if c.startswith("#"):
        h = c.lower()
        return "#" + h[1] + h[1] + h[2] + h[2] + h[3] + h[3] if len(h) == 4 else h
    return re.sub(r"\s+", "", c)


def argb(c):
    r, g, b, a = dc.parse(c)
    return (round(a * 255) << 24) | (round(r) << 16) | (round(g) << 8) | round(b)


def hex8(v):
    return "0x%08x" % v


def with_alpha(c, alpha):
    return (alpha << 24) | (argb(c) & 0xffffff)


def is_dark(pal):
    return dc.lum(dc.parse(pal["ink"])) > dc.lum(dc.parse(pal["bg"]))


def accent_ink(tokens, acc, mode):
    """an accent's own ink: given (lightInk / darkInk), else the base accInk of that mode (docs/DESIGN.md: one ink on every
    preset). main() fails when it misses 4.5:1 on the accent."""
    return acc.get(mode + "Ink") or tokens[mode]["accInk"]


def theme_pal(th, mode):
    """a theme's accent and its ink for the page's light or dark mode"""
    key = "Light" if mode == "light" else "Dark"
    return th.get("acc" + key, th["acc"]), th.get("accInk" + key, th["accInk"])


# ---------------------------------------------------------------- web
def kept_themes(block):
    """the --theme-X-(ink-)l/d definition lines of the block as it stands"""
    return [ln for ln in (block or '').split('\n') if re.match(r'\s*--theme-\w+-(ink-)?[ld]:', ln)]


def web_block(tokens, mode, old_block=None):
    base = tokens[mode]
    pad = "    " if mode == "light" else "      "
    s = "l" if mode == "light" else "d"
    lines = []
    row = []
    for r in ROLES:
        row.append(f"--{CSS[r]}:{css(base[r])};")
    lines.append(" ".join(row[0:7]))
    lines.append(" ".join(row[7:12]))
    lines.append(" ".join(row[12:]))
    if mode == "light":
        # the palettes in both modes live here: the dark block only picks which one --accent-N / --theme-X point at
        acc_l, acc_d, ink_l, ink_d = [], [], [], []
        for i, a in enumerate(tokens["accents"]):
            acc_l.append(f"--accent-{i}-l:{css(a['light'])}; --accent-{i}-d:{css(a['dark'])};")
            ink_l.append(f"--accent-{i}-ink-l:{css(accent_ink(tokens, a, 'light'))}; --accent-{i}-ink-d:{css(accent_ink(tokens, a, 'dark'))};")
        lines += [" ".join(acc_l[0:3]), " ".join(acc_l[3:6]), " ".join(ink_l[0:3]), " ".join(ink_l[3:6])]
        th_acc, th_ink = [], []
        for n in THEME_ORDER if tokens.get("themes") else []:
            th = tokens["themes"][n]
            k = THEME_WEB[n]
            al, il = theme_pal(th, "light")
            ad, idk = theme_pal(th, "dark")
            th_acc.append(f"--theme-{k}-l:{css(al)}; --theme-{k}-d:{css(ad)};")
            th_ink.append(f"--theme-{k}-ink-l:{css(il)}; --theme-{k}-ink-d:{css(idk)};")
        if th_acc:
            lines += [" ".join(th_acc[0:2]), " ".join(th_acc[2:4]), " ".join(th_ink[0:2]), " ".join(th_ink[2:4])]
        else:   # no themes in the tokens yet: today's stay
            lines += [ln.strip() for ln in kept_themes(old_block)]
    pick = " ".join(f"--accent-{i}:var(--accent-{i}-{s});" for i in range(6))
    pick_ink = " ".join(f"--accent-{i}-ink:var(--accent-{i}-ink-{s});" for i in range(6))
    th_pick = " ".join(f"--theme-{THEME_WEB[n]}:var(--theme-{THEME_WEB[n]}-{s});" for n in THEME_ORDER)
    th_pick_ink = " ".join(f"--theme-{THEME_WEB[n]}-ink:var(--theme-{THEME_WEB[n]}-ink-{s});" for n in THEME_ORDER)
    lines += [pick, pick_ink, th_pick, th_pick_ink]
    lines.append("--accent-soft-a:%s;" % ("12%" if mode == "light" else "14%"))   # docs/DESIGN.md: acc-soft is the accent 12 % (light) / 14 % (dark) into the surface
    return "\n".join(pad + ln for ln in lines)


def put_between(text, begin, end, body, name):
    pat = re.compile(r"([ \t]*/\* " + re.escape(begin) + r" \*/\n)(.*?)([ \t]*/\* " + re.escape(end) + r" \*/)", re.S)
    if len(pat.findall(text)) != 1:
        fail(f"{name}: needs exactly one '{begin}' ... '{end}' marker pair")
    return pat.sub(lambda m: m.group(1) + body + "\n" + m.group(3), text)


def web(tokens):
    p = ROOT / "server" / "web.html"
    t = p.read_text(encoding="utf-8")
    m = re.search(r"/\* aimon-colors:light:begin \*/\n(.*?)[ \t]*/\* aimon-colors:light:end \*/", t, re.S)
    new = put_between(t, "aimon-colors:light:begin", "aimon-colors:light:end",
                      web_block(tokens, "light", m.group(1) if m else None), "server/web.html")
    new = put_between(new, "aimon-colors:dark:begin", "aimon-colors:dark:end", web_block(tokens, "dark"), "server/web.html")
    return p, t, new


def studio(tokens):
    p = ROOT / "studio" / "studio.html"
    t = p.read_text(encoding="utf-8")
    found = {}

    def sub(m):
        mode = m.group(1)
        found[mode] = found.get(mode, 0) + 1
        return f"--acc-ink:/*aimon-ink:{mode}*/{css(tokens[mode]['accInk'])}"
    new = re.sub(r"--acc-ink:/\*aimon-ink:(light|dark)\*/#[0-9a-fA-F]{3,8}", sub, t)
    if found.get("light") != 1 or found.get("dark", 0) < 1:
        fail("studio/studio.html: needs one --acc-ink:/*aimon-ink:light*/ and at least one :dark*/ value")
    return p, t, new


def manifest(tokens):
    """the installed web app's splash ground is the light bg (theme_color is the icon's teal and stays)"""
    p = ROOT / "web" / "static" / "manifest.webmanifest"
    t = p.read_text(encoding="utf-8")
    new, n = re.subn(r'("background_color":\s*")#[0-9a-fA-F]{6}(")', lambda m: m.group(1) + css(tokens["light"]["bg"]) + m.group(2), t)
    if n != 1:
        fail("web/static/manifest.webmanifest: needs one background_color")
    return p, t, new


# ---------------------------------------------------------------- phone and PC rows
def java(tokens):
    out = ["// ---- PetBubble.java (design_tokens.py): colours are 0xAARRGGBB ----",
           "// ACCENT_*: teal, blue, violet, pink, orange, green; ACCENT_INK_*: the text on each accent",
           "private static final int[] ACCENT_LIGHT = {" + ", ".join(hex8(argb(a["light"])) for a in tokens["accents"]) + "};",
           "private static final int[] ACCENT_DARK = {" + ", ".join(hex8(argb(a["dark"])) for a in tokens["accents"]) + "};",
           "private static final int[] ACCENT_INK_LIGHT = {" + ", ".join(hex8(argb(accent_ink(tokens, a, "light"))) for a in tokens["accents"]) + "};",
           "private static final int[] ACCENT_INK_DARK = {" + ", ".join(hex8(argb(accent_ink(tokens, a, "dark"))) for a in tokens["accents"]) + "};",
           "// Theme(surface, surface2, ink, ink2, ink3, line, acc, accInk, accSoft, bad, ripple, shadow,   bg, surface3, lineStrong, ok, warn, gold)",
           "// the first 12 are the constructor today; the last 6 are Theme's UI 2 fields, here as the tokens give them (ripple: the accent",
           "// at alpha 0x33 light / 0x40 dark; shadow: 0x38101216 light / 0x99000000 dark, both as today)"]

    def row(pal, dark, acc=None, acc_ink=None):
        acc = acc or pal["acc"]
        ink = acc_ink or pal["accInk"]
        ripple = with_alpha(acc, 0x40 if dark else 0x33)
        shadow = 0x99000000 if dark else 0x38101216
        a = [pal["surface"], pal["surface2"], pal["ink"], pal["ink2"], pal["ink3"], pal["line"], acc, ink, pal["accSoft"], pal["bad"]]
        vals = [hex8(argb(c)) for c in a] + [hex8(ripple), hex8(shadow)]
        vals += [hex8(argb(pal[r])) for r in ("bg", "surface3", "lineStrong", "ok", "warn", "gold")]
        return "new Theme(" + ", ".join(vals) + ")"
    out.append("// base light (accent 0 on top, theme() swaps acc / accInk / accSoft / ripple for the chosen accent)")
    out.append(row(tokens["light"], False) + ",")
    out.append("// base dark")
    out.append(row(tokens["dark"], True) + ",")
    if not tokens.get("themes"):
        out.append("// THEMES: not in the tokens yet; keep today's four rows")
        return "\n".join(out)
    out.append("// THEMES (Aware.THEME_IDS 1-4: night sky, cherry blossom, mint, mono)")
    for n in THEME_ORDER:
        th = tokens["themes"][n]
        out.append(row(th, is_dark(th)) + ",   // " + n)
    return "\n".join(out)


def mix_to(c, to, f):
    """secretary.c mix_to: each channel moves f of the way toward `to`"""
    a, b = dc.parse(c), dc.parse(to)
    r = [round(a[i] + (b[i] - a[i]) * f) for i in range(3)]
    return (0xff << 24) | (r[0] << 16) | (r[1] << 8) | r[2]


def c_rows(tokens):
    out = ["/* aimon_theme.h (design_tokens.py): ARGB. BubbleTheme {surface, surface2, press, ink, ink2, ink3, line, acc, acc_hover,",
           "   acc_ink, acc_soft, bad, bad_soft, shadow, hc}. press is surface3 in dark and line in light (light surface3 is white, so a hover would vanish on a white card); acc_hover is the accent mixed",
           "   0.14 toward white (dark) or black (light) as secretary.c does; bad_soft is bad at alpha 0x26 dark / 0x1c light. */"]

    def row(pal, dark):
        acc = pal["acc"]
        hover = mix_to(acc, "#ffffff" if dark else "#000000", 0.14)
        v = [argb(pal[r]) for r in ("surface", "surface2", "line" if not dark else "surface3", "ink", "ink2", "ink3", "line", "acc")]
        v += [hover, argb(pal["accInk"]), argb(pal["accSoft"]), argb(pal["bad"]), with_alpha(pal["bad"], 0x26 if dark else 0x1c)]
        return "{" + ", ".join(hex8(x) for x in v) + ", " + ("13" if dark else "5") + ", FALSE}"
    out.append("static const BubbleTheme bubble_light = " + row(tokens["light"], False) + ";")
    out.append("static const BubbleTheme bubble_dark = " + row(tokens["dark"], True) + ";")
    if tokens.get("themes"):
        out.append("static const BubbleTheme bubble_themes[BUBBLE_THEMES - 1] = {")
        for i, n in enumerate(THEME_ORDER):
            th = tokens["themes"][n]
            out.append("    " + row(th, is_dark(th)) + ("," if i < len(THEME_ORDER) - 1 else "};") + "   // " + n)
    else:
        out.append("/* bubble_themes: not in the tokens yet; keep today's four rows */")
    out.append("static const ARGB accent_light[6] = {" + ", ".join(hex8(argb(a["light"])) for a in tokens["accents"]) + "};")
    out.append("static const ARGB accent_dark[6] = {" + ", ".join(hex8(argb(a["dark"])) for a in tokens["accents"]) + "};")
    out.append("/* AT_ACC_INK_LIGHT / AT_ACC_INK_DARK are the ink of a custom accent (build_theme); the six presets' own inks: */")
    out.append("static const ARGB accent_ink_light[6] = {" + ", ".join(hex8(argb(accent_ink(tokens, a, "light"))) for a in tokens["accents"]) + "};")
    out.append("static const ARGB accent_ink_dark[6] = {" + ", ".join(hex8(argb(accent_ink(tokens, a, "dark"))) for a in tokens["accents"]) + "};")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("tokens", nargs="?", default=str(ROOT / "assets" / "ui" / "tokens.json"))
    ap.add_argument("--print", dest="show", choices=["java", "c"])
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--skip-check", action="store_true", help="skip design_check (only to compare with today's values)")
    a = ap.parse_args()
    path = pathlib.Path(a.tokens)
    if not path.exists():
        fail(f"{path} not found")
    tokens = json.loads(path.read_text(encoding="utf-8"))
    for k in ("light", "dark", "accents"):
        if k not in tokens:
            fail(f"{path}: key '{k}' missing")
    if len(tokens["accents"]) != 6 or (tokens.get("themes") and any(n not in tokens["themes"] for n in THEME_ORDER)):
        fail(f"{path}: needs 6 accents, and when it has themes all of {' '.join(THEME_ORDER)}")
    for mode in ("light", "dark"):
        for i, ac in enumerate([] if a.skip_check else tokens["accents"]):
            r = dc.ratio(dc.parse(accent_ink(tokens, ac, mode)), dc.parse(ac[mode]))
            if r < 4.5:
                fail(f"accent {i} ({ac['name']}) in {mode}: its ink is {r:.2f}:1 on it (< 4.5); give it {mode}Ink")
    if not a.skip_check:
        r = subprocess.run([sys.executable, "-X", "utf8", str(ROOT / "tools" / "design_check.py"), str(path)],
                           capture_output=True, text=True, encoding="utf-8")
        if r.returncode != 0:
            print("\n".join(r.stdout.strip().splitlines()[-12:]))
            fail("design_check.py found a contrast miss; nothing was written")
    if a.show:
        print(java(tokens) if a.show == "java" else c_rows(tokens))
        return
    bad = []
    for p, old, new in (web(tokens), studio(tokens), manifest(tokens)):
        if new == old:
            print(f"unchanged {p.relative_to(ROOT)}")
        elif a.check:
            bad.append(p)
            print(f"DIFFERS   {p.relative_to(ROOT)}")
        else:
            p.write_text(new, encoding="utf-8", newline="\n")
            print(f"wrote     {p.relative_to(ROOT)}")
    # an accent that is not the default's: web.html's base --acc stands for accent 0 until the account picks one
    if css(tokens["light"]["acc"]) != css(tokens["accents"][0]["light"]) or css(tokens["dark"]["acc"]) != css(tokens["accents"][0]["dark"]):
        print("NOTE: the base acc is not accents[0] (" + tokens["accents"][0]["name"] + "): a page with accent 0 shows the base acc, "
              "while the picker's first swatch shows accents[0]. Make them equal or reorder the accents.")
    for n in THEME_ORDER if tokens.get("themes") else []:
        th = tokens["themes"][n]
        for mode in ("light", "dark"):
            acc, ink = theme_pal(th, mode)
            r = dc.ratio(dc.parse(acc), dc.parse(tokens[mode]["surface"]))
            if r < 3.0:
                print(f"NOTE: web theme {THEME_WEB[n]} in {mode} mode: its accent {css(acc)} is {r:.2f}:1 on the page surface (< 3). "
                      f"Give the theme accLight/accDark (and accInkLight/accInkDark) for that mode.")
    if bad:
        sys.exit(1)


if __name__ == "__main__":
    main()
