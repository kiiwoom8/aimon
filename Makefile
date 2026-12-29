CC = gcc
WINDRES ?= windres
# EXTRA_CFLAGS=-DAIMON_STORE builds the Microsoft Store flavour: no self-update (update.c; docs/LAUNCH.md)
CFLAGS = -Wall -Wextra -O2 -std=gnu11 $(EXTRA_CFLAGS)
LDFLAGS = -mwindows -lgdi32 -luser32 -lshell32 -ladvapi32 -lwtsapi32 -lwinmm -lole32 -loleaut32 -luuid -lcomdlg32 -lwininet -lgdiplus
SRCS = main.c config.c input.c hint.c tray.c uia.c snippet.c update.c shutdown.c touchpad.c zoom.c secretary.c secretary_motion.c tailmon_core.c zsync.c tailmon_presence.c aimon_net.c aimon_pair.c recorder.c aimon_packs.c aimon_widget.c aimon_report.c aimon_parcel.c aimon_handoff.c aimon_snap.c aimon_text.c aimon_notes.c aimon_cal.c aimon_calrem.c aimon_empty.c
SRCS += aimon_alarm.c aimon_alarm_guard.c aimon_alarm_owner.c aimon_alarm_ring.c aimon_alarm_sched.c aimon_alarm_trace.c aimon_tone.c aimon_clock.c aimon_aware.c aimon_web.c notice.c scrollmark.c stuck.c zlinks.c snip.c
OBJS = $(SRCS:.c=.o)
# Every module but main.c and secretary.c, for the tests and previews that link them. Defined here, above its first use: make
# expands a rule's prerequisites as it reads the rule, so a later definition left the alarm, calrem, snip and zlinks tests
# with no object prerequisites, and `make -j` linked them with stale objects (2026-12-13: alarm_test crashed in ring_sub).
BUBBLE_PREVIEW_OBJS = $(filter-out main.o secretary.o,$(OBJS))
RESOBJ = vim.res.o
TAILMON_ASSETS = assets/species/nyamo/pack/nyamo.vtm assets/species/nyamo/pack/nyamo.clips assets/effects/teleport/teleport.png assets/effects/evolve/evolve.png assets/webview2/WebView2Loader.dll
TARGET = Aimon.exe
# The build's commit time for the silent update (update.c): a local build is never replaced by an older release.
BUILD_TIME := $(shell git log -1 --format=%ct)
STAMP = -DAIMON_BUILD_TIME=$(if $(BUILD_TIME),$(BUILD_TIME),0)

all: $(TARGET)

