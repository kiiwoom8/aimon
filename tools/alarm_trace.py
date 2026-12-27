"""The morning after: which step did an alarm get to, on this PC and on the phone?

    python -X utf8 tools/alarm_trace.py [--days N] [--file PATH] [--now MS]

Reads the alarm trail (%LOCALAPPDATA%\\Aimon\\alarm-trace.log.1, then alarm-trace.log) and prints, for each alarm time, its steps and
one verdict. The lines come from Aimon and its guard (aimon_alarm_trace.c, which has the format) and from the me repository's
tools/power.py. The phone's lines (AlarmTrace.java) are in alarm-trace.log.phone, which Aimon gets from the server every 10 minutes while
it runs; each alarm shows them under the PC's, with a verdict of their own. It only reads.
"""
import argparse
import os
import sys
import time

MIN = 60_000
DAY = 86_400_000
NO_DEVICE = "80070490"   # E_NOTFOUND: Windows has no sound output
CHAIN = ("armed", "awake", "sound", "volume", "end")
GOES = {"poweroff": "일 끝나면 끄기 started the shutdown countdown", "shutdown": "Windows was shutting down or signing out",
        "suspend": "the PC went to sleep"}
SAYS = {
    "waiting": "its time has not come, or came just now",
    "off": "it was taken off the list before its time",
    "phone": "the phone's to ring, not this PC's",
    "no-awake": "armed, but Aimon did not run on this PC at its time",
    "dropped": "due here, then gone from the list before it rang",
    "late": "this PC saw it more than a minute late",
    "no-sound": "due here, but no sound started",
    "muted": "the sound started with the speakers muted or at 0 %",
    "cut": "Aimon quit while it rang and nothing rang on",
    "ringing": "it rings, nobody has answered yet",
    "no-end": "the sound started, then nothing: Aimon or the PC stopped while it rang",
    "unanswered": "nobody answered it",
    "moved": "nobody answered before this alarm's next time came; that one goes on",
    "ok": "it rang and was answered",
    "absent": "this PC has no line of it",
}
# the phone's own words where the PC's do not fit
PHONE_SAYS = {
    "no-awake": "armed, but Android did not start it at its time",
    "late": "Android started it more than a minute late",
    "skipped": "Android started it, but it did not ring",
    "unsent": "the phone has not sent its lines since then: it is not known yet",
    "muted": "the sound started with the alarm volume at 0 or under Do Not Disturb's total silence",
    "cut": "Android stopped Aimon while it rang and nothing rang on",
    "no-end": "the sound started, then nothing: Aimon or the phone stopped while it rang",
}
SKIPS = {"off": "the 알람 module was off", "gone": "the alarm was no longer on the phone's list", "pc": "the alarm was set for the PC only",
         "handled": "it was already answered, or counted as missed"}
SAME = 10_000   # one alarm time on both devices (Alarms.SAME_MS)


def default_path():
    return os.environ.get("AIMON_ALARM_TRACE") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "Aimon", "alarm-trace.log")


def _row(line):
    """One line as a dict, None for a torn or foreign one."""
    f = line.split("\t")
    if len(f) != 7 or not f[0].isdigit() or not f[5].isdigit() or not f[3] or not f[4]:
        return None
    detail = dict(p.split("=", 1) for p in f[6].split() if "=" in p)
    return {"ms": int(f[0]), "src": f[2], "step": f[3], "id": f[4], "fire": int(f[5]), "text": f[6], "detail": detail}


def read(path):
    """The rows of path.1, then of path, then the phones'; no file is no rows."""
    rows = []
    for p in (path + ".1", path, path + ".phone"):
        try:
            with open(p, "rb") as f:
                data = f.read()
        except FileNotFoundError:
            continue
        lines = data.decode("utf-8", "replace").split("\n")
        rows += [r for r in map(_row, lines[:-1]) if r]   # what follows the last LF is a write cut short
    return rows


def _num(row, key):
    try:
        return int(row["detail"].get(key, 0))
    except ValueError:
        return 0


def _went(rows, fire):
    """Why the PC was not there at `fire`: the last power line before it that nothing took back."""
    why = None
    for r in rows:
        if r["ms"] > fire:
            break
        if r["step"] in GOES:
            why = r
        elif why and (r["step"] == "resume" or (r["step"] == "poweroff_cancel" and why["step"] == "poweroff")
                      or (r["step"] == "armed" and r["ms"] - why["ms"] > 2 * MIN)):   # Aimon ran again
            why = None
    return why


def _phones(steps):
    """The alarm was a phone's when nobody is at this PC (`auto` with a phone that has it), by the last `armed` line."""
    armed = [s["detail"] for s in steps if s["step"] == "armed"]
    return bool(armed) and (armed[-1].get("dev") == "phone" or armed[-1].get("dev") == "auto" and armed[-1].get("phone") == "1")


