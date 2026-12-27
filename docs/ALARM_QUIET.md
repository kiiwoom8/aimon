# Turning alarms off for a while: the 30 improvements

One order (2026-12-27): turning an alarm off for today was too slow; do it as the major alarm apps do. This page is the
contract between the server, the phone, the PC and the web page, and the list of what each shows.

## States of a repeating alarm

| State | Call | View | Ends |
|---|---|---|---|
| 오늘만 끄기 (one ring) | `alarmSet {id, patch:{skipNext:1, skipAt:<ms>}}` | `skips` = every ring left out (`skip` = the nearest), gone from `fires` | when the ring's time passes |
| 기간 정해 끄기 (this alarm) | `alarmSet {id, tz, patch:{pauseTo:'YYYY-MM-DD'}}` | `pause` = end ms, `base` = its rings without the pause | 0:00 of that day, the first day it rings again |
| 모든 알람 끄기 | `alarmOff {on:1, to:'YYYY-MM-DD', tz}` (no `to` = today) | `view.off` = end ms, `base` on each alarm | the same |
| 계속 끄기 | `alarmSet {patch:{on:0}}` | `on` 0 | by hand |

- 되돌리기 / 다시 켜기: `skipNext:0` (with `skipAt` = that ring only, without = all of them), `pauseTo:''`, `alarmOff {on:0}`, `on:1`. Never undo a skip with `on:1`.
- A one-time alarm is turned off with the same `skipNext:1, skipAt:<its at>`: it goes `on:0`. Its 되돌리기 is `skipNext:0` too, and only while its time is ahead
  (`stale` after it: it must never ring on another day by an undo). The switch (`on:1`) sets the next such time.
- Several rings may be left out one after another, at most 16 (then `stale`: more than that is a pause). A skip outlives a pause, an all-off window and the
  공휴일 switch: 다시 켜기 brings back what that window held, not the ring left out by hand.
- **Every quiet call carries `w`, the press time in server ms** (`now + offset`); `alarmSet {on}` may. The server counts from it: 끄기 pressed at 6:59 and sent at 7:02 turns
  off the 7:00 ring. The last press wins across devices, and a change pressed before a newer edit of the alarm is `stale`.
- `skipAt` is the ring the user saw (the first of `fires` that is ahead and is no 다시 알림). The ring moved on: `stored:false, reason:'stale'`, nothing changed.
- A date is always the first day it rings again; words say "1/4 (월)부터 다시 울려요", never "until 1/4". 3일 = today + 3, 1주 = today + 7, 내일까지 = today + 2; at most 92 days ahead.
- `alarmOff {on:1}` without `to` (오늘 끄기) never shortens a longer window that is open; the answer then names that window's end. A named `to` does.
- An alarm added or switched on while all alarms are off stays silent too. Its save notice says so (`AQ_OFF_BAR`, with 다시 켜기) and so does its row
  (the line only: 다시 켜기 turns every alarm on, so it stands once, on the bar above the list, never on a row).
- `fires` always holds the next 16 rings after every quiet window, so a device that is offline when a window ends still rings.
- A skip or a pause never moves the account's time zone. A new time, new days or a switch on ends a skip and a pause.
- Snooze: `alarmDone {act:'snooze', mins:5|10|15|30}`; no `mins` = the alarm's own. A waiting 다시 알림 is turned off with `alarmDone {at:<snooze>, act:'stop'}`.
- `pre` (minutes of the notice before the ring) may be 0, 15, 30, 60, 120.
- Hard alarms (`hard` 1, 2): every quiet choice before the ring is allowed; while one rings only the slide or the sums stop it, and the volume key does nothing.
  Its waiting 다시 알림 notice has no 지금 끄기, for the same reason.

## The phone's side (`Alarms.java`)

`Alarms.quiet(ctx, fn, arg)` with `skipArg(id, at)`, `unskipArg(id, at)` (`at` 0 = all), `pauseArg(id, to)`, `offArg(to)`, `offArg(on)`, `onArg(id, on)` (it adds `w`): the kept view changes, AlarmManager is set
and the open list is redrawn at once, offline too; the call waits in the outbox. `dayKey(now, plus)`, `dayStart(key, offset)`, `nextAlarm(view, now)`,
`nextRegular(item, offset, now)`, `complete(ctx, id, at, act, mission, mins)`. Items carry `pause`, `base`, `off`, `skips`, `skip`, `snooze`;
`item.skipped(at)` asks about one ring. While a window is open `base` is the whole list, also once it has run out; the rings are then worked out from the time and the days.

## The list

Who: S server, P phone, C PC, W web page. Texts are the rows `AQ_*` (phone), `T_AQ_*` (PC) and the same Korean in `i18n.html`.

