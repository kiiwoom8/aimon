# Art brief: Porong (포롱) - stage 2

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image); nothing is drawn in code.

1. **Design**: Kim's own drawing (2026-12-04, `source/kim-sit.png`) is a sitting pose with wide-spread wings and a long tail. On the 160 px canvas those reached past the edge, so ChatGPT edited it: the stand (`source/chatgpt-stand.png`, standing on all four paws, the wings held upright over her back like a resting butterfly, the tail curled up behind her) and the sit (`source/sit.png`, Kim's drawing with the same wings and tail). `reference@4x.png` / `reference.png` are fitted from the stand.
2. **Every later drawing**: a new ChatGPT chat per clip; attach the ruler sheet (`tools/aimon_sheet_canvas.py`) and the approved poses the plan names; paste the plan's prompt (`clips.plan.json`). If a drawing breaks the identity (colours, wing shape, wings spread sideways, extra limbs, text), ask again; never fix it by hand.

Canvas 160 x 160 px at 1x (draw at 4x), pivot 80,152, stand height 116 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference): a small cream fairy mouse about two heads tall: cream fur (#fdf0e9) with a fluffy cream chest bib and a fluffy forelock tuft, very big round ears with pink insides (#fcbec3), a white five-petal blossom with a yellow heart centre and two green leaves on her far ear, big round rainbow eyes (purple, pink, yellow, green and blue gradient, white highlights) with dark lashes, a tiny pink nose, a happy open smile, long thin whiskers, pink blush, slim legs with small round paws, two pastel iridescent butterfly wings (pink, lavender, yellow, mint and sky blue, white swirls and white dots) held upright and close together over her back, never spread out sideways, and a thin pink tail curled up behind her rump with a white blossom at its tip. Clean brown line art (#7e4e50) with soft cel shading, matching the reference's shapes, colours and line weight, in a three-quarter view with the body facing the viewer's LEFT; the head faces the same way as the body, upright and level. Transparent background; no floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character.

## Hub poses

1. `stand` - the reference.
2. `sit` - Kim's sitting pose: rear down, front legs straight, chest bib forward, wings upright, tail curled behind.
3. `lie` - resting like a sleeping kitten: legs folded under, head resting on the front paws, muzzle toward the viewer's left, eyes closed, wings folded upright over her back, tail curled around the rump.
4. `hang` - held by the scruff, legs dangling, wings folded upright close behind, tail hanging with its tip curled, head level facing the body's way, eyes wide.
5. `ready` - battle stance: head lowered in line with the body, front legs braced apart, weight forward, eyes narrowed at the opponent (viewer's left), wings raised upright, tail up.

## Motion notes

- The wings are light: they flutter a little on every move, lag 1-2 drawings behind the body and settle; they stay folded upright and never spread sideways (the canvas is 160 px wide).
- The big ears flop with the same lag; the curled tail sways, its blossom bobbing.
- Paws that touch the ground stay planted exactly.

Clip prompts: `clips.plan.json` (from Dambi's plan, rewritten for a fairy mouse).
