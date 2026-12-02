# Art brief: Nyamo Egg (냐모 알) - stage 0

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image) and Gemini: run each prompt in both and Kim picks; nothing is drawn in code.

1. **Design**: the identity block alone, no attachment (the Claude-drawn guides were removed 2026-12-03 as bad art; the first approved stand pose becomes `reference@4x.png`). Ask for a turnaround sheet first, then the single stand pose.
2. Kim approves one stand pose; it replaces `reference@4x.png` (4x canvas, feet on the pivot) and `reference.png` (1x).
3. **Every later drawing**: a new chat per clip, attach the approved `reference@4x.png`, paste the identity block, then the pose block. If a drawing breaks the identity (colours, extra limbs, a forehead crescent, text), ask for it again; never fix it by hand.

Canvas 112 x 112 px at 1x (draw at 4x), pivot 56,104, stand height 64 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference, from step 3 on): Nyamo's egg (ChatGPT design, Kim's pick 2026-12-03): a smooth upright egg, the shell twilight teal (#3e6e7e) shading darker (#2c5260) on the far side, a broad cream crescent (#f4ebdd) that rises from the base and curves up the near side like Nyamo's crescent tail tip, two gold four-point stars (#f2c94c) inside the crescent's curve, a thick dark outline; no cracks, cap, band or other marks. Clean line art with flat cel shading (match the attached reference's shapes, colours and line weight when one is attached), in a three-quarter view facing the viewer's LEFT. Output ONE square transparent PNG with the character full-body at the reference's scale, standing on the same ground line, with clear room around the ears and tail. No floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character (no crescent on the forehead).

## Pose block (one per drawing)

> **<clip id>, drawing <n> of <count> (<key | breakdown | in-between at fraction f>).** <What moves, from which pose to which, what stays planted, where the eyes look, which parts lag 1-3 drawings behind.> Keep the feet that touch the ground exactly where they are in the reference.

## Hub poses (Kim approves these first)

1. `stand` - the reference itself, upright on its base.

## Egg clips

- `egg_idle` (loop, 6 drawings, 2400 ms): a slow rock of 2 degrees left and right about the base point; the
  shell's shading stays put; one of the two stars glints once per loop.
- `egg_wobble` (8 drawings, 800 ms): three swings, each smaller (8, 5, 2 degrees), the base never leaves the
  ground.
- `egg_hatch` (16-24 drawings, 2400 ms): a crack along the edge of the cream crescent, two more shakes, light through the crack,
  the top half lifts off and tips away; Nyamong's `evolve_in` starts on the same pivot.
