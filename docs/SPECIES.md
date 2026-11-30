# Aimon species, evolution and PvP

The base for running Aimon as a public service with many Aimons, evolution forms and PvP (owner, 2026-11-30:
"i'm going to run this service to the public. add a lot of Aimons, evolution forms for pvp, etc."). Data:
`assets/species/` (schema, clip standard, template line). Animation: docs/ANIMATION.md. Battle engine:
`server/Battle.js`. Accounts, exp and stat points: docs/SERVER.md.

## 1. Public roster rule: original designs only

Every species in the public service is an original design: its look, name and evolution line are not based on any
existing franchise (games, anime, toys), and no art is generated "in the style of" or from pictures of one.
`species.json` must say `"original": true` and name its designer in `credits`; the checker refuses a line without
it. The bundled desktop cat predates this rule and is drawn after an existing franchise character: before a public
launch it is replaced as the default pet by an original starter line, and its art is not shipped in public builds.

## 2. Data model

- A **line** (`assets/species/<line>/species.json`, schema `assets/species/species.schema.json`) is one evolution
  family: its forms, their stats, moves, evolution rules and art.
- A **form** is one look of the pet: stage, canvas, pivot, body height, base stats and growth, moves, the forms it
  evolves into, and its art (reference drawing and 37 clips, docs/ANIMATION.md).
- A player's **pet** is (line, form, level, exp, allocated points, wins, form_since) on the server, in the
  account's presence/stats documents. Evolution changes the form and keeps everything else.
- Ids: lower case `a-z 0-9 -`, 2-32 characters, unique across all lines (form ids are global).
- Template: `assets/species/_template/` (an original placeholder line, Pebblet -> Cragmaw or Shardwing; never shipped).

## 3. Stages

| Stage | Name | Reached at | Canvas | Stat total (str+agi+int+vit) at form level 1 | Growth total per level |
|---|---|---|---|---|---|
| 1 | hatchling | start | 112 | 20 +- 10 % | 3.2 +- 10 % |
| 2 | junior | level 15 | 136 | 38 +- 10 % | 4.1 +- 10 % |
| 3 | senior | level 35 | 160 | 60 +- 10 % | 5.2 +- 10 % |
| 4 | apex | level 60 | 192 | 90 +- 10 % | 6.5 +- 10 % |

- Levels come from exp (1 per minute on a lit screen; level L -> L+1 takes 30 x L exp): level 15 is about 52 hours
  on screen, 35 about 300 hours, 60 about 885 hours.
- HP trades against the stat total: `base.hp` 40 / 65 / 100 / 150 at the four stages, +- 20 %; a form with more
  HP than the stage's value has a stat total that much lower (budget: `base.hp / 2 + stat total` constant within a
  stage). Forms of one stage must stay within the budgets so no branch is strictly better.
- Moves: 3 at stage 1, 4 at 2, 5 at 3, 6 at 4; at least one physical or special attack.

## 4. Evolution

- When a pet reaches a form's evolution level, the server checks the form's `evolves` rules in order; the first
  match evolves. Conditions: `level`, `dominant` (the largest allocated stat), `min_points`, `min_wins`,
  `min_days` (on the current form), `time_of_day`. A rule without conditions beyond `level` is the default branch
  and goes last.
- The player sees the coming branch on the web page and decides by allocating points (the stat points from
  docs/SERVER.md already give the choice; no hidden conditions).
- The server decides and writes the new form; the device holding the pet plays `evolve_out` / `evolve_in`
  (docs/ANIMATION.md 7). Level, exp, points and PvP rating stay.
- A line may branch at every stage; two branches of one stage meet the same budget (section 3).

## 5. Stats

- Effective stats at level L with allocated points P: `s = base.s + growth.s x (L - 1) + P.s` for str, agi, int,
  vit; `maxHp = round(base.hp + growth.hp x (L - 1) + 0.25 x P.vit)`. Level counts from the account's level (the
  form changes, the level does not).
