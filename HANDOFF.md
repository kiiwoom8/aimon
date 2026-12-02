# Handoff (2026-12-02): Dambi line, last step

Done and pushed: server (owned Aimons, eggs in the shop, hatching, admin forms; deployed, live tests pass), packs on
demand on PC and phone, Dambi (all clips, 1,896 images), Damkong (life clips, 1,543 images), Dambi's egg (exempt from
the 1,000 minimum, egg mode in the core). `assets/species/packs.list` ships dambi, damkong, dambi-egg.

Left: Damkong's run, run_start, run_stop. Their ChatGPT sheets are committed in
`assets/species/dambi/art/damkong/source/{run,run_start,run_stop}-sheet.png` (speckles already removed). On a fresh
checkout:

1. `python -X utf8 tools/aimon_assemble_clip.py assets/species/dambi/art/damkong/source/run-sheet.png assets/species/dambi/species.json damkong run --grid 3x2 --ms 75 --scale area --anchor gait --first-hub walk`, then `--refine run assets/species/dambi/species.json damkong --max-step 0.03`.
2. run_start / run_stop: cut with the plan's entries (`art/damkong/clips.plan.json`); give run_start a larger
   `refine_max_step` (about 0.06): with the default it got 10 drawings, limit 8.
3. Fit and place only what changed: `tools/aimon_head_scale.py fit|place assets/species/dambi/species.json damkong`.
   Do NOT run the full `tools/aimon_build_plan.py` for damkong: on 2026-12-02 a full rebuild moved its sit and lie hubs
   about 4 % and made six passing clips fail by 1-3 px of foot slide (look_around, sleep_shift, yawn, sit_down,
   stand_up, wave). Find out why before trusting a clean rebuild.
4. `tools/aimon_anim_check.py assets/species/dambi/species.json` with no ERROR/FAIL, then
   `tools/aimon_pack_species.py assets/species/dambi/species.json damkong --rife-cache .tmp/rife-damkong`,
   `tools/aimon_pack_count.py assets/species`, `tools/aimon_pack_scale.py assets/species/dambi/pack/damkong`; commit.

Not done yet: `egg_hatch` played on screen before the egg-to-baby swap (the pet switches straight to Damkong).

Needs on a new PC (none of it in git): RIFE 4.6 (`rife-ncnn-vulkan`) in `%LOCALAPPDATA%\rife-ncnn-vulkan`; Python with
numpy and pillow; MinGW for the PC build; to deploy the server, `~/.config/aimon/login-secret` and
`~/.config/aimon/admins` (the admin's Google address, one per line) plus a clasp login.
Delete this file when the step above is done.
