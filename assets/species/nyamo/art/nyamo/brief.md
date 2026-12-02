# Art brief: Nyamo (냐모) - stage 2

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image) and Gemini: run each prompt in both and Kim picks; nothing is drawn in code.

1. **Design**: the identity block alone, no attachment (the Claude-drawn guides were removed 2026-12-03 as bad art; the first approved stand pose becomes `reference@4x.png`). Ask for a turnaround sheet first, then the single stand pose.
2. Kim approves one stand pose; it replaces `reference@4x.png` (4x canvas, feet on the pivot) and `reference.png` (1x).
3. **Every later drawing**: a new chat per clip, attach the approved `reference@4x.png`, paste the identity block, then the pose block. If a drawing breaks the identity (colours, extra limbs, a forehead crescent, text), ask for it again; never fix it by hand.

Canvas 160 x 160 px at 1x (draw at 4x), pivot 80,152, stand height 120 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference, from step 3 on): a small round kitten about two heads tall: twilight-teal fur (#3e6e7e) with darker shading (#2c5260), a cream muzzle, belly patch and front socks (#f4ebdd), a scalloped cream ruff around the neck like a fluffy scarf, big pointed ears with peach linings (#f6b59b), large amber eyes (#e8a33d) with two white highlights, three tiny gold star freckles (#f2c94c) on the near cheek, a soft pink blush, short stubby legs and a curved tail ending in a cream crescent-shaped tuft. Clean line art with flat cel shading (match the attached reference's shapes, colours and line weight when one is attached), in a three-quarter view facing the viewer's LEFT. Output ONE square transparent PNG with the character full-body at the reference's scale, standing on the same ground line, with clear room around the ears and tail. No floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character (no crescent on the forehead).

## Pose block (one per drawing)

> **<clip id>, drawing <n> of <count> (<key | breakdown | in-between at fraction f>).** <What moves, from which pose to which, what stays planted, where the eyes look, which parts lag 1-3 drawings behind.> Keep the feet that touch the ground exactly where they are in the reference.

## Hub poses (Kim approves these first)

1. `stand` - the reference.
2. `sit` - rear down, front legs straight, ruff resting on the chest, tail curled around the front paws.
3. `lie` - loaf: legs tucked, chin on the ruff, eyes closed, tail along the body.
4. `hang` - held by the scruff behind the ears, legs dangling, tail hanging down, eyes wide.
5. `ready` - battle stance: low, weight forward on the front legs, ears forward, eyes on the opponent (to the viewer's left), tail up in an S.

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
