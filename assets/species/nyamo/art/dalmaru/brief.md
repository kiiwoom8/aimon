# Art brief: Dalmaru (달마루) - stage 3

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image) and Gemini: run each prompt in both and Kim picks; nothing is drawn in code.

1. **Design**: the identity block alone, no attachment (the Claude-drawn guides were removed 2026-12-03 as bad art; the first approved stand pose becomes `reference@4x.png`). Ask for a turnaround sheet first, then the single stand pose.
2. Kim approves one stand pose; it replaces `reference@4x.png` (4x canvas, feet on the pivot) and `reference.png` (1x).
3. **Every later drawing**: a new chat per clip, attach the approved `reference@4x.png`, paste the identity block, then the pose block. If a drawing breaks the identity (colours, extra limbs, a forehead crescent, text), ask for it again; never fix it by hand.

Canvas 176 x 176 px at 1x (draw at 4x), pivot 88,168, stand height 136 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference, from step 3 on): a sturdy young cat, Nyamo grown strong: deep slate-teal fur (#355f6e, shade #26444f), a thicker cream ruff (#f1e6d2), a round gold full-moon disc (#f2c94c) with two darker craters resting on the chest, notched ear tips with peach linings, small gold crescent marks on the near legs, longer solid legs with cream front socks, a thick tail with a large cream crescent tuft, amber eyes. Clean line art with flat cel shading (match the attached reference's shapes, colours and line weight when one is attached), in a three-quarter view facing the viewer's LEFT. Output ONE square transparent PNG with the character full-body at the reference's scale, standing on the same ground line, with clear room around the ears and tail. No floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character (no crescent on the forehead).

## Pose block (one per drawing)

> **<clip id>, drawing <n> of <count> (<key | breakdown | in-between at fraction f>).** <What moves, from which pose to which, what stays planted, where the eyes look, which parts lag 1-3 drawings behind.> Keep the feet that touch the ground exactly where they are in the reference.

## Hub poses (Kim approves these first)

1. `stand` - the reference.
2. `ready` - the form's battle stance (moon branch: square and low, chest disc forward; star branch: on the toes, tail high and curved).
3. `lie` - the faint end pose: on the side, eyes closed (also its rest pose if the display item ships).

## Clips

Battle and evolve clips (assets/species/clips.json): `battle_enter`, `battle_idle`, the attack clips its moves name (server/Battle.js MOVES), `guard`, `hit_light`, `hit_heavy`, `faint`, `victory`, `evolve_out` / `evolve_in` (800 ms each in battle). Effects are a separate layer (docs/ANIMATION.md 6). Life clips only when the display item ships.
