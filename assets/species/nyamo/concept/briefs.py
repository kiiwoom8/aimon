"""Writes assets/species/nyamo/art/<form>/brief.md for every form of the Nyamo line.

  python assets/species/nyamo/concept/briefs.py assets/species/nyamo
"""
import json
import sys
from pathlib import Path

LINE = Path(sys.argv[1])
sp = json.loads((LINE / "species.json").read_text(encoding="utf-8"))
forms = {f["id"]: f for f in sp["forms"]}

COMMON = ("Clean line art with flat cel shading (match the attached reference's shapes, colours and line weight when one is attached), in a three-quarter view "
          "facing the viewer's LEFT. Output ONE square transparent PNG with the character full-body at the "
          "reference's scale, standing on the same ground line, with clear room around the ears and tail. No floor, "
          "shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing "
          "franchise character (no crescent on the forehead).")

IDENTITY = {
    "nyamo-egg": "Nyamo's egg (ChatGPT design, Kim's pick 2026-12-03): a smooth upright egg, the shell twilight "
                 "teal (#3e6e7e) shading darker (#2c5260) on the far side, a broad cream crescent (#f4ebdd) that rises "
                 "from the base and curves up the near side like Nyamo's crescent tail tip, two gold four-point stars "
                 "(#f2c94c) inside the crescent's curve, a thick dark outline; no cracks, cap, band or other marks",
    "nyamong": "Nyamo as a very young kitten (ChatGPT design, Kim's pick 2026-12-03): a big round head on a small "
               "body, twilight-teal fur (#3e6e7e, shade #2c5260) with fluffy tufts on the crown and cheeks, large "
               "pointed ears with peach linings (#f6b59b), big amber eyes (#e8a33d) with white highlights, a cream "
               "muzzle with a tiny dark nose and a small open mouth, a soft pink blush, three gold four-point star "
               "freckles (#f2c94c) on the far cheek, a scalloped cream ruff (#f4ebdd), a cream belly, short legs "
               "with cream front paws, and a short tail that curls up to a cream crescent tuft",
    "nyamo": "a small round kitten about two heads tall: twilight-teal fur (#3e6e7e) with darker shading "
             "(#2c5260), a cream muzzle, belly patch and front socks (#f4ebdd), a scalloped cream ruff around the "
             "neck like a fluffy scarf, big pointed ears with peach linings (#f6b59b), large amber eyes (#e8a33d) "
             "with two white highlights, three tiny gold star freckles (#f2c94c) on the near cheek, a soft pink "
             "blush, short stubby legs and a curved tail ending in a cream crescent-shaped tuft",
    "dalmaru": "a sturdy young cat, Nyamo grown strong: deep slate-teal fur (#355f6e, shade #26444f), a thicker "
               "cream ruff (#f1e6d2), a round gold full-moon disc (#f2c94c) with two darker craters resting on the "
               "chest, notched ear tips with peach linings, small gold crescent marks on the near legs, longer "
               "solid legs with cream front socks, a thick tail with a large cream crescent tuft, amber eyes",
    "byeolnyang": "a slender, quick young cat, Nyamo grown light: deep night-blue fur (#33557f, shade #243d5e), a "
                  "light cream ruff, tall pointed ears with peach linings, amber eyes with four-point star "
                  "highlights, gold star freckles on the cheek, four small pale-gold stars (#f7e08a) along the back, "
                  "long thin legs with cream front socks, a long tail whose tip splits into a cream crescent and a "
                  "smaller gold crescent",
    "dalbawi": "a large guardian cat: slate-teal fur (#2f5563, shade #203c46), a big cream ruff (#efe3cc), the gold "
               "full-moon disc on the chest, three rounded pale moonstone plates (#b9c7d3, white glints) along the "
               "shoulders and back, notched ears, heavy legs with gold crescent marks, a thick crescent-tufted "
               "tail, amber eyes",
    "eunhanyang": "an elegant star cat: deep galaxy-blue fur (#2c4a78, shade #1f3559), a cream ruff, tall ears, a "
                  "gold four-point star on the forehead, star-highlight amber eyes, six pale-gold stars along the "
                  "back, long legs, and a long ribbon tail ending in an opaque pale star-veil (#e6ecf7) with three "
                  "small gold stars and a cream crescent",
    "wolgung": "the apex moon guardian: deep slate-teal fur (#2a4d5a, shade #1c3640), a huge mane-like cream ruff, "
               "a large gold crescent floating behind the head like a halo, the gold full-moon disc on the chest, "
               "four moonstone plates (#c3d0db) along the shoulders and back, notched ears, powerful legs with gold "
               "crescent marks, a thick crescent-tufted tail, amber eyes",
    "byeolbada": "the apex star cat: deep night-blue fur (#26406b, shade #1a2d4d), a cream ruff, very tall ears, a "
                 "gold four-point star on the forehead, star-highlight amber eyes, seven pale-gold stars along the "
                 "back and a small gold constellation drawn on the flank, long elegant legs, and a long comet tail "
                 "sweeping up over the back, its tip a gold five-point star with an opaque pale streak (#eef2fa)",
}

