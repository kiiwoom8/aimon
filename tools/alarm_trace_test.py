"""tools/alarm_trace.py, the morning-after reader of the alarm trail: a made clock, made lines, no alarm, sound or sleep.

    python -X utf8 tools/alarm_trace_test.py

A line: <ms UTC> <local time> <src> <step> <id or -> <fire ms or 0> <detail>, tab separated, LF."""
import contextlib
import io
import os
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import alarm_trace  # noqa: E402

FIRE = 1_800_000_000_000
LATER = FIRE + 3_600_000   # "the morning after"
MIN = 60_000


def line(ms, step, detail="-", src="aimon", aid="a1", fire=FIRE):
    local = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(ms / 1000))
    return "\t".join([str(ms), local, src, step, aid, str(fire), detail]) + "\n"


def normal():
    """An alarm that rang and was stopped, one line a step."""
    return {
        "armed": line(FIRE - 8 * 60 * MIN, "armed", "task=ok wake=1"),
        "awake": line(FIRE + 200, "awake", "late=200"),
        "sound": line(FIRE + 400, "sound", "ok=1 kind=tone"),
        "volume": line(FIRE + 600, "volume", "pct=60 mute=0"),
        "end": line(FIRE + 30_000, "end", "act=stop"),
    }


def phone(src="phone", synced=LATER - MIN):
    """The same alarm on the phone, and when it last sent its trail."""
    return {
        "armed": line(FIRE - 8 * 60 * MIN, "armed", "exact=1", src=src),
        "awake": line(FIRE + 300, "awake", "late=300", src=src),
        "sound": line(FIRE + 900, "sound", "ok=1 kind=default hard=0", src=src),
        "volume": line(FIRE + 900, "volume", "pct=80 mute=0 dnd=1", src=src),
        "end": line(FIRE + 40_000, "end", "act=stop", src=src),
        "synced": line(synced, "synced", src=src, aid="-", fire=0),
    }


def other(ms, step, detail="-", src="me"):
    return line(ms, step, detail, src=src, aid="-", fire=0)


