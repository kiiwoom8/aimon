# Art brief: Dambi (담비) - stage 2

Rules: docs/ANIMATION.md (canvas and pivot per stage, timing, motion rules) and docs/SPECIES.md 1 (original designs only). Every image comes from ChatGPT (GPT Image); nothing is drawn in code.

1. **Design**: Kim's own stand pose (2026-12-02) had the head turned toward the viewer's right, chin up and tilted, on a body facing left (Kim 2026-12-04: "dambi's neck is always twisted"). The stand is a ChatGPT edit of it that only turns the head the body's way (`source/chatgpt-stand.png`; the twisted first version is in git history); `reference@4x.png` / `reference.png` are fitted from it (`tools/aimon_fit_reference.py`).
2. **Every later drawing**: a new ChatGPT chat per clip; attach the ruler sheet (`tools/aimon_sheet_canvas.py`) and the approved poses the plan names; paste the plan's prompt (`clips.plan.json`). If a drawing breaks the identity (colours, horn shape, extra limbs, text), ask again; never fix it by hand.

Canvas 160 x 160 px at 1x (draw at 4x), pivot 80,152, stand height 116 px.

## Identity block (paste first, every time)

> Draw this original character (attached: the approved reference): a small fawn about two and a half heads tall: peach-coral fur (#ef9483) with lighter salmon shading, a cream (#fbe3d2) face mask, muzzle, fluffy chest bib and lower legs, three cream oval spots on the rump, a short fluffy upturned tail with a cream underside, a small cream forelock tuft, large drooping leaf-shaped ears with cream insides, and two long glossy ribbon-like horns that rise from the top of the head and curl back into big open loops (peach #fcd2b4 shading into pink #f7b9c4, white highlights). Big dark maroon eyes (#572534) with lashes and a warm highlight, a small dark brown nose, a soft pink blush, slim legs with dark brown hooves (#5a3030). Clean brown line art with flat cel shading, matching the reference's shapes, colours and line weight, in a three-quarter view with the body facing the viewer's LEFT. The head faces the same way as the body (three-quarter, muzzle to the viewer's left), the neck straight and in line with the body, the head upright and level (no tilt, chin not raised), the eyes looking where the body faces; never a head turned toward the viewer or the right while the body faces left. Transparent background; no floor, shadow, glow, effects, props, text or border. Original character: do not make it resemble any existing franchise character.

## Hub poses

1. `stand` - the reference.
2. `sit` - rear down like a sitting fawn, front legs straight, chest bib forward, tail tucked, ribbon horns as in the reference, head upright facing the body's way (viewer's left), eyes open looking ahead to the left.
3. `lie` - resting fawn: legs folded under the body, head low and relaxed, muzzle toward the viewer's left in line with the body, eyes closed, ears drooping, horns resting back.
4. `hang` - held by the scruff of the neck, legs dangling straight down, ears and horns drooping a little, head level and facing the body's way (viewer's left), eyes wide.
5. `ready` - battle stance: head lowered with the horns forward, in line with the body, front legs braced apart, weight forward, eyes narrowed at the opponent (viewer's left), tail up.

## Motion notes

- The ribbon horns are soft and springy: they lag 1-2 drawings behind every head move and overshoot a little before settling.
- The ears flop with the same lag; the tail flicks.
- Hooves that touch the ground stay planted exactly.

Clip prompts: `clips.plan.json` (from Nyamo's plan, rewritten for a fawn).