HUBS = {
    0: ["`stand` - the reference itself, upright on its base."],
    1: ["`stand` - the reference.", "`sit` - sitting on its haunches, front paws together, tail curled round the side, ears relaxed.",
        "`lie` - curled up like a soft loaf, eyes closed, ears down, the crescent tail curled to the front.",
        "`hang` - held by the scruff, body hanging slightly long, paws and tail dangling.",
        "(no `ready`: a baby does not battle)"],
    2: ["`stand` - the reference.", "`sit` - rear down, front legs straight, ruff resting on the chest, tail curled "
        "around the front paws.", "`lie` - loaf: legs tucked, chin on the ruff, eyes closed, tail along the body.",
        "`hang` - held by the scruff behind the ears, legs dangling, tail hanging down, eyes wide.",
        "`ready` - battle stance: low, weight forward on the front legs, ears forward, eyes on the opponent (to the "
        "viewer's left), tail up in an S."],
    3: ["`stand` - the reference.", "`ready` - the form's battle stance (moon branch: square and low, chest disc "
        "forward; star branch: on the toes, tail high and curved).",
        "`lie` - the faint end pose: on the side, eyes closed (also its rest pose if the display item ships)."],
}
HUBS[4] = HUBS[3]
HUBS[5] = HUBS[3]

FIRST_CLIPS = """
## First three clips to approve (docs/ANIMATION.md 8, 9.2)

Draw the keys first; in-betweens come only after Kim approves the keys. Each line is one drawing.

### `idle_breath` (loop, 8 drawings, 2400 ms, planted)
1. stand (the reference) - chest at rest.
2. chest and shoulders 1 % higher, ruff lifting with them; ears unchanged.
3. top of the breath: chest 2 % higher, head up 1 px; ears tilt back slightly.
4. hold the top (ears settle forward again one drawing after the chest).
5. chest lowering, ruff following one drawing later.
6. chest at rest, ruff still slightly raised.
7. ruff settles; the tail tip curls a little.
8. as 1, tail tip back (the loop closes on drawing 1).

### `walk` (loop, 8 drawings, 800 ms, travel)
Contact (near front leg forward, far hind leg back) -> down (body 2 px lower, weight on the front leg) -> passing
(legs under the body) -> up (body 2 px higher, near hind leg pushing) -> contact on the other diagonal -> down ->
passing -> up. Head bobs half as much as the body and one drawing later; the tail swings opposite to the hips;
the crescent tuft trails the tail by one drawing. Feet in contact stay on the ground line; the host moves the window
one stride (the distance the planted foot slides back) per cycle.

### `sit_down` (6 drawings, 500 ms, planted)
1. stand. 2. weight shifts back, head rises (anticipation). 3. hips lower halfway, front legs straight.
4. hips on the ground, ruff bounces up. 5. ruff settles, tail sweeps forward. 6. sit (the hub), tail around the
front paws. The front feet never move.
"""

EGG_CLIPS = """
## Egg clips

- `egg_idle` (loop, 6 drawings, 2400 ms): a slow rock of 2 degrees left and right about the base point; the
  shell's shading stays put; one of the two stars glints once per loop.
- `egg_wobble` (8 drawings, 800 ms): three swings, each smaller (8, 5, 2 degrees), the base never leaves the
  ground.
- `egg_hatch` (16-24 drawings, 2400 ms): a crack along the edge of the cream crescent, two more shakes, light through the crack,
  the top half lifts off and tips away; Nyamong's `evolve_in` starts on the same pivot.
"""

for fid, f in forms.items():
    st = f["stage"]
    lines = [f"# Art brief: {f['name']['en']} ({f['name']['ko']}) - stage {st}", "",
             "Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 "
             "(original designs only). Every image comes from ChatGPT (GPT Image) and Gemini: run each prompt in both "
             "and Kim picks; nothing is drawn in code.", "",
             "1. **Design**: the identity block alone, no attachment (the Claude-drawn guides were removed 2026-12-03 as "
             "bad art; the first approved stand pose becomes `reference@4x.png`). Ask for a turnaround sheet first, "
             "then the single stand pose.",
             "2. Kim approves one stand pose; it replaces `reference@4x.png` (4x canvas, feet on the pivot) and "
             "`reference.png` (1x).",
             "3. **Every later drawing**: a new chat per clip, attach the approved `reference@4x.png`, paste the "
             "identity block, then the pose block. If a drawing breaks the identity (colours, extra limbs, a forehead "
             "crescent, text), ask for it again; never fix it by hand.", "",
             f"Canvas {f['canvas'][0]} x {f['canvas'][1]} px at 1x (draw at 4x), pivot {f['pivot'][0]},{f['pivot'][1]}, "
             f"stand height {f['body_height']} px.", "",
             "## Identity block (paste first, every time)", "",
             f"> Draw this original character (attached: the approved reference, from step 3 on): {IDENTITY[fid]}. {COMMON}", "",
             "## Pose block (one per drawing)", "",
             "> **<clip id>, drawing <n> of <count> (<key | breakdown | in-between at fraction f>).** <What moves, "
             "from which pose to which, what stays planted, where the eyes look, which parts lag 1-3 drawings "
             "behind.> Keep the feet that touch the ground exactly where they are in the reference.", "",
             "## Hub poses (Kim approves these first)", ""]
    lines += [f"{i + 1}. {h}" for i, h in enumerate(HUBS[st])]
    if fid == "nyamo":
        lines.append(FIRST_CLIPS)
    if st == 0:
        lines.append(EGG_CLIPS)
    if st >= 3:
        lines += ["", "## Clips", "",
                  "Battle and evolve clips (assets/species/clips.json): `battle_enter`, `battle_idle`, the attack clips "
                  "its moves name (server/Battle.js MOVES), `guard`, `hit_light`, `hit_heavy`, `faint`, `victory`, "
                  "`evolve_out` / `evolve_in` (800 ms each in battle). Effects are a separate layer "
                  "(docs/ANIMATION.md 6). Life clips only when the display item ships."]
    out = LINE / "art" / fid / "brief.md"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8")
    print(out)
