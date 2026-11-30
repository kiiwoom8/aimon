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
  family: its forms from the egg to the battle forms, their stats, moves, evolution rules and art, and its `status`
  (`concept`, `production`, `released`; only a released line must have every clip).
- A **form** is one look of the pet: stage, canvas, pivot, body height, base stats and growth (stage 2 and later),
  moves, the forms it evolves into, and its art (reference drawing and its stage's clips, docs/ANIMATION.md).
- A player's **pet** is (line, screen form, level, exp, allocated points, wins, minutes as this form) on the server,
  in the account's presence/stats documents. Screen evolution changes the screen form; battle evolution never does.
- Ids: lower case `a-z 0-9 -`, 2-32 characters, unique across all lines (form ids are global).
- First line: `assets/species/nyamo/` (Nyamo, a twilight moon kitten; `concept/lineup.png`). Template:
  `assets/species/_template/` (an original placeholder, never shipped).

## 3. Stages

Owner, 2026-12-01: "just like digimon, start from egg -> evo1 -> evo2. evo2 is the default character displayed in
the screen. in battle, it can evolves to evo3, evo4, evo5 (currently the final evo)." Stage names are Aimon's own.

| Stage | Name | Where | Reached | Canvas | Stat total (str+agi+int+vit) at L1 | Growth per level | base.hp |
|---|---|---|---|---|---|---|---|
| 0 | egg | screen | start | 112 | - | - | - |
| 1 | baby (evo1) | screen | hatches after 30 min on a lit screen | 128 | - | - | - |
| 2 | partner (evo2) | screen, the pet; battles start here | level 5 | 160 | 20 +- 10 % | 3.2 +- 10 % | 40 |
| 3 | awakened (evo3) | battle only | unlocked at level 15 | 176 | 38 +- 10 % | 4.1 +- 10 % | 65 |
| 4 | ascended (evo4) | battle only | unlocked at level 35 | 208 | 60 +- 10 % | 5.2 +- 10 % | 100 |
| 5 | apex (evo5) | battle only | unlocked at level 60 (+ the form's conditions) | 240 | 90 +- 10 % | 6.5 +- 10 % | 150 |

- Levels come from exp (1 per minute on a lit screen; level L -> L+1 takes 30 x L exp): level 5 is about 5 hours
  on screen, 15 about 52 hours, 35 about 300 hours, 60 about 885 hours.
- HP trades against the stat total: `base.hp` +- 20 % of the stage's value; a form with more HP has a stat total
  that much lower (budget: `base.hp / 2 + stat total` constant within a stage). Branches of one stage stay within
  the budgets so no branch is strictly better.
- Moves: 3 at stage 2, 4 at 3, 5 at 4, 6 at 5; at least one physical or special attack.
- Canvas, pivot and the body_height range per stage are fixed in `assets/species/clips.json` (`stages`); the
  checker refuses a form that does not match its stage.

## 4. Evolution

### 4.1 On screen (stages 0-2)

The egg hatches into the baby after `min_minutes` on a lit screen; the baby becomes the partner at its `level`.
The server decides; the device holding her plays `egg_hatch` or `evolve_out` / `evolve_in` (docs/ANIMATION.md 7).
The partner (evo2) is the pet on every screen from then on.

### 4.2 In battle (stages 3-5)

- Every battle starts with the partners. Each fighter has an evolution gauge (0-100): dealing damage adds
  `130 x damage / target max HP`, taking damage adds `170 x damage / own max HP`.
- A full gauge evolves the fighter to the next stage when that stage is unlocked: the form's `evolves` rules are
  checked in order and the first match wins. In battle only `level`, `dominant` (the largest allocated stat; ties go
  to str, agi, int, vit in that order), `min_points` and `min_wins` can be decided.
- The fighter plays `evolve_out` and `evolve_in` (800 ms each) while the battle clock pauses for both; its own
  attack in flight is dropped. It continues as the new form with that form's stats, moves and speed, keeping its
  HP fraction plus 10 % of the new maximum, and the gauge starts again from 0. Evolution can run evo2 -> 3 -> 4 -> 5
  in one battle.
- After the battle the pet is the partner again on screen. Planned (owner, not now): a paid item that keeps evo3+
  on screen for a while; the server would keep `display: {form, until}` in the pet's state, and battle forms would
  then need the `life` clips.
- Numbers (Nyamo line, 2,000 seeds, level 60, 10 wins): about 71 % of fighters reach evo5, the rest stop at evo4;
  the moon branch (str/vit) beats the star branch (agi/int) 47-56 % depending on level; at level 14 nobody
  evolves. A level-60 log stays under 6,600 characters.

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
  re-run any match to verify it and clients cannot cheat by sending results. A pet enters as
  `AimonBattle.partner(line, screenFormId, level, points, wins)`, which carries its line so it can evolve (4.2);
  `AimonBattle.fighter(form, level, points)` is a single form that never evolves (tests, balance runs). The result
  names each side's final form (`forms`); evolutions are `evolve_out` / `evolve_in` events with the form id in the
  move slot.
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

1. Copy `assets/species/_template/` to `assets/species/<line>/`; rename every id; set `original: true`,
   `credits` and `status: concept`. A starter line has its egg, baby and partner (stages 0-2).
2. Design every form with ChatGPT and Gemini (docs/ANIMATION.md 8; never drawn in code) and approve its stand
   pose; fill `palette`, `canvas`, `pivot`, `body_height` from the stage table.
3. Set stats inside the stage budgets; run `node tools/battle_test.mjs` and the line against the existing ones
   (no form of a stage wins more than 60 % against another of the same stage at equal level and the same even
   points over 2,000 seeds; the template's Cragmaw vs Shardwing at level 15: 55.9 %).
4. Produce the hubs and the clips; run `python tools/aimon_anim_check.py assets/species/<line>/species.json` until
   it passes; review by eye (docs/ANIMATION.md 9.2).
5. Pack it (section 8), set `status: released` (the release then fails on any missing clip) and add it to the
   roster the server offers.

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
- The screen shows stages 0-2 only. The egg does not walk: the brain keeps it in place (`egg_idle`, `egg_wobble`
  when touched or held) until it hatches.

## 9. In-app shop (planned)

Owner, 2026-12-01: "i will sell in app item for maintaining evo3- on the screen but right now i'm not considering. i
also want to implement in app shop". Base to build: a server-side wallet and inventory per account (every balance
change a ledger entry the server writes; clients only ask), a catalog document, purchases checked and applied on the
server, the shop on the web page and the phone app. Real money needs, before it goes live (Korea; check the current
text before launch): a payment provider contract, business registration and mail-order business report (전자상거래법
제12조), withdrawal and refund rules shown at purchase (같은 법 제17조), the game's rating classification (게임산업진흥에
관한 법률 제21조), and probability disclosure for any random item (같은 법 제33조 제2항, since 2024-03-22). An app sold
through Google Play must use Play Billing for digital items; outside Play the payment runs on the web page.
