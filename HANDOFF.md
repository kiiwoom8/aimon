# Handoff (2026-12-04): Porong and Cogi, the third and fourth lines

**Done:** data, stats, battle moves, server lines (deployed), eggs listed as coming, names; both partners' stand, hubs
(sit, lie, hang, ready), head rulers, briefs, clip plans, the five hub loops and the walk (HISTORY.md "Porong and Cogi").

In progress (2026-12-04 session): Sonnet browser workers generate every partner sheet in Kim's ChatGPT (one job folder
per sheet: ruler canvas, attached hubs, prompt from `clips.plan.json`; images reach disk through a localhost receiver and
a popup bridge), Sonnet finishers cut and fix the clips with `tools/aimon_build_plan.py`. Uncommitted art fails the
checker until a form passes: commit only a passing form (the release runs the checker on every species.json).

Open, in order:
1. Partner clips passing (`tools/aimon_anim_check.py`); redraws for poses too wide for the canvas (Cogi's stretch).
2. Pack both partners (`aimon_pack_species.py --rife-cache`), `aimon_pack_count.py`, `aimon_pack_scale.py`, the replay
   (`tools/species_sim.exe <pack> --hours 3 --trace`, built without zlib on Windows) and `aimon_playback_check.py`; add
   them to `assets/species/packs.list`; set the eggs `on: true` in `server/Code.js`; deploy.
3. Eggs: plans written (`art/<egg>/clips.plan.json`, from Dambi's egg); designs from ChatGPT, then 3 sheets each.
4. Babies (pokong, kokong): designs, hubs and clips as for Damkong.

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
- `egg_hatch` plays on screen before the egg-to-baby swap: not done (the pet switches straight to Damkong).
- Art comes from chatgpt.com (Kim's Plus account, in Chrome), never Codex's image tool and never drawn by Claude
  (wiki `김성휘/Preferences`, 2026-12-03). Image sheets come back with a faint pink glow: run them through
  `tools/aimon_sheet_clean.py` before cutting.

Needs on a new PC (none of it in git): RIFE 4.6 (`rife-ncnn-vulkan`) in `%LOCALAPPDATA%\rife-ncnn-vulkan`; Python with
numpy, scipy and pillow; MinGW for the PC build; to deploy the server, `~/.config/aimon/login-secret` and
`~/.config/aimon/admins` (the admin's Google address, one per line) plus a clasp login.
Delete this file when the open items above are done.