- Battle formulas (`server/Battle.js`, the only place they are computed):
  - action interval `clamp(round(1600 x 100 / (100 + 0.5 x agi)), 500, 1600)` ms; first action at a random
    50-100 % of it;
  - hit chance `accuracy - min(0.15, agi_def / (agi_def + 400))`; crit chance `min(0.25, 0.05 + agi / (agi + 200))`,
    x1.5;
  - damage `max(1, round(power x A / (A + 1.5 x D) x (1 + level / 10) x (0.9..1.1) x crit x guard))`; physical
    A = str, D = vit; special A = int, D = (vit + int) / 2; a guard halves damage for its effect time.
  - Tuned 2026-12-01 (`HP_PER_VIT` 0.25, `DEF_WEIGHT` 1.5, `AGI_SPEED` 0.5; first draft 4 / 1 / 2): with the first
    draft an even spread beat every focused build and vit won outright. Now a level-15 str-focused Cragmaw beats an
    even spread 56 % of the time; mixed str+vit builds are strongest, pure agi or int weak (rebalance when real
    lines exist).
- The web page's power figure (docs/SERVER.md) stays as the summary; battles use the effective stats.

## 6. PvP

- **Server-authoritative and deterministic.** `server/Battle.js` (`AimonBattle.simulate(a, b, seed)`) resolves a
  whole match from the two pets' data and a seed; the same inputs always give the same result, so the server can
  re-run any match to verify it and clients cannot cheat by sending results.
- **Time-based**: each fighter acts on its own interval from agility; damage lands at the move's impact time
  (`windup_ms`, inside its clip's length), so the log lines up with the animation.
- **Replay**: the result is a compact event log `[t_ms, actor, clip, move, target, damage, flags]`. Clients play
  each clip id from clips.json at its time on both pets: the battle is watched, not controlled.
- **Rating**: Elo, K = 32, starting at 1000 (the `pvp` document already shows it).
- **Size**: a natural level-15 match lasts 20-45 s and its log stays under 5,000 characters; the server passes
  `max_ms` 45000 (a forced 90 s stall would be about 10,000, over the 8,000-character document limit) and decides a
  timeout by the higher HP fraction.
- **Events**: `[t, actor, clip, move, target, damage, flags]`; a hit reaction's actor is the fighter being hit
  (move and target null, damage and flags on it); a miss is flag `m` on the attacker's action; `c` crit, `g`
  guarded. Moves (power, accuracy, cooldown, clip, windup, effect) are `AimonBattle.MOVES`; every windup lies inside
  its clip's length from clips.json (the test checks it).
- Next steps (not built yet): matchmaking by rating on the server, a `pvp` match document per account with the
  last results, and the replay view on the web page and in the phone app.

## 7. Adding a species

1. Copy `assets/species/_template/` to `assets/species/<line>/`; rename every id; set `original: true` and
   `credits`.
2. Design and approve the stand pose of every form (docs/ANIMATION.md 8); fill `palette`, `canvas`, `pivot`,
   `body_height` from the stage table.
3. Set stats inside the stage budgets; run `node tools/battle_test.mjs` and the line against the existing ones
   (no form of a stage wins more than 60 % against another of the same stage at equal level and the same even
   points over 2,000 seeds; the template's Cragmaw vs Shardwing at level 15: 55.9 %).
4. Produce the hubs and the clips; run `python tools/aimon_anim_check.py assets/species/<line>/species.json` until
   it passes; review by eye (docs/ANIMATION.md 9.2).
5. Pack it (section 8) and add it to the roster the server offers.

## 8. Runtime integration (status 2026-11-30)

- The pet brain (`tailmon_core.c`, shared by the PC and the phone) still addresses the bundled cat's own poses and
  routines (`TM_*` pose ids, `motion.bin` in its VTM3 layout). The species files above are the target format; the
  brain moves to them in one step when the first original line has its life clips:
  - a per-form motion pack built from the form's clips (same VTM3 container and codecs, one pack per form,
    downloaded on demand instead of bundled);
  - the brain's states map to the clip ids of clips.json (wait/look -> `idle_breath`, `look_around`; walk ->
    `walk_start`, `walk`, `walk_stop`; settle/nap -> `sit_down`, `lie_down`, `sleep_loop`; pressed -> `grab_start`,
    `hang_loop`, `land`; reactions -> `react_tap`, `happy`) instead of pose indices;
  - `tm_core_set_metrics` takes the form's canvas, pivot and hold point.
- The PC and the phone keep showing the same pet: a form change syncs through the presence state like the rest of
  her (docs/SERVER.md).
