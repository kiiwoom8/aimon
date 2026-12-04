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
A species made from a player's idea (the idea of the month, docs/SERVER.md "Species ideas") may also carry `credit`, the player's nickname (at most 12 characters),
which the web page shows in the pet's info; the brief for its art is generated for the admin and follows the art rules of CLAUDE.md (an original design, the ruler sheet, Nyamo and Dambi as style references).

## 2. Data model

- A **line** (`assets/species/<line>/species.json`, schema `assets/species/species.schema.json`) is one evolution
  family: its forms from the egg to the battle forms, their stats, moves, evolution rules and art, and its `status`
  (`concept`, `production`, `released`; only a released line must have every clip).
- A **form** is one look of the pet: stage, canvas, pivot, body height, base stats and growth (stage 2 and later),
  moves, the forms it evolves into, and its art (reference drawing and its stage's clips, docs/ANIMATION.md).
- A player's **pet** is (line, screen form, level, exp, allocated points, wins, minutes as this form) on the server,
  in the account's presence/stats documents. Screen evolution changes the screen form; battle evolution never does.
- Ids: lower case `a-z 0-9 -`, 2-32 characters, unique across all lines (form ids are global).
- First line: `assets/species/nyamo/` (Nyamo, a twilight moon kitten; only Nyamo has art so far). Second line: `assets/species/dambi/`
  (Dambi, Kim's peach-pink fawn with ribbon-loop horns; egg 담비 알 -> baby 담콩 -> Dambi; battle forms later). Third and
  fourth (2026-12-04, Kim's drawings): `assets/species/porong/` (Porong 포롱, a fairy mouse with pastel butterfly wings;
  포롱 알 -> 포콩 Pokong -> 포롱) and `assets/species/cogi/` (Cogi 코기, a wind-up tin puppy on wheels; 코기 알 -> 코콩
  Kokong -> 코기); battle forms later, their partners battle with three moves of their own (section 7). Template:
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

A player owns several Aimons (since 2026-12-02): a starter Nyamo for every account, and more bought as **eggs** in the
shop (docs/SERVER.md "Shop") or added by the admin. Each pet has its own exp, stage and form (`Code.js`'s `aimons`
document); stats and stat points stay account-wide. A pet's exp is the exp it earned while it was the active Aimon; the
starter Nyamo begins at stage 2 with the account's exp. Per pet: stage 0 (egg) until its own exp is 30 (30 lit minutes),
then stage 1 (baby) until level 5, then stage 2 (partner); only the active pet earns. The admin can set any form of a
pet's line directly, skipping hatching and levels (docs/SERVER.md "Aimons").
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
The partner (evo2) is the pet on every screen from then on. A pet's exp counts only while it is the active Aimon
(section 3); switching banks the exp it had and starts the next one from the account's presence exp. A bought egg
starts at stage 0 and grows up from there (30 lit minutes to hatch, level 5 to the partner).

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
- After the battle the pet is the partner again on screen, unless she evolved in it: then she is degenerated (4.3).
  Planned (owner, not now): a paid item that keeps evo3+
  on screen for a while; the server would keep `display: {form, until}` in the pet's state, and battle forms would
  then need the `life` clips.
- Numbers (Nyamo line, 2,000 seeds, level 60, 10 wins): about 71 % of fighters reach evo5, the rest stop at evo4;
  the moon branch (str/vit) beats the star branch (agi/int) 47-56 % depending on level; at level 14 nobody
  evolves. A level-60 log stays under 6,600 characters.

### 4.3 Degeneration (Kim 2026-12-04)

Kim: "when it comes to pvp, when aimon performs huge evolution during battle for power up, it consumes aimon's power
so it returns to baby just like digimon. after degeneration, after enough eating and rest return to the default form."
- **Trigger.** A PvP battle in which the pet evolved above her own form (to a battle-only stage, evo3-5): the result's
  `evolved` count for her side is above 0. After that battle, win or lose, the owned Aimon is **degenerated**: her shown
  form is her line's baby (stage 1; Nyamo: Nyamong, Dambi: Damkong). The state is `deg` on the owned pet in the server's
  `aimons` document (docs/SERVER.md "Battles, degeneration and food"); only the server decides it.
- **While degenerated** she can battle, as the baby: her partner form's base and growth (hp and stats) x 0.5, the first
  two moves, no evolution (`AimonBattle.partner(..., degenerated)`; the result's `forms.a` is the baby). A battle does
  not make her degenerate again; it restarts the rest clock.
- **Recovery** needs both: 3 meals since the degeneration (a meal counts at most every 20 minutes, so they are three
  real meals) and 4 hours of real time since the degeneration or her last battle. When both hold the default form is
  back (read lazily: the next form read of every device shows it; the meal that completes it is heard at once). The
  PC and the phone play their on-screen evolution for the return and for the drop (`secretary_set_active_form` /
  `notePet` now treat any stage change of the same pet that way; a dedicated reversed effect is art still to make). The
  bubble's **밥 주기** (PC `aimon_feed`, phone `TailmonService.feed`) and the web page's button call `feed`. A line
  whose baby has no pack yet (Nyamong) shows the nearest form with one (docs/SPECIES.md 8 "Fallback").
- **Numbers** live in one place, `AimonBattle.DEGEN` (`server/Battle.js`): `STAT_MULT` 0.5, `MOVES` 2, `MEALS` 3,
  `REST_MS` 4 h, `MEAL_GAP_MS` 20 min.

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
- **Built 2026-12-04**: the `battle` call (docs/SERVER.md "Battles, degeneration and food"): the server builds the pet's
  fighter from its own data, draws the seed, fights a sparring partner of the same level (a Nyamo with the same points
  spread evenly; rating = 1000 + 10 x level), updates the `pvp` record, pays `PVP_COINS_` and applies degeneration (4.3).
  A client sends only a pet id and a request id; any result, seed, level, points or form is refused.
- Next steps (not built yet): matchmaking against other accounts, a `pvp` match document per account with the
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

## 8. Runtime integration (since 2026-12-01: Nyamo is the pet on the PC and the phone)

- `python tools/aimon_pack_species.py <species.json> <form>` packs every passing clip of a form into
  `pack/<form>.vtm` (VTM3, LZMS: the PC), `pack/<form>-z.vtm` (zlib: the phone) and `pack/<form>.clips` (the clip
  table: canvas, pivot, hold point, and per clip its loop flag, hubs, frames and per-drawing timing). Distinct drawings
  at 2x the 1x canvas. Each shipped form needs at least 1,000 distinct images across its animation pack
  (docs/ANIMATION.md 1 and 9).
- Species mode in the shared brain (`tm_core_load_species`, `tailmon_core.c`): the brain (states, walks, reactions,
  holds, presence, saved state) is unchanged; the picture comes from the clips. She reaches the hub a state needs
  (stand, sit, lie, walk, hang) only through drawn transition clips (the shortest path over the clips' hubs), plays an
  activity once per state (turn, stretch, yawn, groom, look_around, wake, react_tap, happy, wave on quit), loops the
  hub's breathing between, and adds a blink or look-around when idle; being picked up cuts straight into
  `grab_start`. `tools/species_sim.c` runs it for hours (release step): no clip cut, no pose pop, every hub reached.
- PC: `secretary.c` paints each frame from the active form's pack; Nyamo's is the `NYAMO_PACK` resource (a 184 px cell at 100 %); every other form's is downloaded on demand (below). The old cat's sheets and pack left the
  exe (32.8 MB; the exe is 5.4 MB stripped). Owner-made sheets (`[secretary] sprite_sheet`) still use
  the atlas path. Phone: since 2026-12-04 the release APK carries no pack (it was 21.3 MB, 15.9 MB of it Nyamo's `nyamo-z.vtm`; now about 5 MB): she is downloaded like every other form (below), only the debug build bundles `nyamo-z.vtm` and `nyamo.clips` (`src/debug` assets staged by `stageNyamoPack`), because the instrumentation tests (`PetTest` and the rest run the debug build, offline, and need `brain.live()` at once; making them wait for a download would add network flakiness to CI). Her window is square, 170 dp.
- **Packs on demand** (since 2026-12-02). The server says which Aimon is active: `whoami` and the web page's
  `status` return `aimon: {id, line, form, stage, level}`, and the `aimons` document changes (the `wait` long poll
  hears it) when the player buys an egg, switches pets, an egg hatches (a form change as exp grows, re-read on
  every exp and presence update) or the admin sets a form. Each device shows that form. Nyamo's pack is a download too since 2026-12-04 (the PC's exe still bundles it);
  every form's pack is downloaded once from the rolling `latest` release of `kiiwoom8/aimon`,
  `https://github.com/kiiwoom8/aimon-releases/releases/latest/download/<file>` (then https://github.com/kiiwoom8/aimon/releases/latest/download/, the fallback), where file is `<form>.vtm` and `<form>.clips`
  (PC) or `<form>-z.vtm` and `<form>.clips` (phone), plus `packs.json` = `{form: {line, stage, vtm: sha256, z: sha256,
  clips: sha256, bytes}}` written by `tools/aimon_packs_manifest.py` from `assets/species/packs.list`. Each file is
  checked against its sha256, written to a temp file and renamed; on a failure the current pet stays and the
  download is retried later (at most every 10 minutes). The cache is `%APPDATA%\Aimon\packs` (PC) or
  `filesDir/packs` (phone).
- **Fallback**: a form with no pack in `packs.json` (its art is not made yet) shows the nearest form of the same
  line that has one, preferring the higher stage at or below 2 (e.g. damkong -> dambi), else Nyamo; which one is
  logged. A device showing a fallback looks for the form's own pack again every 30 minutes (PC; the phone on every
  form check), so a newly shipped form replaces it without a restart. **Switching** loads the new clips/pack in place
  (`tm_core_load_species` and the pack reader), keeps the brain state (position, facing, presence), starts from the
  stand hub and frees the old pack. On the screen she shows on, the switch is a teleport (since 2026-12-03,
  `tm_core_morph_out` / `tm_core_morph_in`): the old form teleports out, the pack goes in while she is faded out, the
  new form teleports in on the same spot. The window stays placed by the pivot (canvas sizes differ per stage,
  section 3 / docs/ANIMATION.md 2), on the phone too (her height follows the canvas: egg 112, baby 128, partner 160 of
  170 dp). Only the latest request lands: a download still running for a form the player has already switched away
  from is dropped (PC `aimon_packs.c`; Kim 2026-12-03: "switching aimon doesn't update to the selected aimon").
  **Phone, no pack yet** (the first run or offline; since 2026-12-04): the still picture `tailmon_still` is shown (what the phone
  shows without the native library) and `AimonPacks.ensure` answers "" instead of "nyamo" for a form it cannot fetch; the
  core starts (`TailmonBrain.revive`) when the first pack, the active form's or Nyamo's, is on the phone. `release.yml` fails
  if `packs.json` lacks Nyamo.
- **Preview forms** (`packs.list` third word `preview`, 2026-12-03): a form ships while its playback seams or head
  steps still fail; `species_sim` and the art checks stay blocking, those two print as warnings. A selected Aimon
  must show; showing the line's egg instead was the bug. Take `preview` off once the seams pass (Dambi and Damkong
  carried it for a few hours on 2026-12-03; no form does now).
- Eggs (since 2026-12-02): a form whose standing loop is `egg_idle` (no `idle_breath`) plays egg mode in the core:
  it never roams, rocks in place, wobbles (`egg_wobble`) when tapped and now and then, and any pose it has no
  drawings for shows the standing loop. A hatch and a baby growing up play the on-screen evolution
  (docs/ANIMATION.md 7, since 2026-12-03); the egg's own `egg_hatch` clip is not drawn yet.
- Next: the battle forms' packs for the replay view, and drawn `egg_hatch` / `evolve_out` / `evolve_in` clips.
  `tools/aimon_pack_species.py` builds every form's pack; the release uploads those of `packs.list`.

## 9. In-app shop

Owner, 2026-12-01: "i will sell in app item for maintaining evo3- on the screen but right now i'm not considering. i
also want to implement in app shop". Built 2026-12-01 (docs/SERVER.md "Shop"): a per-account wallet, ledger and
inventory that only the server writes, the `catalog` price list, `shop` / `buy` checked and applied under the
script lock, coins from play (1 per 10 exp; PvP later), the shop on the web page (the PC's Aimon 계정 and the phone's
계정 tab open it at 상점). Items: 능력치 초기화 (30 coins); **담비 알** and **냐모 알** (60 coins each, kind `egg`): a new
Aimon of that line that hatches after 30 lit minutes and grows to its partner at level 5, up to 8 Aimons an account
(section 3, 4.1; the web page's 내 아이몬 card lists them and 데려오기 switches). The display item **배틀 모습 유지** (`battle-form`: the
battle form the pet last reached, evo3+, on the screen for 24 hours) is listed but not for sale: it needs PvP, the
server's `display: {form, until}` in the pet's state (4.2), and life clips for the battle forms (docs/ANIMATION.md).
Paid coins are switched off (`PAID_ON`).

### 9.1 Before paid coins go live (Korea)

Checked 2026-12-01 against law.go.kr and the ministries' notices; check the current text again before launch.

1. **Payment provider contract** (e.g. Toss Payments; it needs the business registration below). Card data is
   entered only in the provider's checkout on the web page, never in an Aimon app or on Aimon's server; the server
   confirms each payment with the provider and credits once per order (docs/SERVER.md "Shop").
2. **Business registration** (부가가치세법 제8조): selling continuously is a business; register with the tax office
   (홈택스) within 20 days of starting. Prices include 10 % VAT.
3. **Mail-order business report** (통신판매업 신고, 전자상거래법 제12조 제1항) at the city/district office. Exempt
   while the previous year had fewer than 50 mail-order sales or the seller is a 간이과세자 (공정거래위원회 고시
   「통신판매업 신고 면제 기준에 대한 고시」 제2조, 2022-4호); the law's other duties still apply: identity and terms
   shown to buyers (제13조), records kept (제6조).
4. **Withdrawal and refunds** (전자상거래법 제17조, 제18조): 7 days to withdraw (제17조 제1항). Digital content whose
   supply has started is excepted (제17조 제2항 제5호) only when the seller states that clearly where it is sold and
   offers a trial or similar (제17조 제6항, 시행령 제21조의2); otherwise withdrawal is not limited. Divisible content
   stays withdrawable for the part not yet supplied (제5호 단서), so unspent paid coins are refundable: `wallet.paid`
   is kept apart and free coins are spent first. Content not as described: 3 months from supply / 30 days from
   noticing (제17조 제3항). Refund within 3 business days (제18조). A minor's purchase without a guardian's consent
   can be cancelled (민법 제5조). The rules are shown on the purchase screen and in the terms.
5. **Records** (전자상거래법 제6조, 시행령 제6조): payment and supply 5 years, contracts and withdrawals 5 years,
   complaints 3 years, ads 6 months. Script Properties cannot hold that and `forget` deletes an account's documents,
   so paid coins need the formal store first (docs/SERVER.md "Limits").
6. **Game rating** (게임산업진흥에 관한 법률 제21조 제1항): a game is rated before it is distributed or offered, by the
   게임물관리위원회 or a self-rating business (제21조의2; a store's IARC questionnaire covers only the copy that store
   distributes). Aimon ships from GitHub Releases and its own server, so it needs a GRAC rating before PvP and paid
   items open; the non-profit exception (제21조 제1항 제4호) ends when it charges money. Later content changes are
   reported (제21조 제5항). Distributing an unrated game is prohibited (제32조 제1항 제1호).
7. **Random items** (확률형 아이템, 같은 법 제33조 제2항, 시행령 제19조의2, in force 2024-03-22): every item paid for
   directly or indirectly whose result is random shows its kinds and their probabilities in the game, on its website
   and in ads. Since 2025-08-01 (제33조의2) the operator owes damages for a missing or false disclosure unless it
   proves no fault, up to 3 times for intent. There are no random items now; adding one means adding its table first: a catalog item carries `odds` (docs/SERVER.md "Shop"), the shop page
   shows the table under it, and `tools/notes_test.mjs` fails a random item without a table that adds up to 100.
8. **No cash-out**: coins never turn into money or move between accounts (running such an exchange as a business is
   prohibited, 같은 법 제32조 제1항 제7호, 시행령 제18조의3). Coins buy only Aimon's own items, so they are not a
   prepaid payment means under 전자금융거래법 제2조 제14호 (as amended, in force 2024-09-15: still only means used
   to buy from someone other than the issuer); that changes if coins ever pay third parties.
9. **Stores**: the Android app is an APK from GitHub Releases, so Google Play's billing rules do not apply. Listed on
   Google Play, digital items would go through Play Billing or, for users in Korea, Google's alternative billing
   (service fee 4 points lower; forcing one payment method is prohibited by 전기통신사업법 제50조 제1항 제9호, and on
   2026-10-28 the 방송미디어통신위원회 fined Google 42.9 billion won and Apple 20.81 billion won under it).
