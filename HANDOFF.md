# Handoff (2026-12-06): art production session (worktree v-wt-art)

Order: generate every missing sheet for screen forms (stages 0-2) through chatgpt.com, build, check, pack, push per group.
Setup that works: `RIFE=C:/Users/kiiwo/AppData/Local/Packages/Claude_pzs8sxrjxfjjc/LocalCache/Local/rife-ncnn-vulkan`;
`py -3 -X utf8 tools/aimon_image_inbox.py <inbox dir>` (port 47900); job folders from aimon_sheet_jobs.py copied into the
Claude scratchpad (Chrome file_upload only reads session-readable paths) and uploaded to the `Attach photos` file input.
Nyamo plan fixes: attack_heavy grid 4x3 -> 4x4 (16 poses listed), guard 3x2 -> 3x3 (9 poses listed).
Images requested so far today (quota ~75, resets 08:15 KST): 2 (nyamo attack_heavy, nyamo guard). Log below as they go.
Queue order: nyamo hit_heavy, faint, victory; cogi attack_light, skill, guard; cogi stretch, wave, faint; porong redraws;
blink; damkong process-only; eggs; babies.

# Handoff (2026-12-04): Porong and Cogi, the third and fourth lines

**Done:** data, stats, battle moves, server lines (deployed), eggs listed as coming, names; both partners packed and in
`assets/species/packs.list` (Porong 31 clips, Cogi 30; HISTORY.md "Porong ships" and "Cogi ships"); egg and baby
designs fitted as references, their plans written.

Next (ChatGPT Plus allows about 75 images a day, resetting at 8:15 AM): job folders come from
`py -3 -X utf8 tools/aimon_sheet_jobs.py assets/species/<line>/species.json <form> <out dir> [clip ...]`; a Sonnet
browser worker uploads each folder into a new chatgpt.com chat and saves the image through
`tools/aimon_image_inbox.py`; `tools/aimon_sheet_clean.py`, then `tools/aimon_build_plan.py <species> <form> <clip>`.
Set `RIFE` to a copy of `%LOCALAPPDATA%\rife-ncnn-vulkan` that Python can read (the desktop sandbox hides the original)
and check that builds print "in-between(s) added by RIFE".
1. Redraws of the held-back partner clips; each clip's plan `detail` already ends with the fix sentence:
   Porong react_tap, wave, sleep_shift, skill, guard; Cogi stretch, wave, faint, attack_light, skill, guard. Add each
   to the form's `art.clips` in species.json once it passes the checker, then repack.
2. Blink for both partners (a 2-cell edit of the stand, cut by `tools/aimon_eye_edit.py`, see the plans' `derived`),
   then run_start and run_stop (jobs from `aimon_sheet_jobs.py`, the run clip exists).
3. Eggs: 3 sheets each (`art/<egg>/clips.plan.json`); pack; then set the eggs `on: true` in `server/Code.js` and
   deploy (`PY=py tools/deploy_server.sh`).
4. Babies (pokong, kokong): hubs from their references, then their 22 clips as for Damkong.

# Handoff (2026-12-04): Dambi's twisted neck

**Done 2026-12-04:** Dambi's stand, sit, lie and hang face the body's way, every clip that shows them is redrawn and
repacked, and the form check, pack and 3 h replay pass (HISTORY.md, "Dambi's neck straightened"). Damkong had no
twist and is unchanged.

Still open from this fix:
- Kim has not seen her on a screen yet: the stand, the walk (now 9 drawings), turn and look_around are the ones to
  watch.
- victory's middle drawings celebrate toward the viewer (between the near-front battle stance and the stand).
- Paw warnings (not failures) in bridges: run_stop drawing 3 (39 % see-through, a RIFE in-between),
  attack_heavy 23, victory 20-21. A ChatGPT redraw of those cells, or no refine on run_stop, would clear them.
- `aimon_head_scale.py place` nudges attack_light and skill's first drawings one 4x pixel on every run (a travel clip
  eased onto ready); harmless at a few runs, but it creeps like guard's feet did.
- Sheets kept as `source/<clip>-sheet.png`; the ChatGPT chats are in Kim's account.

# Handoff (2026-12-03): Dambi line

**Done 2026-12-03:** Dambi and Damkong pass the playback-seam and head-step checks and ship without `preview`
(`assets/species/packs.list`); details and the numbers in HISTORY.md, "Dambi and Damkong lose `preview`". Dambi's egg ships
too. Server (owned Aimons, eggs in the shop, hatching, admin forms; deployed, live tests pass), packs on demand on PC and
phone, Dambi (all clips), Damkong (life clips), Dambi's egg (exempt from the 1,000-image minimum, egg mode in the core).

Still open on the line:
- Dambi's run_start / run_stop end on their own poses, not on the walk cycle's first drawing: the playback check prints
  `warn gait change` for walk_start -> run_start and run_stop -> walk_stop (a warning, not a failure; run_stop -> walk_stop
  jumps 4.3 % of body height). Redraw both bridges with `to_cycle` / `from_cycle` ends on the walk drawing.
- Damkong's run, run_start, run_stop: their ChatGPT sheets are committed in
  `assets/species/dambi/art/damkong/source/{run,run_start,run_stop}-sheet.png` (speckles already removed). On a fresh
  checkout:
  1. `python -X utf8 tools/aimon_assemble_clip.py assets/species/dambi/art/damkong/source/run-sheet.png assets/species/dambi/species.json damkong run --grid 3x2 --ms 75 --scale area --anchor gait --first-hub walk`, then `--refine run assets/species/dambi/species.json damkong --max-step 0.03`.
  2. run_start / run_stop: cut with the plan's entries (`art/damkong/clips.plan.json`); give run_start a larger
     `refine_max_step` (about 0.06): with the default it got 10 drawings, limit 8.
  3. Fit and place only what changed: `tools/aimon_head_scale.py fit|place assets/species/dambi/species.json damkong`, then
     `aimon_align_front.py` with the plan's `align_front` list (place undoes the toe alignment), then
     `aimon_head_steady.py fix --only <clip>`. Do NOT run the full `tools/aimon_build_plan.py` for damkong: on 2026-12-02 a
     full rebuild moved its sit and lie hubs about 4 % and made six passing clips fail by 1-3 px of foot slide
     (look_around, sleep_shift, yawn, sit_down, stand_up, wave). Find out why before trusting a clean rebuild.
  4. `tools/aimon_anim_check.py assets/species/dambi/species.json` with no ERROR/FAIL, then
     `tools/aimon_pack_species.py assets/species/dambi/species.json damkong --rife-cache .tmp/rife-damkong`,
     `tools/aimon_pack_count.py assets/species`, `tools/aimon_pack_scale.py assets/species/dambi/pack/damkong`, the replay
     (`species_sim ... --hours 3 --trace`, `aimon_playback_check.py`), commit.
- Art comes from chatgpt.com (Kim's Plus account, in Chrome), never Codex's image tool and never drawn by Claude
  (wiki `김성휘/Preferences`, 2026-12-03). Image sheets come back with a faint pink glow: run them through
  `tools/aimon_sheet_clean.py` before cutting.

Needs on a new PC (none of it in git): RIFE 4.6 (`rife-ncnn-vulkan`) in `%LOCALAPPDATA%\rife-ncnn-vulkan`; Python with
numpy, scipy and pillow; MinGW for the PC build; to deploy the server, `~/.config/aimon/login-secret` and
`~/.config/aimon/admins` (the admin's Google address, one per line) plus a clasp login.
Delete this file when the open items above are done.