class Files(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = os.path.join(tmp.name, "alarm-trace.log")

    def write(self, lines, path=None):
        with open(path or self.path, "wb") as f:
            f.write("".join(lines).encode("utf-8"))

    def blocks(self, lines, now=LATER):
        self.write(lines)
        return alarm_trace.report(alarm_trace.read(self.path), now)

    def verdict(self, lines, now=LATER):
        got = self.blocks(lines, now)
        self.assertEqual([(b["id"], int(b["fire"])) for b in got], [("a1", FIRE)], got)
        return got[0]["verdict"]

    def text(self, lines, now=LATER):
        """What the person reads."""
        self.write(lines)
        r = subprocess.run([sys.executable, "-X", "utf8", os.path.join(HERE, "alarm_trace.py"), "--file", self.path,
                            "--now", str(now), "--days", "1"], capture_output=True, text=True, encoding="utf-8", timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout


class Reader(Files):
    def test_a_normal_alarm_is_ok_and_shows_every_step(self):
        lines = list(normal().values())
        self.assertEqual(self.verdict(lines), "ok")
        out = self.text(lines)
        for step in normal():
            self.assertIn(step, out)

    def test_snooze_and_stopped_elsewhere_are_ok(self):
        for act in ("snooze", "elsewhere"):
            n = normal()
            n["end"] = line(FIRE + 30_000, "end", "act=" + act)
            self.assertEqual(self.verdict(list(n.values())), "ok", act)

    def test_every_step_removed_in_turn_shows(self):
        lines = list(normal().values())
        self.assertEqual(self.blocks(lines)[0]["missing"], [])
        self.assertNotIn("MISSING", self.text(lines))
        for gone in normal():
            n = normal()
            del n[gone]
            with self.subTest(gone=gone):
                self.assertEqual(self.blocks(list(n.values()))[0]["missing"], [gone])
                self.assertRegex(self.text(list(n.values())), gone + r"\s+MISSING")

    def test_every_step_after_a_missed_wake_up_is_missing(self):
        got = self.blocks([normal()["armed"]])[0]
        self.assertEqual((got["verdict"], got["missing"], got["later"]), ("no-awake", ["awake", "sound", "volume", "end"], []))
        for step in got["missing"]:
            self.assertRegex(self.text([normal()["armed"]]), step + r"\s+MISSING")

    def test_a_step_is_not_missing_before_its_time(self):
        armed = [normal()["armed"]]
        for now, gone in ((FIRE - MIN, []), (FIRE + MIN, []), (FIRE + 2 * MIN, ["awake", "sound", "volume"]),
                          (FIRE + 7 * MIN, ["awake", "sound", "volume", "end"])):
            with self.subTest(after=now - FIRE):
                got = self.blocks(armed, now)[0]
                self.assertEqual(got["missing"], gone)
                self.assertEqual(got["missing"] + got["later"], ["awake", "sound", "volume", "end"])
        self.assertIn("not due yet: awake, sound, volume, end", self.text(armed, FIRE - MIN))
        ringing = [normal()[k] for k in ("armed", "awake", "sound", "volume")]
        got = self.blocks(ringing, FIRE + MIN)[0]
        self.assertEqual((got["missing"], got["later"]), ([], ["end"]))

    def test_a_pc_asleep_at_its_time_misses_its_resume(self):
        armed, sleep = normal()["armed"], other(FIRE - 60 * MIN, "suspend", src="me")
        got = self.blocks([armed, sleep])[0]
        self.assertEqual(got["missing"], ["resume", "awake", "sound", "volume", "end"])
        self.assertRegex(self.text([armed, sleep]), r"resume\s+MISSING")
        for lines in ([armed, sleep, other(FIRE - 5000, "resume")],            # it woke for the alarm
                      [armed, sleep, other(FIRE + 5000, "resume", src="aimon")],
                      [armed, other(FIRE - 60 * MIN, "poweroff", "sec=60")],   # off, not asleep: nothing resumes
                      [line(FIRE - 8 * 60 * MIN, "armed", "task=ok wake=0"), sleep],   # no wake-up was asked for
                      [*normal().values(), sleep]):
            with self.subTest(lines=lines):
                self.assertNotIn("resume", self.blocks(lines)[0]["missing"])

    def test_no_sound_line_or_a_failed_sound(self):
        n = normal()
        del n["sound"], n["volume"], n["end"]
        self.assertEqual(self.verdict(list(n.values())), "no-sound")
        n = normal()
        n["sound"] = line(FIRE + 400, "sound", "ok=0 kind=default")
        self.assertEqual(self.verdict(list(n.values())), "no-sound")

    def test_a_sound_that_worked_on_a_second_try_counts(self):
        n = normal()
        n["failed"] = line(FIRE + 300, "sound", "ok=0 kind=tone")
        self.assertEqual(self.verdict(list(n.values())), "ok")

    def test_no_end_only_after_the_ring_is_over(self):
        n = normal()
        del n["end"]
        self.assertEqual(self.verdict(list(n.values()), now=FIRE + 30 * MIN), "no-end")
        self.assertNotEqual(self.verdict(list(n.values()), now=FIRE + 1 * MIN), "no-end")

    def test_auto_and_missed_are_unanswered(self):
        for act in ("auto", "missed"):
            n = normal()
            n["end"] = line(FIRE + 3 * MIN, "end", "act=" + act)
            self.assertEqual(self.verdict(list(n.values())), "unanswered", act)

    def test_muted_and_zero_volume(self):
        for detail in ("pct=60 mute=1", "pct=0 mute=0"):
            n = normal()
            n["volume"] = line(FIRE + 600, "volume", detail)
            self.assertEqual(self.verdict(list(n.values())), "muted", detail)

    def test_late(self):
        n = normal()
        n["awake"] = line(FIRE + 9 * MIN, "awake", "late=%d" % (9 * MIN))
        n["sound"] = line(FIRE + 9 * MIN + 200, "sound", "ok=1 kind=tone")
        n["volume"] = line(FIRE + 9 * MIN + 400, "volume", "pct=60 mute=0")
        n["end"] = line(FIRE + 9 * MIN + 30_000, "end", "act=stop")
        self.assertEqual(self.verdict(list(n.values())), "late")

    def test_not_due_yet_is_waiting(self):
        self.assertEqual(self.verdict([normal()["armed"]], now=FIRE - MIN), "waiting")

    def test_armed_and_nothing_after_is_no_awake(self):
        self.assertEqual(self.verdict([normal()["armed"]]), "no-awake")

    def test_no_awake_names_the_power_off_before_it(self):
        for step, detail in (("poweroff", "sec=60"), ("shutdown", "-"), ("suspend", "-")):
            with self.subTest(step=step):
                lines = [normal()["armed"], other(FIRE - 60 * MIN, step, detail)]
                self.assertEqual(self.verdict(lines), "no-awake")
                self.assertIn(step, self.text(lines))

    def test_armed_only_is_the_phones_when_only_the_phone_could_have_rung(self):
        for detail, want in (("dev=auto phone=1", "phone"), ("dev=auto phone=0", "no-awake"),
                             ("dev=pc phone=1", "no-awake"), ("dev=all phone=1", "no-awake")):
            with self.subTest(detail=detail):
                armed = line(FIRE - 60 * MIN, "armed", "task=ok wake=1 " + detail)
                self.assertEqual(self.verdict([armed]), want)

    def test_disarmed_is_off_and_left_to_the_phone_is_phone(self):
        lines = [normal()["armed"], line(FIRE - 60 * MIN, "disarmed", "why=list")]
        self.assertEqual(self.verdict(lines), "off")
        lines = [normal()["armed"], line(FIRE, "phone")]
        self.assertEqual(self.verdict(lines), "phone")

    def test_a_failed_task_is_shown_beside_the_verdict(self):
        n = normal()
        n["armed"] = line(FIRE - 60 * MIN, "armed", "task=failed wake=1")
        self.assertIn("failed", self.text(list(n.values())))

    def test_a_rung_alarm_with_no_armed_line_says_so(self):
        n = normal()
        del n["armed"]
        self.assertIn("armed", self.text(list(n.values())))

    def test_gone_from_the_list_before_it_rang_is_not_ok(self):
        lines = [normal()["armed"], normal()["awake"], line(FIRE + 20_000, "end", "act=dropped")]
        self.assertNotIn(self.verdict(lines), ("ok", "waiting", "off"))
        self.assertIn("dropped", self.text(lines))

    def test_too_late_to_ring_is_not_ok(self):
        lines = [normal()["armed"], line(FIRE + 90 * MIN, "awake", "late=%d" % (90 * MIN)),
                 line(FIRE + 90 * MIN + 5, "end", "act=missed late=%d" % (90 * MIN))]
        self.assertIn(self.verdict(lines, now=FIRE + 3 * 3_600_000), ("late", "unanswered", "no-sound"))

    def test_quit_while_ringing_is_cut_unless_it_rang_again(self):
        n = normal()
        n["end"] = line(FIRE + 30_000, "end", "act=quit")
        self.assertEqual(self.verdict(list(n.values())), "cut")
        more = list(n.values()) + [line(FIRE + 40_000, "sound", "ok=1 kind=tone", src="guard"),
                                   line(FIRE + 60_000, "end", "act=stop", src="guard")]   # the last end counts
        self.assertEqual(self.verdict(more), "ok")

    def test_an_alarm_that_waited_for_another_is_not_late(self):
        n = normal()
        n["awake"] = line(FIRE + 70_000, "awake", "late=70000 busy=1")
        n["sound"] = line(FIRE + 3 * MIN, "sound", "ok=1 kind=tone")
        n["volume"] = line(FIRE + 3 * MIN + 200, "volume", "pct=60 mute=0")
        n["end"] = line(FIRE + 4 * MIN, "end", "act=stop")
        self.assertEqual(self.verdict(list(n.values())), "ok")

    def test_a_hard_alarm_still_ringing_is_not_no_end(self):
        n = normal()
        del n["end"]
        n["sound"] = line(FIRE + 400, "sound", "ok=1 kind=tone hard=1")
        self.assertEqual(self.verdict(list(n.values()), now=FIRE + 30 * MIN), "ringing")

    def test_a_hard_alarm_moved_to_a_newer_fire_is_no_failure(self):
        n = normal()
        n["sound"] = line(FIRE + 400, "sound", "ok=1 kind=tone hard=1")
        n["end"] = line(FIRE + 5 * MIN, "end", "act=moved")
        later = FIRE + 5 * MIN
        lines = list(n.values()) + [line(later, "sound", "ok=1 kind=tone hard=1", fire=later),
                                    line(later + 30_000, "end", "act=stop", fire=later)]
        got = {int(b["fire"]): b["verdict"] for b in self.blocks(lines)}
        self.assertIn(got[FIRE], ("ok", "moved"))
        self.assertEqual(got[later], "ok")

    def test_ringing_again_after_a_stop(self):
        """The server can refuse a stop, and the same fire rings again: the earlier end does not close it."""
        again = FIRE + 2 * MIN
        lines = list(normal().values()) + [line(again, "awake", "late=%d" % (2 * MIN)),
                                           line(again + 200, "sound", "ok=1 kind=tone")]
        self.assertEqual(self.verdict(lines, now=again + 4 * MIN), "ringing")
        self.assertEqual(self.verdict(lines, now=again + 10 * MIN), "no-end")

    def test_lines_out_of_time_order(self):
        """Writers are separate processes and threads: the ms field orders the lines, not their place in the file."""
        n = normal()
        self.assertEqual(self.verdict(list(reversed(list(n.values())))), "ok")
        n["end"] = line(FIRE + 30_000, "end", "act=stop")
        early = line(FIRE + 10_000, "end", "act=quit")   # written after the stop, happened before it
        self.assertEqual(self.verdict(list(n.values()) + [early]), "ok")

    def test_two_alarms_are_two_blocks(self):
        lines = list(normal().values()) + [line(FIRE - MIN, "armed", "task=ok wake=1", aid="b2", fire=FIRE + 5 * MIN)]
        got = {b["id"]: b["verdict"] for b in self.blocks(lines)}
        self.assertEqual(got, {"a1": "ok", "b2": "no-awake"})

    def test_torn_and_broken_lines_are_skipped(self):
        n = list(normal().values())
        lines = n[:2] + ["garbage\n", "\t\t\n", "x\ty\taimon\tend\ta1\t%d\tact=stop\n" % FIRE] + n[2:]
        lines.append(line(FIRE + 40_000, "end", "act=missed")[:25])   # the write was cut short
        self.assertEqual(self.verdict(lines), "ok")

    def test_the_rotated_file_is_read_first(self):
        n = normal()
        self.write([n.pop("armed"), n.pop("awake")], self.path + ".1")
        self.assertEqual(self.verdict(list(n.values())), "ok")
        self.assertEqual([r for r in alarm_trace.read(self.path)].__len__(), 5)

    def test_no_file_is_nothing_not_an_error(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(list(alarm_trace.read(self.path)), [])


class Phone(Files):
    """The phone's trail (alarm-trace.log.phone) read beside the PC's: a made clock and made lines."""
    LEFT = [line(FIRE - 8 * 60 * MIN, "armed", "task=ok wake=1 dev=auto phone=1"), line(FIRE + 200, "awake", "late=200"),
            line(FIRE + 210, "phone")]   # the PC's: left to the phone

    def both(self, pc, ph, now=LATER):
        self.write(pc)
        self.write(ph, self.path + ".phone")
        return alarm_trace.report(alarm_trace.read(self.path), now)

    def part(self, ph, now=LATER):
        got = self.both(self.LEFT, list(ph.values()), now)
        self.assertEqual([(b["id"], b["fire"], b["verdict"]) for b in got], [("a1", FIRE, "phone")])
        self.assertEqual(len(got[0]["phones"]), 1)
        return got[0]["phones"][0]

    def test_a_ring_on_the_phone_shows_under_the_pcs(self):
        self.assertEqual((self.part(phone())["verdict"], self.part(phone())["missing"]), ("ok", []))
        out = self.text(self.LEFT)
        self.assertIn("on the phone: ok", out)
        self.assertIn("[phone]", out)
        self.assertNotIn("MISSING", out)

    def test_every_phone_step_removed_in_turn_shows(self):
        for gone in ("armed", "awake", "sound", "volume", "end"):
            p = phone()
            del p[gone]
            with self.subTest(gone=gone):
                self.assertEqual(self.part(p)["missing"], [gone])
                self.assertRegex(self.text(self.LEFT), gone + r"\s+MISSING")

    def test_each_break_has_its_verdict(self):
        cases = {
            "no-awake": {"awake": None, "sound": None, "volume": None, "end": None},
            "no-sound": {"sound": ("ok=0 kind=default", 900), "volume": None, "end": None},
            "no-end": {"end": None},
            "late": {"awake": ("late=%d" % (9 * MIN), 9 * MIN)},
            "unanswered": {"end": ("act=auto", 3 * MIN)},
            "cut": {"end": ("act=quit", 5000)},
        }
        for want, change in cases.items():
            p = phone()
            for step, new in change.items():
                if new is None:
                    del p[step]
                else:
                    p[step] = line(FIRE + new[1], step, new[0], src="phone")
            with self.subTest(want=want):
                self.assertEqual(self.part(p)["verdict"], want)

    def test_muted_on_the_phone(self):
        for detail in ("pct=0 mute=0 dnd=1", "pct=80 mute=1 dnd=1", "pct=80 mute=0 dnd=3"):
            p = phone()
            p["volume"] = line(FIRE + 900, "volume", detail, src="phone")
            self.assertEqual(self.part(p)["verdict"], "muted", detail)

    def test_found_out_later_by_the_phone_is_not_a_ring(self):
        p = phone()
        del p["awake"], p["sound"], p["volume"]
        p["end"] = line(FIRE + 40 * MIN, "end", "act=missed", src="phone")
        got = self.part(p)
        self.assertEqual((got["verdict"], got["missing"][0]), ("no-awake", "awake"))

    def test_skipped_says_why(self):
        p = phone()
        del p["sound"], p["volume"], p["end"]
        p["skip"] = line(FIRE + 310, "skip", "why=gone", src="phone")
        got = self.part(p)
        self.assertEqual((got["verdict"], got["missing"]), ("skipped", []))
        self.assertIn("no longer on the phone's list", " ".join(got["notes"]))

    def test_lines_not_sent_yet_are_not_a_broken_step(self):
        p = phone(synced=FIRE - 60 * MIN)
        del p["awake"], p["sound"], p["volume"], p["end"]
        got = self.part(p)
        self.assertEqual((got["verdict"], got["missing"]), ("unsent", []))

    def test_a_phone_that_was_to_ring_and_sent_no_line_of_it(self):
        pc = [line(FIRE - 8 * 60 * MIN, "armed", "task=ok wake=1 dev=auto phone=1"), *[normal()[k] for k in ("awake", "sound", "volume", "end")]]
        got = self.both(pc, [phone()["synced"]])[0]   # rang here all the same: the phone's silence still shows
        self.assertEqual((got["verdict"], got["missing"]), ("ok", []))
        self.assertEqual(got["phones"][0]["missing"], ["armed", "awake", "sound", "volume", "end"])
        self.assertRegex(self.text(pc), r"on the phone: absent[\s\S]*awake\s+MISSING")
        got = self.both(pc, [phone(synced=FIRE - 60 * MIN)["synced"]])[0]   # not sent since: not known, so not missing
        self.assertEqual(got["phones"], [])
        got = self.both([line(FIRE - 60 * MIN, "armed", "task=ok wake=1 dev=pc phone=1"), *pc[1:]], [phone()["synced"]])[0]
        self.assertEqual((got["phones"], got["notes"]), ([], []))

    def test_no_line_of_it_from_the_phone(self):
        for ph, want in (([], "no phone's trail has reached this PC"), ([phone(synced=FIRE - 60 * MIN)["synced"]], "last sent its trail before that"),
                         ([phone()["synced"]], "not armed there")):
            with self.subTest(want=want):
                got = self.both(self.LEFT, ph)
                self.assertEqual([p["steps"] for p in got[0]["phones"] if p["steps"]], [])
                self.assertEqual(len(got[0]["phones"]), 1 if want == "not armed there" else 0)
                self.assertIn(want, " ".join(got[0]["notes"]))

    def test_a_pc_with_no_line_and_two_phones(self):
        got = self.both([], [*phone("phone:aaa").values(), *phone("phone:bbb").values()])
        self.assertEqual([(b["verdict"], [p["src"] for p in b["phones"]]) for b in got], [("absent", ["phone:aaa", "phone:bbb"])])
        self.assertIn("on the phone aaa: ok", self.text([]))

    def test_the_same_time_a_few_seconds_apart_is_one_alarm(self):
        p = [x.replace(str(FIRE), str(FIRE + 4000)) for x in phone().values()]
        self.assertEqual(len(self.both(self.LEFT, p)), 1)

    def test_the_phones_lines_change_no_pc_verdict(self):
        p = phone()
        p["awake"] = line(FIRE + 9 * MIN, "awake", "late=540000", src="phone")
        got = self.both(list(normal().values()), list(p.values()))
        self.assertEqual((got[0]["verdict"], got[0]["phones"][0]["verdict"]), ("ok", "late"))


if __name__ == "__main__":
    unittest.main()
