"""Checks the Aimon UI 2 colour tokens (docs/DESIGN.md "Colour").

    python -X utf8 tools/design_check.py tokens.json

tokens.json: {light: {role: "#rrggbb" | "rgba(r,g,b,a)"}, dark: {...}, accents: [{name, light, dark}] x6,
themes: {night|cherry|mint|mono: {role: colour}}}. Roles: bg surface surface2 surface3 ink ink2 ink3 line lineStrong
acc accInk accSoft ok warn bad gold. An accent is checked inside the light or dark base with its own accInk (the
higher-contrast one of white and the light ink when none is given). Exit 1 when a floor is missed or a role is absent.
"""
import json
import re
import sys

ROLES = "bg surface surface2 surface3 ink ink2 ink3 line lineStrong acc accInk accSoft ok warn bad gold".split()
FLOORS = [("ink", "surface", 7.0), ("ink", "bg", 7.0), ("ink2", "surface", 4.5), ("ink2", "surface2", 4.5),
          ("ink3", "surface", 3.0), ("accInk", "acc", 4.5), ("bad", "surface", 4.5), ("acc", "surface", 3.0),
          ("ok", "surface", 4.5), ("warn", "surface", 4.5), ("gold", "surface", 3.0), ("surface", "bad", 4.5)]   # ok/warn are text; gold is icons only


def parse(c):
    """'#rgb', '#rrggbb', '#rrggbbaa' or 'rgba(r,g,b,a)' -> (r, g, b, a) with r, g, b 0-255 and a 0-1"""
    c = c.strip()
    m = re.fullmatch(r"rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)\s*(?:,\s*([\d.]+%?)\s*)?\)", c)
    if m:
        a = m.group(4) or "1"
        return float(m.group(1)), float(m.group(2)), float(m.group(3)), float(a[:-1]) / 100 if a.endswith("%") else float(a)
    h = c.lstrip("#")
    if len(h) == 3:
        h = "".join(x * 2 for x in h)
    if len(h) not in (6, 8):
        raise ValueError(f"not a colour: {c}")
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16), int(h[6:8], 16) / 255 if len(h) == 8 else 1.0


def over(top, ground):
    """top composited over an opaque ground"""
    r, g, b, a = top
    R, G, B, _ = ground
    return r * a + R * (1 - a), g * a + G * (1 - a), b * a + B * (1 - a), 1.0


def lum(c):
    def ch(v):
        v /= 255
        return v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = c[:3]
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)


def ratio(fg, bg):
    a, b = lum(fg), lum(bg)
    return (max(a, b) + 0.05) / (min(a, b) + 0.05)


def check(name, t, out):
    missing = [r for r in ROLES if r not in t]
    if missing:
        out.append(f"{name}: missing {' '.join(missing)}")
        return
    bg = parse(t["bg"])
    solid = {}
    for r in ROLES:
        c = parse(t[r])
        # translucent roles sit on the surface (line, accSoft); the surface itself sits on bg
        solid[r] = c if c[3] >= 1 else over(c, over(parse(t["surface"]), bg))
    for fg, ground, floor in FLOORS:
        v = ratio(solid[fg], solid[ground])
        mark = "ok " if v >= floor else "LOW"
        print(f"  {mark} {name:18} {fg:7} on {ground:9} {v:5.2f} (>= {floor})")
        if v < floor:
            out.append(f"{name}: {fg} on {ground} {v:.2f} < {floor}")


def main():
    tokens = json.load(open(sys.argv[1], encoding="utf-8"))
    fails = []
    for mode in ("light", "dark"):
        check(mode, tokens[mode], fails)
        for acc in tokens.get("accents", []):
            t = dict(tokens[mode])
            t["acc"] = acc[mode] if isinstance(acc[mode], str) else acc[mode]["acc"]
            ink = acc.get(mode + "Ink") or (acc[mode].get("accInk") if isinstance(acc[mode], dict) else None)
            if not ink:
                dark = tokens["light"]["ink"]   # the near-black ink, the other choice besides white
                a = parse(t["acc"])
                ink = "#ffffff" if ratio(parse("#ffffff"), a) >= ratio(parse(dark), a) else dark
            t["accInk"] = ink
            check(f"{mode}/{acc['name']}", t, fails)
    for name, t in tokens.get("themes", {}).items():
        check(f"theme/{name}", t, fails)
    print("\n".join(["", "FAIL:"] + fails) if fails else "\nall floors met")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
