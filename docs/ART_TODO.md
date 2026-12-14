# Aimon art still to make

What each form lacks before it can ship (`assets/species/packs.list`), in the order to make it, and the command
that prepares each batch. Rules: docs/ANIMATION.md 1, 2 and 8 (ruler sheets, `--scale ruler`, head fit, checks);
images come from ChatGPT web or Gemini only (CLAUDE.md). Update this file in the commit that ships or adds art.

Status 2026-12-14 (after the Gemini batches of that day: Nyamo Egg shipped, Nyamong got her hubs, then her first 6 of 29 clips).

| Line | Form | Stage | Has | Missing | Images |
|---|---|---|---|---|---|
| Nyamo | nyamong | 1 | reference, hubs sit / lie / hang and `head_ruler` (Gemini 2026-12-14), plan (22 sheets, from Damkong's); clips `idle_breath`, `idle_sit`, `sleep_loop`, `hang_loop` (from the hubs, no image) and `sit_down` + `stand_up` (one Gemini sheet), all passing the checks; no pack yet | 21 clip sheets (walk first) + `blink-sheet` | 22 |
| Nyamo | dalmaru, byeolnyang | 3 | brief | reference (design: Kim picks), then hubs `ready`, `lie` and the battle + evolve clips | 2 + ~30 |
| Nyamo | dalbawi, eunhanyang | 4 | brief | as stage 3 | 2 + ~30 |
| Nyamo | wolgung, byeolbada | 5 | brief | as stage 3 | 2 + ~30 |
| Porong | porong-egg | 0 | reference, plan | 3 egg sheets | 3 |
| Porong | pokong | 1 | reference, plan | hub sheet (sit, lie, hang), then 22 clip sheets + `blink-sheet` | 24 |
| Cogi | cogi-egg | 0 | reference, plan | 3 egg sheets | 3 |
| Cogi | kokong | 1 | reference, plan | hub sheet (sit, lie, hang), then 22 clip sheets + `blink-sheet` | 24 |

Dambi's three forms, Nyamo, Nyamo Egg, Porong and Cogi ship already. The battle forms (stages 3-5) need no pack until the
replay view uses them (docs/SPECIES.md 8, "Next"), so they come last.

## Next batch (ChatGPT Plus makes about 75 images a day)

1. **Eggs, 6 images**: Porong Egg and Cogi Egg ship with three sheets each.
   `python -X utf8 tools/aimon_sheet_jobs.py assets/species/porong/species.json porong-egg <jobs>` (the same for
   `cogi/species.json cogi-egg`), then send each folder through `tools/aimon_image_inbox.py` (docs/ANIMATION.md 8,
   "Batch requests"), `tools/aimon_sheet_clean.py`, `tools/aimon_build_plan.py`, `tools/aimon_pack_species.py`
   and a `packs.list` line.
2. **Baby hubs, 2 images**: one 2x2 sheet each for Pokong and Kokong, cell 1 the stand at its size (as Nyamong's
   `04-hubs` job of 2026-12-14: a ruler canvas from `tools/aimon_sheet_canvas.py` with a one-clip plan `hubs`
   2x2), cut into `source/sit.png`, `lie.png`, `hang.png` (crop only), each fitted with
   `tools/aimon_fit_reference.py <png> <species.json> <form> --hub sit|lie|hang`, then `head_ruler`. The lie's eyes
   are closed: give it the sit's factor with `--k` (one image, one scale; HISTORY section 5).
3. **Baby clips, 69 images over two days**: `tools/aimon_sheet_jobs.py ... nyamong|pokong|kokong <jobs>`. Walk
   first (the gait bridges need its cycle), then the clips that start on a hub.
4. **Battle-form designs, 6 images**: `python -X utf8 <me>/tools/chatgpt_images.py
   assets/species/nyamo/concept/battle-refs.job.json --out <dir>` (one stand pose per form from its brief's
   identity block, Nyamo's reference attached for the style). Kim picks; the pick goes through
   `tools/aimon_fit_reference.py`.

Gemini (Antigravity's Nano Banana) works the same way, but its sheets come back on white: ask for "plain flat pure
white background (#FFFFFF), no checkerboard" and run `tools/aimon_key_white.py` before cutting (Nyamo Egg's plan
template does). It may also draw cells 2-12 at another size than cell 1 (Nyamo Egg's hatch: 1.34x): measure before
cutting, and cut from cell 2 when they differ (`"scale": "first"`, `"order": "2,3,..."`). Gemini's Nyamong walk (2026-12-14) kept the ruler's cell 1 but drew cells 4-8 1.37x larger (cells 1-3 a ramp between): the check failed it (first drawing 25 % off its hub, loop seam 3.6x) and no cut order saves a cycle, so it was set aside. Measure the cells' heights before cutting (a cycle's same-phase cells, 1 and 5, 2 and 6, are one height) and send the walk to ChatGPT when it has room.
