# Tailmon's eight additional actions

These eight GPT Image sheets add original poses based on
[the bundled seated drawing](seated-reference.png). The source PNGs are
stored here. The [assembled clips](../animations/wanted) use grounded
poses, RIFE in-betweens and the bundled fur colours.

The pack keeps the original 24 routine IDs and 200 direct bridges. The
release strips executable symbols before checking the installed updater's
32 MiB limit.

## How to generate (ChatGPT, GPT Image)

1. Start a new chat for each action and attach
   [seated-reference.png](seated-reference.png) (the bundled sitting drawing).
2. Paste the **shared direction** below, then that action's prompt.
3. Save the result as `assets/tailmon/wanted/<action>.png`, unedited.
   If a drawing breaks identity (wrong colours, extra limbs, text), ask
   for that drawing again rather than editing it.
4. Run `tools/assemble_tailmon_routines.py` with `--wanted assets/tailmon/animations`
   and write the clips to `assets/tailmon/animations/wanted`. Repack `motion.bin`
   and check the release size. See [HISTORY](../../../HISTORY.md#build-and-check).

### Shared direction (paste first)

> Draw the same petite white kitten as in the attached picture, with blue
> eyes, yellow ridged gloves with dark claws, lavender ear tassels, pink inner
> ears and a lavender-banded plume tail. Match its ink, cel shading,
> proportions and the three-quarter view from the left. Output ONE square
> transparent PNG: a 2x2 grid of four separate full-body sprites, one per
> quadrant, at the same scale and the same ground line as the reference, with
> room for both ears and the tail. Order: top left, top right, bottom left,
> bottom right. Draw original poses for the movement below. No lettering,
> effects, shadows, props, floor or panel borders.

## The eight actions

### 1. sit-turn (turning round while seated)

[`sit-turn.png`](sit-turn.png) plays in `start_face` when she turns toward a
pointer behind her. The desktop anchor stays in place through the pivot.

> **sit-turn.** (1) seated as in the reference, weight shifting onto the
> rear paws; (2) front gloves lifted and stepping toward the viewer's right,
> body now in side view, head leading the turn; (3) seen from the
> three-quarter back as she pivots, tail sweeping around the hips, back of
> the head and both ear tassels visible; (4) seated again as the exact mirror
> of the reference, three-quarter view facing RIGHT.

### 2. stalk-wiggle (the crouch before a pounce)

[`stalk-wiggle.png`](stalk-wiggle.png) plays between watching a nearby pointer
and the crouch before the leap in `pounce`.

> **stalk-wiggle.** (1) sinking from the sit into a low crouch, eyes fixed
> on a point ahead on the ground; (2) belly almost on the floor, gloves
> tucked under the chest, hindquarters slightly raised, tail low with the tip
> flicking up; (3) the same crouch with the hindquarters shifted toward the
> viewer's left, hind feet treading; (4) hindquarters shifted toward the
> viewer's right, body coiled to spring. Eyes on the same point in all four.

### 3. cheek-rub (greeting rub)

[`cheek-rub.png`](cheek-rub.png) plays after some walk-ups to a resting pointer.

> **cheek-rub.** (1) seated, leaning forward with eyes half closed; (2)
> pressing the side of her cheek and the base of one ear against an
> invisible surface at head height just in front of her, eyes closed,
> content; (3) the rub continued along the same invisible surface so the
> side of her neck and shoulder follow, tail raised high with a curled tip;
> (4) straightening back toward the sit, eyes reopening with a pleased look.

### 4. lying-groom (washing while lying down)

[`lying-groom.png`](lying-groom.png) can replace a breath in the resting loaf.

> **lying-groom.** All four lying down in the loaf of the reference's
> resting pose: chest on the floor, hind legs folded under. (1) head lowered
> toward one yellow glove stretched forward on the floor; (2) eyes closed,
> tongue tip out, licking the top of that glove; (3) head turned back over
> the shoulder, licking the white flank; (4) head back to the front, glove
> tucked, eyes half closed.

### 5. sleep-paw (sleeping with a glove over her eyes)

[`sleep-paw.png`](sleep-paw.png) plays for some shifts during a nap.

> **sleep-paw.** All four asleep, curled up on the floor with the tail
> wrapped round the body and the eyes closed. (1) curled, head resting on
> the gloves; (2) one yellow glove sliding up over the eyes; (3) the glove
> resting over both eyes, the body slightly rounder as she breathes in;
> (4) the same with the body slightly flatter as she breathes out.

### 6. head-shake

[`head-shake.png`](head-shake.png) can follow an ear scratch or being carried.

> **head-shake.** (1) seated, ears swept back, eyes squeezed shut;
> (2) head turned sharply toward the viewer's left, both ear tassels flung
> the other way; (3) head turned sharply toward the viewer's right, tassels
> flung the opposite way; (4) head still, ears upright again, blinking.

### 7. chatter (watching a bird)

[`chatter.png`](chatter.png) can play when a pointer moves above her.

> **chatter.** (1) seated, gazing up and to the left with intent, ears
> forward; (2) jaw slightly open and lips drawn back in a quick chatter,
> tail tip twitching; (3) jaw closed, whiskers forward, still staring;
> (4) jaw open again, chattering, hindquarters slightly tensed.

### 8. tail-wrap (settling down content)

[`tail-wrap.png`](tail-wrap.png) can close a quiet bout before a rest or nap.

> **tail-wrap.** (1) seated as in the reference; (2) the tail sweeping
> forward around the hip; (3) the plume curled around the front so it lies
> over both rear paws in front of the gloves; (4) the same, eyes half
> closed in a content squint.

## Optional, hardest: a clean walk cycle

walk.png's swing cels (6-12) draw the hind legs inconsistently, so the
engine skips them (HISTORY, "steady hind legs"). A consistent cycle would let
her walk with every cel. Ask for a 4x4 grid of 16 sprites of ONE stride
walking toward the viewer's left, in order, each the next 1/16 of the
stride, with the two hind legs always clearly drawn (near leg darker
outline, far leg paler) and the same body height in all 16. Expect several
retries.