| # | Improvement | Where | Checked by (alarm30 at 935a9fd) |
|---|---|---|---|
| 1 | One touch on a repeating alarm's row turns off just its next ring | P C W | server `alarms_test` skip; phone `skipOneRing`, `skipPressedAfterItsRingIsStaleAndTomorrowStays` (d060309); PC `alarm_test` skip |
| 2 | The button names the real day: 오늘만 / 내일만 / 수요일만 끄기 | P C W | partial: phone JVM `dayButtonNamesTheRing` (passes); androidTest `ClockSheetTest.theOneTouchButtonNamesTheDayOfTheRing` (first run in CI, not passed); PC and web button text not tested |
| 3 | An undo bar at once, saying what rings next | P C W | partial: PC unskip check; PC pause undo sends `pauseTo:""` (`clock_preview`); the bar's words not tested |
| 4 | The row shows the ring left out struck through, the next ring and 되돌리기 until that time passes | P C W | partial: androidTest `ClockSheetTest.leftOutRingsAreStruckThroughEachWithUndo` (first run in CI, not passed); PC and web rows not tested |
| 5 | Switching a repeating alarm off asks: just this day / some days / keep it off | P C W | open |
| 6 | One alarm off for 3 days, a week or until a picked date; it comes back by itself | S P C W | server pause checks; phone `pauseHoldsRingsUntilTheDay`; PC `clock_preview` picked day sends `pauseTo` alone, with `w` |
| 7 | A paused row says from which day and time it rings again, with 다시 켜기 (its switch does the same) | P C W | partial: server pause checks; PC `clock_preview` shows the row off and 다시 켜기 sends `pauseTo:""`; androidTest `ClockSheetTest.aPausedRowSaysWhenItRingsAgain` (first run in CI, not passed); web row not tested |
| 8 | All alarms off for today, through tomorrow, 3 days, a week or until a date | S P C W | server all-off checks; phone `allOffThenBackOn`, `offWithNoDateEndsAtMidnight`, `newAlarmWhileAllOffRingsAfterTheOff`, `newAlarmAfterAllOffComesBackWithTheRest` (d060309); PC `alarm_test` offday |
| 9 | The all-off bar names the first ring after it | P C W | partial: androidTest `ClockSheetTest.theAllOffBarNamesTheFirstRingAfterIt` (first run in CI, not passed); PC and web not tested |
| 10 | A headline at the top: the next alarm and the time left | P C W | partial: phone JVM `headlineTimeLeftSkipsTheRingLeftOut` (passes); androidTest `ClockSheetTest.headlinePresetsHolidaysAndTouchSizes` (first run in CI, not passed); PC `clock_preview` one headline button; web not tested |
| 11 | 끄기 on the headline turns off just that ring | P C W | open |
| 12 | Every one of these works offline on the phone and is sent later | P | phone `offlineQuietChangeKeepsTheRingAfter` |
| 13 | A long pause never empties the ring list: the ring after it is always set | S P | phone `pauseLongerThanTheBaseListThenBackStillRings` |
| 14 | The notice before a ring: a button that names the day, and what rings next if it is used | P C | open |
| 15 | The notice can come 2 hours before | S P C W | open: 2 h option not tested |
| 16 | The answer to 오늘 끄기 names the first ring after it, and its 되돌리기 stays until the alarms are back (PC: the card a minute, then 다시 켜기 on the window's bar) | P C | partial: PC skip answer only |
| 17 | While 다시 알림 waits: a notice "7:10에 다시 울려요" with 지금 끄기 | P C | open |
| 18 | The 놓친 알람 notice names the next ring | P | open |
| 19 | 다시 알림 for 5, 10, 15 or 30 minutes, picked at the ring | S P C W | server `mins` checks |
| 20 | After 끄기, one touch turns off today's other alarms too | P C | PC `alarm_test` (8bf103a, on alarm30); phone half open |
| 21 | After 끄기 it says when the next alarm rings | P C | PC `alarm_test` (8bf103a, on alarm30) |
| 22 | The volume key is 다시 알림 on the ringing screen (not a hard alarm) | P | open |
| 23 | A quick-settings tile: today's alarms off / back on | P | open |
| 24 | Long press on the app icon: 알람, 오늘 알람 끄기 | P | open |
| 25 | A warning bar when the phone cannot ring (notifications, exact time, lock screen), one touch to the setting | P | open |
| 26 | Day presets 매일 / 평일 / 주말 | P C W | partial: phone JVM `presetsNameTheDays` (passes); androidTest `ClockSheetTest.headlinePresetsHolidaysAndTouchSizes` (first run in CI, not passed); PC and web not tested |
| 27 | 공휴일에는 울리지 않기 in the phone's and the PC's editor (the web page had it) | P C | partial: androidTest `ClockSheetTest.headlinePresetsHolidaysAndTouchSizes` (phone, first run in CI, not passed); PC editor not tested |
| 28 | Long press or right click on a row: a menu with every choice, 복사 and 삭제 | P C W | partial: PC `clock_preview` a menu closed with no choice changes nothing; the choices and web not tested |
| 29 | Every new control is read out by a screen reader, reached by keyboard on PC and web, and at least 48 dp on the phone | P C W | partial: phone androidTest `ClockSheetTest.headlinePresetsHolidaysAndTouchSizes` (48 dp, first run in CI, not passed); PC `clock_preview` Tab focus; screen reader and web not tested |
| 30 | On a trip, turning one ring off no longer moves every alarm to the local time zone | S | server zone checks (midnight/zones section); phone none |
