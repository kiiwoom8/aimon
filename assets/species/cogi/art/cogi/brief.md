# Art brief: Cogi (코기) - stage 2

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image); nothing is drawn in code.

1. **Design**: Kim's own drawing (2026-12-04, `source/kim-stand.png`) is the stand, unchanged. The pose is 1.3 times as wide as tall, so the form's body_height is 112 (the stage's minimum) and the far ear tip comes within 3 px of the canvas edge. `reference@4x.png` / `reference.png` are fitted from it.
2. **Every later drawing**: a new ChatGPT chat per clip; attach the ruler sheet (`tools/aimon_sheet_canvas.py`) and the approved poses the plan names; paste the plan's prompt (`clips.plan.json`). If a drawing breaks the identity (colours, the wheels turning into paws, the key missing, extra limbs, text), ask again; never fix it by hand.

Canvas 160 x 160 px at 1x (draw at 4x), pivot 80,152, stand height 112 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference): a small wind-up tin toy puppy of riveted light silver-grey metal plates (#d5c1bd shading to #989a9a), long floppy ears with teal (#67999c) tips, a teal stripe over the head and a teal panel on the shoulder, glowing cyan square eyes (#a0f8f8), a cream muzzle (#f9ead9) with a small dark nose and a happy open smile, pink blush, a dark collar with a gold gear (#f3bd6c), a gold gear on the hip, a gold wind-up key upright on the back, a short tail, and four teal wheels with gold hubcaps (a slash on each) instead of paws. Clean dark brown line art (#4c2c22) with flat cel shading, matching the reference's shapes, colours and line weight, in a three-quarter view with the body facing the viewer's LEFT; the head faces the same way as the body, upright and level. Transparent background; no floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character.

## Hub poses

1. `stand` - the reference (Kim's drawing).
2. `sit` - the rear lowered onto the back wheels, front legs straight on the front wheels, chest up, key upright.
3. `lie` - lying flat like a sleeping dog: belly down, wheels tucked under, head low in front, eyes closed (curved lines), ears drooping, key upright.
4. `hang` - held by the scruff, legs dangling with the wheels hanging free, ears drooping a little, head level facing the body's way, eyes wide.
5. `ready` - battle stance: head lowered in line with the body, front wheels braced apart, eyes narrowed to rectangles at the opponent (viewer's left), ears swept back, tail up.

## Motion notes

- Cogi rolls, never walks: the walk and run cycles turn all four wheels (the hubcap slashes rotate), the body bobs, the wind-up key turns.
- The long ears and the short tail lag 1-2 drawings behind the body and settle.
- Wheels that touch the ground stay planted exactly in planted clips.

Clip prompts: `clips.plan.json` (from Dambi's plan, rewritten for a wind-up tin puppy).