def _verdict(steps, fire, now):
    by = {}
    for i, s in enumerate(steps):
        by.setdefault(s["step"], []).append((i, s))
    ends, sounds = by.get("end", []), [x for x in by.get("sound", []) if _num(x[1], "ok") == 1]
    act = ends[-1][1]["detail"].get("act", "") if ends else ""
    awake = by["awake"][0][1] if "awake" in by else None   # the first: a restarted Aimon sees the same time again, later
    vol = by["volume"][-1][1] if "volume" in by else None

    if not awake and not ends and "sound" not in by and "phone" not in by:
        if steps[-1]["step"] == "disarmed":
            return "off"
        if now < fire + 2 * MIN:
            return "waiting"
        return "phone" if _phones(steps) else "no-awake"
    away = not awake or _num(awake, "late") > MIN and not _num(awake, "busy")   # back only after the phone's turn
    if not sounds and "sound" not in by and ("phone" in by or away and _phones(steps)):
        return "phone"
    if act == "dropped":
        return "dropped"
    if awake and _num(awake, "late") > MIN and not _num(awake, "busy"):
        return "late"
    if not sounds:
        if act == "missed":
            return "unanswered"
        wait = 5 * MIN if awake and _num(awake, "busy") else MIN   # behind another alarm, or asking the server
        return "waiting" if not ends and "sound" not in by and now < steps[-1]["ms"] + wait else "no-sound"
    if vol and vol["detail"].get("err", "").lower() == NO_DEVICE:
        return "no-sound"
    if vol and "pct" in vol["detail"] and (_num(vol, "mute") == 1 or _num(vol, "pct") == 0 or _num(vol, "dnd") == 3):
        return "muted"
    if not ends or sounds[-1][0] > ends[-1][0]:
        last = sounds[-1][1]
        return "ringing" if _num(last, "hard") or now < last["ms"] + 5 * MIN else "no-end"
    if act == "quit":
        return "cut"
    if act in ("auto", "missed"):
        return "unanswered"
    return "moved" if act == "moved" else "ok"


def _missing(steps, verdict):
    """The steps with no line, up to the one after the last that has one: where the trail breaks."""
    have = {s["step"] for s in steps}
    if verdict in ("waiting", "off", "phone", "skipped", "unsent"):
        return []
    if verdict in ("dropped", "unanswered", "late", "no-sound") and not any(_num(s, "ok") == 1 for s in steps if s["step"] == "sound"):
        chain = [c for c in CHAIN if c != "volume"]   # it is read once a sound started
        if any(s["detail"].get("act") in ("dropped", "missed") for s in steps):
            chain.remove("sound")                     # that end says why there was none
    else:
        chain = list(CHAIN)
    if verdict == "ringing":
        chain.remove("end")
    last = max((i for i, c in enumerate(chain) if c in have), default=-1)
    return [c for c in chain[:last + 2] if c not in have]


def _is_phone(row):
    return row["src"].split(":")[0] == "phone"


def _phone_part(src, steps, fire, now, synced):
    """What one phone did with one alarm time: the PC's rules, and what only a phone has."""
    have = {s["step"] for s in steps}
    skips = [s["detail"].get("why", "") for s in steps if s["step"] == "skip"]
    notes = []
    if skips and not have & {"sound", "end"}:
        verdict = "skipped"
        notes.append(SKIPS.get(skips[-1], skips[-1]))
    elif "armed" in have and not have & {"awake", "sound"} and any(s["detail"].get("act") == "missed" for s in steps):
        verdict = "no-awake"   # the phone found out later, by itself
    else:
        verdict = _verdict(steps, fire, now)
        failed = any(s["step"] == "sound" for s in steps)
        if (verdict in ("no-awake", "no-end", "ringing") or verdict == "no-sound" and not failed) and synced < max(fire, steps[-1]["ms"]) + 2 * MIN:
            verdict = "unsent"   # a line that has not come here is not a step that did not happen
            notes.append(f"it last sent its trail at {_at(synced)}" if synced else "when it last sent its trail is not known")
    armed = [s for s in steps if s["step"] == "armed"]
    if armed and armed[-1]["detail"].get("exact") == "0":
        notes.append("Android refused it an exact alarm, so it may come late")
    if any(s["step"] == "sound" and s["detail"].get("kind") == "note" for s in steps):
        notes.append("Android did not let the ring start: only a loud notification")
    if "refused" in have:
        notes.append("the server did not take the answer, so it was to ring again")
    return {"src": src, "verdict": verdict, "steps": steps, "missing": _missing(steps, verdict), "notes": notes}


