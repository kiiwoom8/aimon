# Aimon animation standard

Every Aimon form (docs/SPECIES.md) is animated to this standard. The bar is the owner's (2026-11-30): **natural
and smooth, never sloppy or awkward**. Each rule below comes from a fault already seen in playback (HISTORY.md:
Tailmon's stutters, RIFE doubles, sliding feet, face distortion, jumps when grabbed). The machine-readable half
is `assets/species/clips.json` (clip set, timing ranges, thresholds). `tools/aimon_anim_check.py` checks every
clip against it, and the release fails when a species does not pass (section 9).

## 1. What a form delivers

- **Hub poses**: the approved key drawings everything starts and ends on. Egg: `stand`. Baby: `stand`, `sit`,
  `lie`, `hang`. Partner: `stand`, `sit`, `lie`, `hang`, `ready`. Battle forms: `stand`, `ready`, `lie`.
- **Clips by stage** (clips.json `stages`.roles): the egg 3 `egg` clips; the baby the 27 `life` clips and the
  `evolve` pair; the partner `life`, the 10 `battle` clips and `evolve`; battle forms (evo3-5) `battle` and
  `evolve` (and `life` once the planned display item keeps them on screen).
- **One reference drawing**: the `stand` pose at final scale and colours, made with ChatGPT or Gemini and approved by
  Kim. It is the identity, scale and colour reference for every clip of the form.
- **At least 1,000 distinct animation images per shipped Aimon form** (Kim, 2026-12-01). Approved drawings and checked
  in-betweens both count. A held, shifted or mirrored copy of a drawing counts once. Eggs (stage 0) are exempt
  (Kim, 2026-12-02: "exempt eggs"): three short clips (idle rock, wobble, hatch) give about 200.

## 2. Canvas, scale, pivot, facing

| Stage | Canvas (px at 96 dpi) | Pivot (ground contact) | body_height |
|---|---|---|---|
| 0 egg | 112 x 112 | 56, 104 | 56-72 |
| 1 baby | 128 x 128 | 64, 120 | 72-88 |
| 2 partner (on screen) | 160 x 160 | 80, 152 | 112-128 |
| 3 awakened | 176 x 176 | 88, 168 | 128-144 |
| 4 ascended | 208 x 208 | 104, 200 | 150-170 |
| 5 apex | 240 x 240 | 120, 232 | 176-200 |

The hold point (where a finger or the pointer holds her) is the canvas centre, a fifth of the body down from its
top, unless the form sets `hold_point`. Match the head scale in the standing and hanging poses and leave room for
the dangling paws and tail. Lift and landing use the same endpoint drawings as the standing and hanging loops.

- The **pivot** is the ground contact point and is the same pixel in every drawing of every clip of the form.
  Hosts place the window by the pivot, so a clip that moves its feet off the pivot makes the pet slide.
- Draw at 4x (448 to 768 px cells) and reduce with a premultiplied-alpha Lanczos filter; ship 1x and 2x.
  HiDPI screens get the 2x cells, never an upscaled 1x.
- Ground line 8 px above the cell bottom; at least 4 px of empty border on the other sides (the check fails at 2 px).
- **Head ruler** (Kim, 2026-12-01: sizes kept changing between animations however often the image tool was asked to
  fix them). The character's size is the size of her head, and the pipeline sets it; it is never asked of the image
  tool. Every form with clips names its iris colour in `head_ruler` (find it with
  `python tools/aimon_head_scale.py ruler <species.json> <form>`). The height of the larger eye is the ruler: a head
  turn narrows an eye but keeps its height. Body outline and height are no ruler across poses, because sitting is
  compact, sleeping curls and running stretches. Before the fix the outline-matched art had the sleeping head 8 %
  too large, the walk and the hanging head 5-6 % too small and the run 8 % larger than the walk.
- **Facing**: three-quarter view facing the viewer's left. Facing right is the mirror. A form with left/right
  different markings sets `asymmetric: true` and ships drawn right-facing clips.
- Transparent RGBA, straight colours in the source PNGs (the bake premultiplies). No floor, shadow, glow, text or
  effects in body drawings; shadows and effects are separate layers (section 6).
- Colour identity: the form's `palette` and reference. A clip may not drift from the reference's colour histogram
  by more than `colour_shift` (12 %).

## 3. Timing

- Author moving keys near 33 ms apart and quiet gestures near 50-67 ms apart. Keep the original clip duration and
  any intentional holds. Android follows display refreshes up to 60 fps and only redraws when the picture changes.
- **The pack plays on the 60 Hz grid** (Kim 2026-12-02: transitions "seem to be stutter rather than smooth"). Each
  drawing is shown for a whole number of refreshes: authored times are rounded cumulatively onto the grid, and
  every gap between two drawings (a loop's seam included) is filled with RIFE in-betweens at exactly k/n, so moves
  run on ones (`tools/aimon_dense_motion.py`). The core samples each refresh at its middle (`sp_elapsed`). Before
  the fix, drawings timed 20/25/37 ms were shown 1, 2 and 3 refreshes in turn, and the walk cycle's last drawing
  was held 100 ms every 0.8 s.
- **Shown as drawn.** The PC shows a species pack's drawings as they are (`secretary.c` `tween_step`; `smooth`
  only places a walk by sub-pixels), like the phone. Until 2026-12-03 it eased from the picture on screen into each
  new drawing at the pace of the last two, so the drawing after every hold came up as a 50 % double: in Nyamo's
  walk two whole cats after the 67 ms hold, two paws after the 50 ms ones, 6 refreshes per 0.8 s stride (screen
  capture; Kim: "look at that blurred foot"). The old Tailmon sheets still ease.
- A drawing shown longer than 100 ms is a **hold**. Holds are allowed only on key poses (the far point of a look,
  the top of a stretch, the end of a recovery), never in the middle of a move. More than a quarter of a clip's
  drawings held is reported as stepping.
- **Spacing, never linear**: a move eases out of its start (2-3 drawings close together), travels (wider
  spacing), and eases into its end (2-3 close drawings). A move of more than 15 % of body height in fewer than 3
  drawings is a pop and fails the check.
- Lengths come from clips.json (`ms`, `drawings`). Too short reads rushed (the owner: "consecutive actions feel
  rushed"), too long reads floaty; stay inside the range.
- Battle: the impact drawing is marked in the clip's timing; the host holds it 50-80 ms (hit-stop) while the
  target's hit reaction starts on the same refresh.

## 4. Motion rules (each one is checkable)

1. **Weight and contact.** Planted feet stay on the pivot: at most 1.2 % of body height per drawing and 3 % over
   a clip (`pivot_step`, `pivot_total`). A walk moves the body at the speed its feet push: the host moves the
   window `stride_px` per cycle, the same distance the planted foot travels backwards in the drawings.
2. **Anticipation.** Every action that moves the body more than 15 % of its height starts with at least 2
   drawings in the opposite direction (crouch before a hop, wind-up before an attack, weight shift before a step).
3. **Follow-through and overlap.** Appendages (ears, tail, wings, hair) arrive 1-3 drawings after the body and
   overshoot by a small amount before settling. Nothing stops dead on the same drawing as the body.
4. **Arcs.** Heads, paws and tails travel on arcs. A straight-line in-between between two arc points is a fault.
5. **Squash and stretch** keep the volume: at most 8 % height change on landing or hopping, the width grows by the
   same amount. Area may change at most 12 % between drawings (`area_step`), except on clips with contact `free`.
6. **Settle.** After every big move, 2-4 drawings of settling (tail, ears, breathing) before the next action.
7. **Eyes.** Blinks are 3-5 drawings and are never interpolated. The face keeps its proportions in every
   in-between (no face distortion).
8. **One body.** No in-between may show two overlapping versions of a part. See-through pixels inside the body
   must stay below 7 % (`ghost_fraction`, the RIFE double the owner reported). Draw that in-between instead.
   The paws too: a paw RIFE cannot follow fades into a see-through smear with no outline, which the whole-body
   measures average away. `paw_blur` is the share of inked pixels in the lowest quarter of the body that are
   see-through (alpha 13-234): drawn keys 3-7 %, clean in-betweens up to 14 %, the smears Kim saw in Nyamo's walk
   (drawings 38-40) 19-26 % (2026-12-03, "look at that blurred foot"). An in-between may be at most
   `paw_blur_margin` (13 points) above the blurrier of its two drawings. The packer reads RIFE's raw output, about
   1.25x the packed value (the palette rounds faint alpha); 13 points drops those smears and keeps the faint
   mid-stride in-betweens, whose loss turned the walk into five holds per stride. A dropped in-between shows the
   drawing nearest in time, so a gap RIFE cannot fill changes pose at its middle.
9. **Loops** close: the change from the last drawing to the first is at most 1.6x the clip's median step.
10. **Scale: one head size in every drawing.** `python tools/aimon_head_scale.py fit <species.json> <form>` sets it
    after every change to the art (`tools/aimon_build_plan.py` runs it), and the checker fails any hub or clip still
    more than 3 % off (`head_scale_drift`). Each factor is measured where the comparison is valid:
    - The standing reference is the truth.
    - Hubs with open, neutral eyes (`sit`, `hang`) and cycles with a pose of their own (`walk`, and `run`, marked
      `own_pose`) are fitted by eye height. A gait travels (the window moves), so a walk or run that cannot grow about the ground pivot
      without leaving the canvas grows about its own horizontal middle instead (Cogi, whose stand sits 3 px from the
      left edge); `place` lays its seams afterwards.
    - Hubs without neutral eyes (`lie`, always: closed; `ready`: a squint; `head_ruler.expression_hubs`) are fitted
      through the clips that join them to a fitted hub (`lie_down`, `get_up`, `battle_enter`). A clip is one
      generation at one scale, so its far end takes the factor its measured end needs. (Dambi's new lie, 2026-12-04:
      her hooves matched the iris colour and the lie was blown up 25 % until lie left the eye fit for good.)
    - `head_ruler.pin` keeps hubs exactly as drawn and eases their clips onto them instead, for a hub whose joining
      sheets drew it at the wrong size: Dambi's lie_down and battle_enter sheets drew their ends 10-15 % larger in
      the head than the stand (compare the heads side by side before trusting a chained factor).
    - A transition's first and last drawings are compared with the fitted hub drawing by outline (the same pose,
      so the outline is exact), and the drawings in between ease (smoothstep) from one factor to the other. Both
      ends land on their hubs, and a sheet that drifted in size from one end to the other comes out straight.
    - A hub's own cycle (breath, sway, sleep) matches its hub by outline. Evolve and egg clips take one factor.

    Every drawing is rescaled about the ground pivot, placed to the sub-pixel, in premultiplied alpha at 4x. A
    held pose scales about its own middle. If a pose cannot reach its size inside the canvas, nothing is written:
    lower the form's `body_height` (`--body-height`, within the stage's range, in the same single resample) or
    redraw the pose more compact. Nyamo is 116 (was 120), because her hanging pose at the true head size is
    155 px tall. The packer never rescales a pose (`tools/aimon_pack_scale.py` checks the packed pixels against
    the art).

    **Seams.** `python tools/aimon_head_scale.py place <species.json> <form>` lays every clip's ends on the hub
    drawings they join. Each end is registered on its hub drawing by outline cross-correlation, to the sub-pixel.
    The hub drawings get one sideways shift each, solved by least squares (stand stays), so a clip with planted
    feet needs as little correction inside it as possible.
    A hub's own loop (idle_breath, idle_sit, sleep_loop, hang_loop, battle_idle) is laid on its hub drawing by the same
    outline registration and moves with the hub; `seams` reports and fails a loop that sits more than `seam_drift`
    off (2026-12-03: Damkong's sleep_loop sat 12.7 % and idle_sit 5.7 % of body height beside their hub drawings,
    which popped at every lie and sit clip). Each clip then eases from its first end's shift to its
    last; a planted clip that starts and ends on the same hub (guard, groom) takes one shift, the mean of its two
    ends' (easing slid Dambi's guard 2 px, more on every run, 2026-12-04). Shifts are whole 4x pixels, so nothing is resampled. Before the fix the clips were anchored one by one
    (front toes, foot contact, centre): the lie drawing sat 16 % of body height away from where every lie clip put
    her, and sit 7-8 %.

    **Ends on the hub's own drawing.** A clip's first and last drawings are replaced by the hub drawing itself when
    they are meant as that pose (outline IoU >= 0.75 and the same eye state: both open with the iris height within
    0.75-1.33, or both closed; a blink's half-open last drawing is not the hub, a pose drawn with the lids a little
    low is; 2026-12-03: at 0.85-1.18 Damkong's sit_down, stand_up and turn ends stayed their own drawings, 3.6-7.6 %
    narrower than the stand drawing, and popped in the replay). `place --force-ends clip:first|last` puts the hub
    drawing at an end even when the art check then names a planted foot a pixel off; run
    `tools/aimon_align_front.py <clip>` right after. The swap is kept only if the clip still passes the art check it passed without it. Kim (2026-12-02)
    saw every return to the idle drawing change her size: the clips' own drawings of the standing pose matched it in
    outline area but were 4-7 % wider and 1-4 % taller, with a 3-8 % smaller head. The playback check compares width
    and height at every clip change for that reason (`playback_seam_shape`).

    **One head size from drawing to drawing** (Kim: "between frames, it's head suddenly gets bigger or small").
    Each cell of a sheet is drawn at a slightly different scale. `python tools/aimon_head_steady.py fix
    <species.json> <form>` measures the head ratio of every pair of neighbouring drawings, which share a pose: the
    line art of one head is matched onto the next over scales 0.90-1.10. Every drawing between the clip's two hub
    drawings is then rescaled about the pivot so its head lies on the smooth line between them. It runs after
    `place`, and `check` fails a step above `head_step_drift` (3.5 %; the matcher's noise is about 1 %). Steps the
    matcher is unsure of (closed eyes, a turning head) count as no change. Where the straight line does not bring the worst
    step under the limit, `fix` tries the same changes spread over the neighbouring drawings (triangular average), then
    nudges the drawings next to the failing step by up to 4 % in total, each nudge judged by the matcher (Damkong's
    stretch: the matcher read a lowering head 3.7 % small per step, and one drawing 0.5 % bigger made it 2.3 %).
    `fix --force` also writes a steadied clip whose only new art-check failure is a planted foot a pixel off (follow
    with `aimon_align_front.py <clip>`).

    **Lying down and getting up** use contact `settle`: the front paws step forward or back under the chest (up to a
    walking step per drawing), while the body keeps the planted centre limit. Between the sit drawing (paws under the
    chest) and the lie drawing (paws forward), no lie_down can keep its front toes still. The old lie_down only
    passed by ending away from its hub.

    **Blink** is the idle drawing itself with only the eyelids moving. `python tools/aimon_eye_edit.py <edit sheet>
    <species.json> <form>` takes the image tool's edit of the hub drawing ("change ONLY the eyes"), fits each cell
    onto the hub (same pose: outline and position exact), and takes only the eye region from it. Every other pixel
    stays the hub drawing.

## 5. The clip graph and the host

### 5.1 Hubs and bridges

Every clip starts and ends on a hub pose. The brain chains clips only through matching hubs (stand -> sit_down ->
sit ...). When it must change between two non-adjacent states, it plays the drawn transition clips in between;
the host never cross-dissolves two different poses for more than one drawing (that is what made Tailmon's
doubled faces). New life clips may add their own hubs only through docs/SPECIES.md review.

### 5.1a Gait changes

Walk and run are cycles with poses of their own (`own_pose`), so a change between them is drawn: `run_start`
(walk cycle -> run cycle) and `run_stop` (run cycle -> walk cycle). They start and end on the cycles' own first
drawings (`from_cycle` / `to_cycle` in clips.json). The core changes gait only where the cycle on screen starts
again. A fast walk runs until, braking in the second half of the trip, she drops below 70 % of cruise; then
`run_stop` slows her into the walk (`sp_wants_run`, `sp_bridge`). Before the bridges (Kim 2026-12-02) the body
jumped 5.5-6.2 % of its height and its outline changed 7-8 % at every walk <-> run change; now 0.9-1.3 %.

### 5.2 Mirroring and turning

The host mirrors the whole drawing for facing right. A change of facing plays `turn` (which ends mirrored); a
facing flip without `turn` is allowed only while the pet is off screen or hidden by the bubble. The core enforces it: every clip but `turn` keeps the facing shown, and at the standing hub it plays
`turn` whenever the brain wants the other way (`tm_species_picture`); the playback check fails a flip.

### 5.3 Being held

- A press shows the pet exactly where she is painted: the host feeds the painted position back to the brain
  (`tm_core_set_pet_at`) every frame. Lesson 2026-11-30: without it, grabbing a pet that had walked and fallen
  asleep moved her back to her last drop spot.
- `grab_start` must read from `stand`, `sit` and `lie`: the host eases the window over 180 ms (smoothstep) from
  where the press found her to the hold point (`hold_point`, the scruff), so the drawing and the position
  change together. Then `hang_loop` while held, `land` on release.
- Let go where she does not fit (over the taskbar, past a screen edge), she hops back inside over 200 ms (smoothstep,
  `tm_drop_step`) while `land` plays; until 2026-12-06 the window snapped there in one refresh (15-36 px in the playback
  check). An egg held wobbles the whole time, one `egg_wobble` after another.

### 5.4 Travel

Walking, running and battle approaches move the window, never the drawing inside the cell. Sub-pixel placement
(secretary.c `walk_offset`) keeps slow walks from stepping. While the brain walks, the walk or run cycle follows the
distance walked at that walk's cruise speed (`sp_elapsed`): at cruise it plays at the drawn timing, it slows down
with her when she brakes, and it stands still with her. The brain's stop is moved to the nearest end of a cycle she
can still brake for (`sp_aligned_stop`), so `walk_stop` always starts from the cycle's first drawing. Should she
stop anywhere else (a different float result on another platform, a tap), the cycle plays on, on the clock, to its
seam first; only a grab cuts in at once. Before the
fix, a walk could end mid-stride, and the body jumped 9-15 % of its height into `walk_stop`.

### 5.5 Delivery: the satchel

A file delivery (docs/SERVER.md "Parcels", `tm_core_parcel`) plays `bag_on` on the sending screen and `bag_off` after
she arrives (clips.json category `parcel`, optional: a form without them hops happily). They meet on the `bag` pose,
the stand with the courier satchel on (`art/<form>/hubs/bag.png`, fitted with `aimon_fit_reference.py --hub bag`). The
pose belongs to the art only: the tools treat it as a hub (head fit, seams), the pack writes it as `stand`
(`aimon_pack_species.py` `CORE_HUB`), and the core holds `bag_on`'s last drawing until the teleport out takes her
away with it; on arrival `bag_off` starts with the teleport in. The `bag` drawing is a ChatGPT edit of the stand (the
satchel added, nothing else changed), so outside the satchel it is the stand's own drawing (Nyamo's brief, hub 6).
`bag_off` is `bag_on` played backwards (plan `derived_commands`): drawn as sheets of their own, taking the satchel off
set it down in front of her paws and then dropped it from sight, and putting it on turned her head back over her
shoulder; played backwards, the satchel leaves by the path it came, hidden behind her front legs.