$(TARGET): $(OBJS) $(RESOBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(RESOBJ) $(LDFLAGS)

%.o: %.c common.h aimon_text.h aimon_theme.h aimon_empty.h
	$(CC) $(CFLAGS) -c -o $@ $<

hint.o: labelbox.h
input.o: popupkind.h latescroll.h keyhold.h autoalt.h
config.o: keyhold.h
uia.o: visscan.h scrollpick.h autoalt.h
tray.o update.o zsync.o aimon_net.o: version.h

# update.o carries the commit time: rebuilt every time so a new commit is never stamped with an old one
update.o: update.c common.h version.h FORCE
	$(CC) $(CFLAGS) $(STAMP) -c -o $@ $<

.PHONY: FORCE
FORCE:
aimon_alarm_owner.o: aimon_alarm_owner.h
aimon_notes.o: aimon_draw.h aimon_cal.h
aimon_cal.o: aimon_draw.h aimon_cal.h
aimon_handoff.o: aimon_handoff.h
secretary.o secretary_motion.o tailmon_core.o: tailmon_core.h
secretary.o secretary_motion.o: secretary_motion.h
secretary.o: assets/tailmon/handoffs/table.h
secretary.o aimon_aware.o: aimon_aware.h

vim.res.o: vim.rc vim.manifest vim.ico version.h $(TAILMON_ASSETS) $(wildcard assets/ui/pc/*.png)
	$(WINDRES) -I. -O coff -i vim.rc -o $@

# The UIAccess build: the same program with uiAccess="true" in its manifest,
# so Windows lets the hint overlay above the Start menu, Search, the
# notification centre and notification banners (README, "Hints on the Start
# menu and notifications"). Windows runs it only signed and installed under
# Program Files: tools\uiaccess_setup.ps1 does both.
uiaccess: vim-uiaccess.exe

vim-uiaccess.exe: $(OBJS) vim.res.uiaccess.o
	$(CC) $(CFLAGS) -o $@ $(OBJS) vim.res.uiaccess.o $(LDFLAGS)

vim.res.uiaccess.o: vim.rc vim.uiaccess.manifest vim.ico version.h $(TAILMON_ASSETS) $(wildcard assets/ui/pc/*.png)
	$(WINDRES) -I. -DUIACCESS -O coff -i vim.rc -o $@

# Regenerates the committed icons (vim.ico, the Android launcher icon, web/static) from the ChatGPT picture
# assets/icon/aimon-icon.png. CI builds on Linux and uses the files as they are.
icon:
	python tools/aimon_icons.py

# Console check of the PC <-> phone tools' pure helpers (aimon_handoff.h): links, cutting text, the relay message's size
handoff-test: tools/handoff_test.exe
	tools/handoff_test.exe

tools/handoff_test.exe: tools/handoff_test.c aimon_handoff.h
	$(CC) $(CFLAGS) -I. -o $@ tools/handoff_test.c

# Console check of the clipboard <-> PNG helpers of aimon_snap.c (touches the clipboard for a moment, puts its text back)
snap-test: tools/snap_test.exe
	tools/snap_test.exe

tools/snap_test.exe: tools/snap_test.c aimon_snap.c common.h aimon_text.h
	$(CC) $(CFLAGS) -I. -o $@ tools/snap_test.c aimon_snap.c -lgdiplus -lgdi32 -luser32 -lole32 -lshell32 -luuid

# Console check of the screen recorder (recorder.c) on its own: records the screen, the front window or a
# made-up pet for a few seconds (tools/record_test.exe screen 3); check the MP4 with ffprobe
record-test: tools/record_test.exe

tools/record_test.exe: tools/record_test.c recorder.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/record_test.c recorder.c -lgdi32 -luser32 -lole32 -lshell32 -luuid -lwinmm

# Console tool that lists what the element scan finds on the monitor under the cursor
probe: tools/uia_probe.exe

tools/uia_probe.exe: tools/uia_probe.c uia.c common.h visscan.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/uia_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32

# Read-only: what the keys without Alt would decide for every focusable element of each window (uia.c's own rule)
focusprobe: tools/focus_probe.exe

tools/focus_probe.exe: tools/focus_probe.c uia.c common.h visscan.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/focus_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32

# Read-only: scroll areas, FindAllBuildCache timing and scrollpick_choose answers across visible windows
scrollprobe: tools/scroll_probe.exe

tools/scroll_probe.exe: tools/scroll_probe.c uia.c common.h visscan.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/scroll_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32

# Console tool that times how the front Chrome window reports a scroll and
# answers the hit tests of the settle wait (it scrolls the page one notch and back)
flushprobe: tools/flush_probe.exe

tools/flush_probe.exe: tools/flush_probe.c uia.c common.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/flush_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32 -lwinmm

# Console tool that watches a Chromium page load: uia.c's page_busy and the
# content events hint.c's page watch takes (load_probe.mjs drives it), and
# vim_post, which opens or closes the running vim mouse's hints by message
loadprobe: tools/load_probe.exe tools/vim_post.exe

tools/load_probe.exe: tools/load_probe.c uia.c common.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/load_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32

# Console tool that times content a Chromium page shows late: when it reaches
# UI Automation and what the browser reports (late_probe.mjs drives it)
lateprobe: tools/late_probe.exe

tools/late_probe.exe: tools/late_probe.c uia.c common.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/late_probe.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32 -loleacc

tools/vim_post.exe: tools/vim_post.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/vim_post.c -luser32

# Console tool that compares Chrome's DOM with what the scan finds (hint_check.mjs)
check: tools/hint_check.exe

tools/hint_check.exe: tools/hint_check.c uia.c common.h labelbox.h visscan.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/hint_check.c -lgdi32 -luser32 -lole32 -loleaut32 -luuid -lcomdlg32

# Console check of popupkind.h, whether an owned window above the foreground counts as an open menu (input.c
# popup_open): the table, and `tools/popup_test --live [pid]` for a process's popups and the verdict (read-only).
popup-test: tools/popup_test.exe

tools/popup_test.exe: tools/popup_test.c popupkind.h
	$(CC) $(CFLAGS) -I. -o $@ tools/popup_test.c -luser32

# Console check of latescroll.h: when a scroll key that typed scrolls after all, and when the "Alt scrolls" notice shows.
latescroll-test: tools/latescroll_test.exe
	tools\latescroll_test.exe

tools/latescroll_test.exe: tools/latescroll_test.c latescroll.h
	$(CC) $(CFLAGS) -I. -o $@ tools/latescroll_test.c

# Console check of keyhold.h: which bare keys wait for the focus answer, when they act and when they are typed.
keyhold-test: tools/keyhold_test.exe tools/keyhold_input_test.exe
	tools\keyhold_test.exe
	tools\keyhold_input_test.exe

tools/keyhold_test.exe: tools/keyhold_test.c keyhold.h
	$(CC) $(CFLAGS) -I. -o $@ tools/keyhold_test.c

# The picture scan's rules (visscan.h, for apps that tell UI Automation next to nothing) on drawn pictures.
visscan-test: tools/visscan_test.exe
tools/visscan_test.exe: tools/visscan_test.c visscan.h
	$(CC) $(CFLAGS) -I. -o $@ tools/visscan_test.c

# Pure scroll-target picking rules (scrollpick.h): inside, near/in-line, >=40% dominant, Teams non-hijack, empty-list client fallback.
scrollpick-test: tools/scrollpick_test.exe
	tools\scrollpick_test.exe

tools/scrollpick_test.exe: tools/scrollpick_test.c scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/scrollpick_test.c

# Console check of stuck.c (the guard's line for a hung run): a thread of its own blocked in a known function must be
# named, the wait first. Needs the symbol table, so not on a stripped build.
stuck-test: tools/stuck_test.exe
	tools/stuck_test.exe

tools/stuck_test.exe: tools/stuck_test.c stuck.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/stuck_test.c stuck.c -mconsole

# Console check of the scheduled shutdown's timing with a fake clock; it never
# shuts down. Runs on Windows, or under Wine.
shutdown-test: tools/shutdown_test.exe

tools/shutdown_test.exe: tools/shutdown_test.c shutdown.c config.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/shutdown_test.c -luser32 -lgdi32 -ladvapi32

# Console check of the 바로가기 slots in config.c (keys 1-30, the order of the lines, the Drive copy); it writes
# tools\slots_test.ini and a scratch folder beside the exe.
# Console check of the pure rules of aimon_aware.c (night tint, dodge, CPU, download names, screen-share windows) and its real probes
aware-test: tools/aware_test.exe

tools/aware_test.exe: tools/aware_test.c aimon_aware.c aimon_aware.h common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/aware_test.c -luser32 -lgdi32 -ladvapi32 -lole32 -luuid -lshell32

# When aimon_alarm.c rings, with a made clock and no server (no window, no sound)
alarm-owner-test: tools/alarm_owner_test.exe

tools/alarm_owner_test.exe: tools/alarm_owner_test.c aimon_alarm_owner.c aimon_alarm_owner.h
	$(CC) $(CFLAGS) -I. -o $@ tools/alarm_owner_test.c aimon_alarm_owner.c

alarm-test: tools/alarm_test.exe

tools/alarm_test.exe: tools/alarm_test.c aimon_alarm.c $(BUBBLE_PREVIEW_OBJS) secretary.o common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/alarm_test.c $(filter-out aimon_alarm.o,$(BUBBLE_PREVIEW_OBJS)) secretary.o aimon_alarm.o -mconsole $(filter-out -mwindows,$(LDFLAGS))

# Console proof of the recording's sound path (recmix.h: one clock, gap fill, drift, mix, soft limiter) on synthetic streams;
# it builds and runs it (no device, no window).
recorder-test: tools/recorder_test.exe
	tools/recorder_test.exe

tools/recorder_test.exe: tools/recorder_test.c recmix.h
	$(CC) $(CFLAGS) -I. -o $@ tools/recorder_test.c -lm

calrem-test: tools/calrem_test.exe

tools/calrem_test.exe: tools/calrem_test.c aimon_calrem.c $(BUBBLE_PREVIEW_OBJS) secretary.o common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/calrem_test.c $(filter-out aimon_calrem.o,$(BUBBLE_PREVIEW_OBJS)) secretary.o -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The screen snipping tool (snip.c) over a made picture and a hidden overlay window (no screen read, no clipboard):
# `make snip-test` runs the checks, `make snip-preview` also saves the overlay as PNGs in both themes (tools/snip_test.exe [folder])
snip-test: tools/snip_test.exe
	tools/snip_test.exe

snip-preview: tools/snip_test.exe
	tools/snip_test.exe $(or $(TEMP),.)/aimon-snip-preview

tools/snip_test.exe: tools/snip_test.c snip.c $(BUBBLE_PREVIEW_OBJS) secretary.o common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/snip_test.c $(filter-out snip.o,$(BUBBLE_PREVIEW_OBJS)) secretary.o -mconsole $(filter-out -mwindows,$(LDFLAGS))

zlinks-test: tools/zlinks_test.exe

tools/zlinks_test.exe: tools/zlinks_test.c zlinks.c $(BUBBLE_PREVIEW_OBJS) secretary.o common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/zlinks_test.c $(filter-out zlinks.o,$(BUBBLE_PREVIEW_OBJS)) secretary.o -mconsole $(filter-out -mwindows,$(LDFLAGS))

slots-test: tools/slots_test.exe

tools/slots_test.exe: tools/slots_test.c config.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/slots_test.c -luser32 -lgdi32 -ladvapi32

# The pet's bubble in its states (light, dark, focus, hover, press, empty, scrolled, opening) as PNGs, drawn by
# secretary.c's own code without showing her: tools/bubble_preview.exe <folder> (BUBBLE_PREVIEW_OBJS: at the top)
bubble-preview: tools/bubble_preview.exe

tools/bubble_preview.exe: tools/bubble_preview.c secretary.c $(BUBBLE_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/bubble_preview.c $(BUBBLE_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# Every state notice (notice.c) as PNGs over a light and a dark page, three languages, 100 % and 150 %; fails when a
# card cuts its words short: tools/notice_preview.exe <folder>
NOTICE_PREVIEW_OBJS = $(filter-out main.o notice.o,$(OBJS))
notice-preview: tools/notice_preview.exe

tools/notice_preview.exe: tools/notice_preview.c notice.c $(NOTICE_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/notice_preview.c $(NOTICE_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The PC ring window (aimon_alarm_ring.c) and the card after 끄기 (secretary.c) as PNGs, drawn without showing them: no topmost
# window, no sound. Normal alarm with the 5/10/15/30 chips, hard alarm (sums), timer, the card with 1 and 12 others; 96 and 144 dpi,
# three languages: tools/ring_preview.exe <folder> [ko|en|ja]
RING_PREVIEW_OBJS = $(filter-out main.o secretary.o aimon_alarm_ring.o,$(OBJS))
ring-preview: tools/ring_preview.exe
	tools/ring_preview.exe $(or $(TEMP),.)/aimon-ring-preview ko
	tools/ring_preview.exe $(or $(TEMP),.)/aimon-ring-preview en
	tools/ring_preview.exe $(or $(TEMP),.)/aimon-ring-preview ja

tools/ring_preview.exe: tools/ring_preview.c secretary.c aimon_alarm_ring.c $(RING_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/ring_preview.c $(RING_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The keyboard lock's key through input.c's own key handling; no hook, no key sent (tools/lock_test.c)
LOCK_TEST_OBJS = $(filter-out main.o input.o,$(OBJS))
lock-test: tools/lock_test.exe
	tools/lock_test.exe

tools/lock_test.exe: tools/lock_test.c input.c $(LOCK_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/lock_test.c $(LOCK_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The lock's standing card (notice.c) with real windows and a stubbed input.c (tools/lockcard_test.c)
LOCKCARD_TEST_OBJS = uia.o config.o aimon_text.o
lockcard-test: tools/lockcard_test.exe
	tools/lockcard_test.exe

tools/lockcard_test.exe: tools/lockcard_test.c notice.c $(LOCKCARD_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/lockcard_test.c $(LOCKCARD_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# Console checks of auto Alt: the rules (autoalt.h, scrollpick_choose_force) and input.c's own key handling with the focus
# answer stubbed (tools/autoalt_input_test.c).
autoalt-test: tools/autoalt_test.exe tools/autoalt_input_test.exe
	tools\autoalt_test.exe
	tools\autoalt_input_test.exe

tools/autoalt_test.exe: tools/autoalt_test.c autoalt.h scrollpick.h
	$(CC) $(CFLAGS) -I. -o $@ tools/autoalt_test.c

tools/autoalt_input_test.exe: tools/autoalt_input_test.c input.c keyhold.h autoalt.h $(LOCK_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/autoalt_input_test.c $(LOCK_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# ... and the same through input.c's own key handling, the focus answer stubbed (tools/keyhold_input_test.c).
tools/keyhold_input_test.exe: tools/keyhold_input_test.c input.c keyhold.h autoalt.h $(LOCK_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/keyhold_input_test.c $(LOCK_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# Mouse mode over an open menu or a popup, the same way (tools/menu_steer_test.c)
menu-steer-test: tools/menu_steer_test.exe
	tools/menu_steer_test.exe

tools/menu_steer_test.exe: tools/menu_steer_test.c input.c $(LOCK_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/menu_steer_test.c $(LOCK_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The scroll stream of input.c's movement thread, run for real with SendInput kept: it starts with the press, stops when
# the key is let go and a tap sends its notch at its running speed (no coast, no ease-out). It measures time: run it by
# hand on an idle PC after a change to the stream, not in CI.
scrollstop-test: tools/scrollstop_test.exe
	tools/scrollstop_test.exe

tools/scrollstop_test.exe: tools/scrollstop_test.c input.c $(LOCK_TEST_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/scrollstop_test.c $(LOCK_TEST_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The 메모 panel (aimon_notes.c) in its states as PNGs, drawn by the real window: tools/notes_preview.exe <folder> [ko|en|ja]; its 복사 checks, on a clipboard of their own: ... <folder> copy
NOTES_PREVIEW_OBJS = $(filter-out main.o aimon_notes.o,$(OBJS))
notes-preview: tools/notes_preview.exe

tools/notes_preview.exe: tools/notes_preview.c aimon_notes.c aimon_cal.h aimon_notes_core.h aimon_draw.h $(NOTES_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/notes_preview.c $(NOTES_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The 메모 panel's data layer (aimon_notes.c): view, queue, <settings>.notes, offline rows, 보관함; no window, canned server. `make notes-data-test`
notes-data-test: tools/notes_data_test.exe
	./tools/notes_data_test.exe

tools/notes_data_test.exe: tools/notes_data_test.c aimon_notes.c aimon_cal.h aimon_notes_core.h aimon_draw.h $(NOTES_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/notes_data_test.c $(NOTES_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# The 알람 window (aimon_clock.c) driven by canned lists: every control clicked, the queued changes checked, PNGs saved
# (tools/clock_preview.exe <folder> [ko|en|ja]); `make clock-test` runs the checks only
CLOCK_PREVIEW_OBJS = $(filter-out main.o aimon_clock.o,$(OBJS))
clock-preview: tools/clock_preview.exe
clock-test: tools/clock_preview.exe
	tools/clock_preview.exe $(or $(TEMP),.)/aimon-clock-preview

tools/clock_preview.exe: tools/clock_preview.c aimon_clock.c aimon_draw.h $(CLOCK_PREVIEW_OBJS) common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/clock_preview.c $(CLOCK_PREVIEW_OBJS) -mconsole $(filter-out -mwindows,$(LDFLAGS))

# Where zoom.c puts the pinch's fingers: both inside the window under the pointer
zoom-test: tools/zoom_geom_test.exe
	tools/zoom_geom_test.exe

tools/zoom_geom_test.exe: tools/zoom_geom_test.c zoom.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/zoom_geom_test.c -luser32 -lwinmm

# Console tool that runs zoom.c's pinch without the keyboard hook (zoom_probe in|out [hold_ms] [x y])
zoomprobe: tools/zoom_probe.exe

tools/zoom_probe.exe: tools/zoom_probe.c zoom.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/zoom_probe.c -luser32 -lwinmm

# Console tool: is Alt + = / - another program's hotkey, and what a hook and
# raw input see of Alt, = and - (nothing else is printed)
keyprobe: tools/key_probe.exe

tools/key_probe.exe: tools/key_probe.c
	$(CC) $(CFLAGS) -o $@ tools/key_probe.c -luser32

# Console tool: do keys a hook held and sent again reach a window in the order they
# passed the hook (the rule input.c keys_replay rests on)? Sends F13 / F14 to its own
# window only, and nothing while someone is using the PC.
replayprobe: tools/replay_probe.exe

tools/replay_probe.exe: tools/replay_probe.c
	$(CC) $(CFLAGS) -o $@ tools/replay_probe.c -luser32

# Export the normalized Tailmon cels for tools/bake_tailmon_motion.py.
tailmon-export: tools/tailmon_pose_export.exe

tools/tailmon_export_main.o: main.c common.h
	$(CC) $(CFLAGS) -Dmain=vim_main -c -o $@ $<

tools/tailmon_pose_export.exe: tools/tailmon_pose_export.c secretary.c secretary_motion.h assets/tailmon/handoffs/table.h tools/tailmon_export_main.o $(filter-out main.o secretary.o,$(OBJS)) $(RESOBJ)
	$(CC) $(CFLAGS) -o $@ $(filter-out secretary.c secretary_motion.h assets/tailmon/handoffs/table.h,$^) $(LDFLAGS) -mconsole

clean:
	-@del /Q $(TARGET) 2>nul || true
	-@del /Q *.o 2>nul || true
	-@del /Q vim-uiaccess.exe 2>nul || true
	-@del /Q tools\uia_probe.exe 2>nul || true
	-@del /Q tools\scroll_probe.exe 2>nul || true
	-@del /Q tools\replay_probe.exe 2>nul || true
	-@del /Q tools\scrollpick_test.exe 2>nul || true
	-@del /Q tools\focus_probe.exe tools\latescroll_test.exe tools\keyhold_test.exe tools\keyhold_input_test.exe 2>nul || true
	-@del /Q tools\hint_check.exe 2>nul || true
	-@del /Q tools\flush_probe.exe 2>nul || true
	-@del /Q tools\load_probe.exe 2>nul || true
	-@del /Q tools\late_probe.exe 2>nul || true
	-@del /Q tools\vim_post.exe 2>nul || true
	-@del /Q tools\make_icon.exe 2>nul || true
	-@del /Q tools\shutdown_test.exe 2>nul || true
	-@del /Q tools\slots_test.exe 2>nul || true
	-@del /Q tools\zoom_probe.exe 2>nul || true
	-@del /Q tools\key_probe.exe 2>nul || true
	-@del /Q tools\tailmon_pose_export.exe tools\tailmon_export_main.o 2>nul || true

.PHONY: all clean probe check focusprobe scrollprobe latescroll-test keyhold-test autoalt-test icon bubble-preview popup-test menu-steer-test scrollstop-test visscan-test scrollpick-test shutdown-test slots-test aware-test alarm-test recorder-test calrem-test zlinks-test snip-test snip-preview flushprobe loadprobe lateprobe zoomprobe keyprobe replayprobe uiaccess tailmon-export

# The alarm guard's Task Scheduler backstop (aimon_alarm_sched.c), against the real scheduler under a private task name
alarm-sched-test: tools/alarm_sched_test.exe
	tools/alarm_sched_test.exe

tools/alarm_sched_test.exe: tools/alarm_sched_test.c aimon_alarm_sched.c common.h
	$(CC) $(CFLAGS) -I. -o $@ tools/alarm_sched_test.c aimon_alarm_sched.c -mconsole $(filter-out -mwindows,$(LDFLAGS))