def _add_phones(blocks, rows, now):
    """The phones' lines beside the PC's of the same alarm time, or a block of their own."""
    fires, synced = {}, [r["ms"] for r in rows if r["step"] == "synced"]
    for r in rows:
        if r["fire"]:
            fires.setdefault((r["fire"], r["id"], r["src"]), []).append(r)
    for b in blocks:
        b["phones"] = []
    for (fire, aid, src), steps in sorted(fires.items()):
        b = min((b for b in blocks if b["id"] == aid and abs(b["fire"] - fire) <= SAME), key=lambda b: abs(b["fire"] - fire), default=None)
        if not b:
            b = {"id": aid, "fire": fire, "verdict": "absent", "steps": [], "missing": [], "notes": [], "phones": []}
            blocks.append(b)
        b["phones"].append(_phone_part(src, steps, fire, now, max((r["ms"] for r in rows if r["step"] == "synced" and r["src"] == src), default=0)))
    for b in blocks:
        if b["verdict"] != "phone" or b["phones"]:
            continue
        if not synced:
            b["notes"].append("no phone's trail has reached this PC: it cannot say whether the phone rang")
        elif max(synced) < b["fire"] + MIN:
            b["notes"].append(f"no line from the phone, which last sent its trail before that ({_at(max(synced))}): it has been off, offline or"
                              " without Aimon since, or its lines are still to come")
        else:
            b["notes"].append(f"the phone sent its trail after that ({_at(max(synced))}) and has no line of this alarm: it was not armed there,"
                              " or the line was lost")
    blocks.sort(key=lambda b: (b["fire"], b["id"]))


def report(rows, now):
    """[{id, fire, verdict, steps, missing, notes}], the oldest time first. The first field orders the lines, not their place in the
    file: they come from several processes and threads."""
    rows = sorted(rows, key=lambda r: r["ms"])
    phones, rows = [r for r in rows if _is_phone(r)], [r for r in rows if not _is_phone(r)]   # two clocks: never in one order
    fires = {}
    for r in rows:
        if r["fire"]:
            fires.setdefault((r["fire"], r["id"]), []).append(r)
    out = []
    for (fire, aid), steps in sorted(fires.items()):
        verdict = _verdict(steps, fire, now)
        missing, notes = _missing(steps, verdict), []
        armed = [s for s in steps if s["step"] == "armed"]
        if armed and armed[-1]["detail"].get("task") == "failed":
            notes.append("the Windows wake-up task failed to set: a PC without Aimon running would not ring")
        if armed and armed[-1]["detail"].get("wake") == "0":
            notes.append("waking the PC for alarms was off")
        if verdict == "phone" and not any(s["step"] == "phone" for s in steps):
            notes.append("Aimon did not see its time here, or saw it over a minute late: a PC that is away leaves it to the phone")
        if verdict in ("no-awake", "late") or verdict == "phone" and not any(s["step"] == "phone" for s in steps):
            why = _went(rows, fire)
            notes.append(f"before it: {_at(why['ms'])} {why['step']}, {GOES[why['step']]}" if why
                         else "no line says the PC went off or to sleep before it (no proof that it was awake: with Modern Standby Windows"
                         " may not tell programs of a sleep)")
            nxt = next((r for r in rows if r["ms"] > fire), None)
            if nxt and verdict == "no-awake":
                notes.append(f"the first line after it: {_at(nxt['ms'])} {nxt['step']}")
        if verdict in ("no-end", "ringing"):
            nxt = next((r for r in rows if r["ms"] > steps[-1]["ms"] and r["step"] in GOES), None)
            if nxt:
                notes.append(f"after it: {_at(nxt['ms'])} {nxt['step']}, {GOES[nxt['step']]}")
        out.append({"id": aid, "fire": fire, "verdict": verdict, "steps": steps, "missing": missing, "notes": notes})
    _add_phones(out, phones, now)
    return out


def _at(ms, day=True):
    return time.strftime("%m-%d %H:%M:%S" if day else "%H:%M:%S", time.localtime(ms / 1000))


def _lines(b):
    """A block's steps, a missing one in its place, then its notes."""
    out = []
    rank = {c: i for i, c in enumerate(CHAIN)}
    gone = list(b["missing"])
    for s in b["steps"]:
        while gone and s["step"] in rank and rank[gone[0]] < rank[s["step"]]:
            out.append(f"  {'?':>14}  {gone.pop(0):<9} NO LINE")
        detail = "" if s["text"] == "-" else s["text"]
        out.append(f"  {_at(s['ms'])}  {s['step']:<9} {detail} [{s['src']}]")
    out += [f"  {'?':>14}  {g:<9} NO LINE" for g in gone]
    return out + [f"  note: {n}" for n in b["notes"]]


def text(blocks):
    out = []
    for b in blocks:
        when = time.strftime("%Y-%m-%d %H:%M", time.localtime(b["fire"] / 1000))
        out.append(f"{when}  {b['id']}  {b['verdict']}: {SAYS[b['verdict']]}")
        out += _lines(b)
        for p in b["phones"]:
            out.append(f"  on the {p['src'].replace(':', ' ')}: {p['verdict']}: {PHONE_SAYS.get(p['verdict'], SAYS[p['verdict']])}")
            out += _lines(p)
        out.append("")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description="Which step did each alarm get to, on this PC and on the phone?")
    ap.add_argument("--file", default=default_path())
    ap.add_argument("--now", type=int, default=int(time.time() * 1000), help="ms UTC (tests)")
    ap.add_argument("--days", type=float, default=1, help="how far back (default 1)")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    blocks = [b for b in report(read(a.file), a.now) if b["fire"] >= a.now - a.days * DAY]
    print(text(blocks) if blocks else f"No alarm in the last {a.days:g} day(s) in {a.file}")


if __name__ == "__main__":
    main()