A prop near the head can read as an eye (4.10): the satchel's brown lies inside Nyamo's amber iris band, so the head
ruler measured the satchel (an "eye" of 171 px where hers is 150) until `head_ruler.prop` set it aside. A colour shape
wider than `aspect` times its height and at least `min_height` of the drawing tall is a prop, not an eye (an eye is
taller than wide); a form whose prop shares the iris colour gets a `prop` entry.

An iris of every colour (Porong's rainbow eyes) needs a band of every hue (`hue: [0, 360]`, bright and saturated); another bright part of the head then measures as an eye. `head_ruler.drop_hue: [lo, hi]` sets aside a region whose median hue lies in that range: Porong's ear blossom (heart and leaves, median hue 54-59) against her irises (221-279). A hub drawn with another expression (Porong's wide-eyed hang: the eye 16 % taller at the same head size) goes into `expression_hubs` and is sized through its clips.

### 5.6 The brain in step with the drawings

The brain (`tailmon_core.c`, written for Tailmon's poses) decides; species mode shows its decisions with the form's
clips. Rules that keep the two in step (2026-12-06, Kim: "suggest 20 improvements for aimon animations, then apply
those"; measured with `tools/species_sim.c` and the playback check's slide and bounce counts, 9.1):

1. **Routines are drawn.** The brain's 32 routines (head tilt, paw wave, pounce...) were invisible in species mode.
   Each now asks for the form's nearest clip (`sp_routine_name`: `look_around`, `happy`, `groom`, `stretch`,
   `react_tap`, `wave`, `blink`, `sleep_shift`; a form without `react_tap` or `wave` hops `happy`), one at a time,
   with a cool-down per clip (45 s for `happy` and `wave`, 30 s for `groom` and `stretch`, 15 s for `look_around`).
   A played one counts as that behaviour, so the picker does not repeat it at once.
2. **States last as long as their drawings** (`sp_state_ms`): the way to the clip's hub, the clip, a short settle.
   The old Tailmon timings left her standing 0.8 s after a stretch, cut the get-up short, and kept the brain in its wake
   state 2.4 s after the drawn wake, so she fell asleep again before getting up (2-4 times an hour).
3. **The window moves only under a walk.** A walk waits until `walk_start` or the cycle is on screen
   (`sp_walk_drawn`, at most 4 s); before, Porong and Cogi slid 17-24 px under their `turn`. A turn on the spot is the
   drawn `turn` alone, and the brain does not stop inside `walk_start` (`sp_starting_walk`): both made false starts
   (`walk_start` then straight `walk_stop`, 1-4 an hour).
4. **Seated waits.** A wait after a sit, or a long one, is spent sitting (`sp_sit_wait`: 70 % when seated already,
   else 20 % plus up to 30 % when sleepy, more in rain, tired or hungry). Before, every wait stood her up, so
   `idle_sit` lasted a median 2-7 refreshes; now 700-1,300.
5. **No pose is undone at once.** A sit or stand-up of the last 1.5 s is not reversed by the next wait, gesture or
   gesture state (`sp_fresh_hub`, `sp_undoes_pose`); after a seated gesture she stays seated, after a standing one
   standing; a tap drops a gesture still waiting; a tap as she sits down waits a third of a second. Sit-and-rise
   twitches went from 23-33 an hour to none.
6. **Extras at the loop's seam.** Blinks, glances and sleep stirs start only where the loop on screen wraps, never
   mid-breath: forms with a blink every 3-9 s, forms without one glance every 20-45 s, a sleeping pet stirs on one
   breath in six.
7. **Taps everywhere.** Asleep, a tap makes her stir (`sleep_shift`) and sleep on; lying awake, she wakes and gets
   up; before, nothing showed. Seated, she gets up to answer (a seated `wave` was tried: cut in mid-breath, Dambi's
   wave starts 15 % wider than her sitting loop).
8. **Seams the art does not close are measured, not guessed.** Every form's `wake` is a stir that ends asleep;
   she gets up straight from it only where its last drawing meets `get_up`'s first within 3 % (`sp_wake_clip`, the
   boxes from the pack at run time). Nyamo's ends 3.6 % taller, so she gets up from the sleeping loop.
9. **Pace follows size.** The PC gives the brain a dpi scaled by `[secretary] size` in species mode (`core_dpi`), as
   the phone's follows her height: at 150 % her drawn stride is half as long again, and at the 100 % pace her paws slid.

## 6. Effects layer (battle and evolution)

Effects (hit sparks, skill trails, glow) are separate sprites drawn above or below the body, aligned to the pivot,
with additive or screen blending and their own timing. A body drawing never contains an effect, so the body checks
stay meaningful and effects can be reused across forms. Effects are not forms: the 1,000-image minimum (section 1)
counts body drawings only.

**Teleport** (device handoff, Kim 2026-12-02: "add new animation of teleporting ... for faster transition"):
`assets/effects/teleport/teleport.png`, 12 drawings of 256 px in one strip, cut by `tools/aimon_fx_sheet.py` from a
ChatGPT sheet (`source/teleport-sheet-chatgpt.png`, light on pure black; alpha = brightness, so drawing it "over" adds
light). The core plays it on one 360 ms timeline (`TM_TELEPORT_FX_MS`, `TmFrame.fx`): forwards to leave (sparkles,
a spiral, a column of light, a burst), backwards to arrive. The body keeps its drawing, place and size and only fades,
under the column (100-280 ms of the timeline), so the apparent size never changes. Drawn at the cell's width,
standing on its bottom edge, over her; the same for every form, eggs included. The same timeline plays around a
form switch on one device (2026-12-03, `tm_core_morph_out` / `_in`): out, held faded while the host swaps the pack,
then in on the same anchor. `tools/species_sim.c` checks both for every shipped form (eggs too since 2026-12-03).

## 7. Evolution

`evolve_out` (old form gathers into a glow silhouette) and `evolve_in` (the new form grows out of it) share the
pivot and a silhouette drawn on the new form's canvas. In battle each plays in 800 ms while the battle clock pauses
(docs/SPECIES.md 4.2); on screen (egg -> baby -> partner) they may take up to 1,600 ms each. The egg uses
`egg_hatch` instead of `evolve_out`: the out part lasts the hatch plus 400 ms (`tm_core_evolve_out_ms`, at least
1,500 ms), plays the hatch's drawings on its clock, and turns white only in its last 1,500 ms; `species_sim`
`check_evolve` checks that the hatch plays forward to its last drawing. The size change is eased (smoothstep) over at least 600 ms;
the window keeps the pivot fixed and grows upwards and outwards from the ground point. The server decides an
evolution (docs/SPECIES.md 4); the device that holds the pet plays it, the other devices show the new form the
next time she arrives.

**On screen (shipped 2026-12-03, Kim: "add awesome evolution effect for aimon").** Until forms draw their own
`evolve_out` / `evolve_in` clips, the core plays the evolution on any drawing with the effects layer
(`tm_core_evolve_out`, then the same `tm_core_morph_ready` / `tm_core_morph_in` as a form switch):

| Part | Time | Body | Effect (`assets/effects/evolve/evolve.png`, 16 drawings) |
|---|---|---|---|
| Out | 0-1,500 ms | her drawing frozen; tinted toward a white silhouette (`TmFrame.white`) in pulses whose rate rises 1.5 -> 9 Hz over a smoothstep base, solid white at the end | 0-8: ground ring, rising motes, light ribbons, a cocoon, the flash |
| Hold | until the pack is in | solid white | 8 (the flash) |
| In | 0-1,400 ms | the new form's stand loop on the same anchor, white for 160 ms then colour back over 900 ms; size from the old canvas height to its own over 800 ms (`TmFrame.scale` about `scale_ox/oy` = its pivot) | 9-15: shockwave ring, shards, falling sparkles |

A host decides it is an evolution when whoami names the same pet id (`aimon.id`) at a higher stage than its last
read (PC `secretary_set_active_form`, phone `TailmonService.notePet`); another pet is a switch (teleport). Off
screen the pack swaps without it. A leave mid-evolution teleports her out as she is. The sheet came from ChatGPT
(web, 2026-12-03; `source/evolve-sheet-chatgpt.png`, 4x4, light on black; the flash and burst cells were redrawn
once so no light touches a cell edge), cut by `tools/aimon_fx_sheet.py --grid 4x4`. `tools/species_sim.c`
`check_evolve` checks the timeline for every shipped form. Effects are not forms: the 1,000-image minimum does not
apply.

## 8. Producing the art

**Motion comes from Gemini video (Kim, 2026-12-03: "wow perfect! go with it").** ChatGPT draws the hub and key
poses; Gemini Omni 1.2 (Google Flow, Frames to Video) generates each clip between a first and a last frame, and
every video frame is one complete image. Test on Nyamo, Flow free tier, 720p, 8 s: idle look-around from the stand
drawing and a walk in place from the walk drawing, 192 distinct frames each (24 fps), background stayed white,
camera locked, no detached parts, body area within 92-102 % of the drawing, the walk loops at frame 177. Prompt
rules that worked: "2D hand-drawn cel animation of the same cartoon kitten exactly as in the frames", "locked-off
static camera, no zoom, no pan", "plain pure white background that never changes, no shadow", for gaits "walks in
place ... does not move across it", and "ends on exactly the starting pose". Frames go 1280x720 white canvas with
the 4x canvas at (320, 40) (`art/<form>/source/video/frames/`, one per hub). `art/<form>/video.queue.json` lists each
clip's frames, seconds and prompt (base prompt + action); clips under about 0.5 s (blink, gait starts and stops,
grab, land, evolve) stay drawn. Import: `python -X utf8 tools/aimon_video_clip.py <video> <species.json> <form> <clip>
[--start N --end N --every N]` keys the white out, puts the hub drawings themselves at the ends, plants the front
toes of planted clips (generated paws creep about 5 px at 1x), times 24 fps on the 60 Hz grid (33/50 ms), writes the
clip and records it under `video_clips` in clips.plan.json (`aimon_build_plan.py` leaves those alone). clips.json
`video` lets such clips run up to 10 s; walk and run keep one cycle (the core plays them by distance and stops only
at a cycle end). The importer refuses a take where the character leaves the canvas: both test takes swung the tail
up to 25 px (4x) past the 160 px canvas in 25-60 frames, so the base prompt now keeps the tail close and inside the
frame. Free sources (2026-12-03): Google Flow (no visible watermark on downloads, 50 credits a day) and Wan 2.2 run
locally (Apache 2.0); Kling, Dreamina, PixVerse, Hailuo, Vidu, Runway and wan.video watermark free downloads and
mostly forbid commercial use, and Google Vids clips are for use only within Vids.

1. **Design** (owner approves): turnaround of the stand pose, palette, silhouette readable at 64 px. Original
   designs only (docs/SPECIES.md 1). **Every image is generated with ChatGPT (GPT Image) and Gemini, never drawn
   in code** (Kim, 2026-12-01: "your image generation is terrible. always use chatgpt and gemini for that"): run
   the same prompt in both, Kim picks; no code-drawn guides either (the Nyamo line's `concept/draw.py` vectors were removed 2026-12-03 as
   bad art, Kim: "mess art"). A form with no approved art has no reference; the check lists it as to do, and docs/ART_TODO.md lists what every form still lacks and the command that prepares its next batch.
2. **Approved render -> reference**: `python tools/aimon_fit_reference.py <render.png> <species.json> <form>` keeps
   the render in `art/<form>/source/` and writes `reference@4x.png` / `reference.png` (stand height and pivot
   fitted). Then set the form's `head_ruler` (section 2). `--hub sit|lie|hang|ready` fits an approved hub pose
   (`art/<form>/hubs/`): by eye height to the reference when its eyes are open and neutral, otherwise at the stand
   render's scale until `aimon_head_scale.py fit` chains it through its clips. `--like OLD_HUB@4x.png` fits a
   closed-eye hub that is an edit of an earlier approved drawing by the width of its lower body; `--k FACTOR` takes the
   factor of a hub drawn in the same image (Nyamong's lie, 2026-12-14: the sit's, since one image keeps one scale). First: Nyamo, ChatGPT (Kim, 2026-12-01: "chatgpt's version seems
   better").
3. **Brief** `art/<form>/brief.md`: an identity block (shape, colours, markings, proportions, view, "one square
   transparent PNG, no floor, shadow, text or effects") pasted before every pose prompt, plus one pose block per
   drawing. Template: `assets/species/_template/brief.md`.
4. **Hub poses** first (owner approves each), then for every clip: keys (start, extremes, end) -> breakdowns
   (the arcs and overlaps) -> in-betweens.
5. **Clips from sheets**: ask the image tool for one sprite sheet per clip (all drawings of a clip in one image, a
   grid with gutters, the approved hubs attached) - drawings from one generation stay consistent, separate
   generations do not. **Every request is an edit of a ruler sheet**, never a blank page:
   `python tools/aimon_sheet_canvas.py <species.json> <form> <clip>` writes `source/<clip>-canvas.png`. That is the
   plan's grid with the approved first pose already in cell 1 and, when the clip ends on a hub, the approved last
   pose in the last cell, at one size and on one ground line. Attach it with the plan's prompt (its `template`
   says to keep those cells and draw the rest at their size). An image tool holds the scale of a drawing on the
   page far better than a scale described in words. `python tools/aimon_assemble_clip.py <sheet> <species.json>
   <form> <clip> --grid CxR --ms .. --scale ruler --anchor front|contact|centroid` cuts it. `ruler` scales the sheet
   by the returned cell 1 against the approved drawing (same pose, exact outline). It then grounds every drawing
   and writes the APNGs, and `aimon_head_scale.py fit` (run by `aimon_build_plan.py`) puts both ends exactly on
   their hubs. `first|median|area` remain for the kept sheets that predate ruler sheets. Subtle loops (the idle breath, 1-2 % of body height) animate the approved drawing itself
   (`--breath`): no redraw can hold that precision. Gemini's sheets come back on a flat white background (ask for
   "plain flat pure white background (#FFFFFF), no checkerboard"); `python tools/aimon_key_white.py <in> <out>`
   keys it out before cutting (`--holes [FRACTION]`: also near-white areas the outline closes that cover at least
   that share of the image, 0.001 by default, such as Dambi's horn loops). Check Gemini's sheet for a facing or size change between rows and for its
   watermark: its walk on 2026-12-02 had drawings 7-8 facing right, the second row 20 % larger and the sparkle
   mark in cell 8. Clear the chat box before typing a prompt (a leftover draft
   once merged two prompts).
   Use `--scale area --first-hub walk --anchor gait` for an in-place run. This matches the median solid silhouette
   area of the walk cycle at one uniform scale, centres the stride horizontally and keeps the sheet's vertical
   motion. Check fit before placing the sprites in the canvas.
   Anchors: `front` (planted: the front toes stay), `sheet` (keep each drawing's place in its cell: hops,
   lunges), `centroid` (walks in place), `top` (being lifted or put down: the head glides from hub to hub, the app
   moves the window). `--hub-ends` (plan `hub_ends`) starts and ends the clip on the drawings of the hubs
   `clips.json` names for it (a hub's own drawing, a cycle's first drawing, the last mirrored for `turn`),
   keeping the image tool's copies next to them: the drawn cells are eased in size onto the hubs' outlines and
   sideways onto their front hooves, and `--refine` bridges hub and copy. Use it when a sheet's end cells are too
   far from the hubs for the place step to swap them (it refuses a copy under 0.75 outline overlap or with other
   eyes): Dambi's redrawn sheets drew the stand's horn loops 5-9 % lower (happy, stretch, victory) and ended 6-8 %
   off the hubs in shape (look_around, turn, sit_down, yawn, lie_down and the walk and run bridges), a pop at every
   clip change in the replay. The two hub drawings can push a short bridge past its drawing count: then plan
   `no_refine`. `python tools/aimon_build_plan.py <species.json> <form> [clips]` rebuilds every clip of a form
   from its kept sheets and `art/<form>/clips.plan.json` (cut, place, RIFE in-betweens, derived clips, head-size
   fit, check).
6. **In-betweens**: `--refine CLIP` lets RIFE 4.6 add in-betweens where the body moves more than 4.5 % of its height
   (`--max-step`, plan `refine_max_step`) between two drawings (`--seam`, plan `refine_seam`: in a cycle also from
   the last drawing back to the first, at least one; RIFE smears legs that swing far, so a cycle whose last step
   is large gets a drawn in-between instead: Dambi's walk is 9 drawings, the ninth drawn between 8 and 1), sharing the drawing's time so the clip keeps its
   length (down to one 60 Hz refresh, 17 ms), dropping any in-between that would ghost (measured at 1x); otherwise interpolation only where neighbouring drawings are close (the check's step and ghost
   limits); everything else is drawn. A ghosted in-between is redrawn, not blurred or skipped.
   **Faded paws** (2026-12-10): `--refine` keeps an in-between when it does not ghost and never looked at the paws, so RIFE's
   smeared paws were baked into the art (Nyamo grab_start, skill, stretch; Dambi run_stop, attack_heavy, skill, turn, victory;
   Damkong walk_stop). `tools/aimon_drop_smear.py <species.json> <form> <clip>...` lists (`--apply` drops) the drawings whose
   paw ink is see-through by more than `paw_blur_margin` over the clip's crisp 25th percentile, the playback check's rule, in
   the 4x and the 1x file; the hubs' ends stay. The pack's `densify` applies the same rule. A drop that makes the body jump
   (a hop's in-between, Nyamo happy 13) fails the check: leave that clip. `tools/aimon_despeck.py` lists stray specks (the
   Studio's 잡티): look first, the shake and alert lines of hit_light and react_tap are drawn on purpose.
7. **Assemble** each clip as an APNG at its cell size with per-drawing durations; hubs as single PNGs.
8. **Check** with the validator (section 9) until it passes, then review by eye (9.2).
9. **Pack** into the form's motion pack (docs/SPECIES.md 8).
   Use `--rife-cache <dir>` to bake additional in-betweens with RIFE v4.6 after fitting the poses to their final
   scale. The approved drawings and clip timings stay in place. Candidates with doubled outlines, faded paws
   (`paw_blur`, rule 8), clipping, scale or registration jumps, or a drifting ground line are dropped. Blink and evolution clips retain their
   authored drawings.

**Batch requests** (2026-12-04, Porong and Cogi: 62 sheets in about 50 minutes, two Sonnet browser workers with one
chatgpt.com tab each): `tools/aimon_sheet_jobs.py` writes one job folder per clip (ruler sheet, the attached hubs, the
filled-in prompt, the file name to save under); a worker uploads the pictures into a new chat, pastes the prompt and
saves the image through `tools/aimon_image_inbox.py` (chatgpt.com cannot fetch localhost, so a popup on the inbox's
origin carries it). Sheets still come back with ChatGPT's glow: `aimon_sheet_clean.py` before cutting. A first walk
has no cycle drawing for its ruler sheet: request it from the stand alone and cut it with `--scale median`. ChatGPT
Plus stopped making images after about 75 in a day ("Try again tomorrow"). Python in the Claude desktop sandbox
cannot see `%LOCALAPPDATA%ife-ncnn-vulkan`: set `RIFE` to a copy it can read, or every `--refine` step fails.

## 9. Quality gate

### 9.1 Automatic: `tools/aimon_anim_check.py`

```
python tools/aimon_anim_check.py assets/species/<line>/species.json        # every form, every required clip
python tools/aimon_anim_check.py --clip clip.png --as walk --body-height 72 # one clip as a clip type
python tools/aimon_anim_check.py --calibrate <folder of APNGs>             # metrics only, no clip types
```

| Check | Limit (clips.json `checks`) | Catches |
|---|---|---|
| drawings / ms | the clip's ranges | rushed or floaty clips |
| pop_ratio | largest step <= 3.5x the clip's median step | a drawing that jumps |
| area_step | <= 12 % between drawings | scale or pose breaks between redrawn frames |
| centroid_step | <= 6 % of body height per drawing (planted), 9 % (travel, airborne) | the body jumping |
| pivot_step / pivot_total | <= 1.2 % / 3 % of body height (planted clips; the front toes, the leftmost ground pixels) | sliding or jittering feet |
| ghost | <= 7 % see-through inside the body | interpolated doubles |
| loop_seam | <= 1.6x the median step | loops that hitch |
| height (stand ends) | within 5 % of the reference | clips drawn at another scale |
| scale | endpoints within 7 % of their hub, all frames within 12 % of the two hubs' size range | mismatched clips and gradual size drift, including at 4x |
| hub scale | within 15 % of the standing reference | a whole pose family drawn at a different scale |
| head size | every hub and clip within 3 % of the reference's head size (`head_scale_drift`; `tools/aimon_head_scale.py check`, section 4.10) | a pose family drawn at another size, a pet larger at rest or smaller when walking |
| seams | every clip's first and last drawings lie on their hub drawings within 1 % of body height (`seam_drift`; `tools/aimon_head_scale.py seams`, section 4.10) | a pose that jumps sideways at a state change |
| head steps | no head grows or shrinks more than 3.5 % between neighbouring drawings (`head_step_drift`; `tools/aimon_head_steady.py check`) | a head that suddenly gets bigger or smaller inside a clip |
| playback | in a species_sim trace: no clip change moves the body more than 3.5 % of its height in one refresh, changes its size more than 2 % or its width or height more than 3 %, and every clock-played drawing is shown for exactly its refreshes on the 60 Hz grid (`tools/aimon_playback_check.py`) | pops between clips, uneven cadence (stutter) |
| slide | in the trace: the window never moves while no finger holds her (nor did in the last 15 refreshes) and the clip on screen is neither a walk clip nor `grab_start` | the brain moving her before her walk is drawn (5.6) |
| bounce | in the trace: no transition undone within 18 refreshes (`sit_down` then `stand_up`...), no `wake` followed by `sleep_loop` | sit-and-rise twitches, false starts, falling asleep again (5.6) |
| paw blur | every packed drawing's `paw_blur` within 13 points of its clip's crisp drawings (the clip's 25th percentile; `paw_blur_margin`, rule 8; `tools/aimon_playback_check.py`): fails in the walk and run cycles, reported elsewhere (bridges included) until the art is redrawn | faded or smeared paws from RIFE |
| packed = art | each packed clip's first (and, if it does not loop, last) drawing within 1.5 % of the 4x art by silhouette size (`packed_art_drift`) | a pack built from older art, or a packer that resizes poses |
| packed image count | at least 1,000 distinct images per shipped form (eggs exempt) | undersized packs and repeated frames |
| off_palette | <= 10 % of body pixels in colours the reference never uses (evolve clips exempt) | off-model colours |
| edge | nothing solid within 2 px of the cell edge | cropped ears and tails |

Calibration (2026-11-30, the bundled pet's 24 routines): hand-drawn key poses are 0-4.5 % see-through inside the
body, clean in-betweens up to 6.4 %, the doubles the owner reported 8.3-11.4 %; the routines' step pop ratio is
2.2 at the median, 3.5 at the 90th percentile and 3.8 for the two the owner called stuttering. The release workflow
runs the check on every `assets/species/*/species.json` except the template. Both Windows and Android releases
also run `python tools/aimon_pack_scale.py assets/species/nyamo/pack/nyamo`, which compares the packed pixels
after quantization with the art, and `tools/aimon_playback_check.py` on a `species_sim --trace` of the pack.
They count distinct decoded images with `python tools/aimon_pack_count.py assets/species`.

### 9.2 By eye (before a form ships)

- Play every clip at 1x and 0.25x, both facings, on a light and a dark background, at 100 % and 150 % scaling.
- Compare the head and torso across state changes, including walk to run, stand to sit to sleep, and lift to
  hang to land. The automatic head-size test measures the eyes. Check by eye that no face reads larger or smaller
  between poses: a generation may draw the eyes a little larger or smaller for the same head.
- Play the whole graph: idle for 10 minutes on the PC and on the phone; grab her from stand, sit and asleep; walk
  across the screen; one PvP replay with every battle clip.
- The owner signs off the hubs and the first three clips of every new species before the rest is produced.
