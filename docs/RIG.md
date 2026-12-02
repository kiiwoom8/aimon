# Aimon rig standard (draft, 2026-12-02)

Why: drawing every frame does not scale to the roster Kim plans (150 Aimons before public release, 10,000
images each; goal "big public service" on the scale of Pokemon and Digimon). Measured on Nyamo's partner form:
256 ChatGPT drawings -> 1,707 distinct images (85 % RIFE in-betweens), 29 MB pack. 10,000 images that way is
~1,500 drawings and ~170 MB per Aimon, ~25 GB for 150, and every extra drawing is another chance of a head-size
pop (Dambi fails the playback check at 1,900 images). A rig draws each Aimon once, as parts, and the runtime
renders every frame: every refresh is a new image, the head is one drawing so it cannot change size, and one
motion library serves every Aimon with the same body plan.

**Rejected (Kim, 2026-12-03: "no it's terrible. let chatgpt do the work, as you are terrible at visual work").**
Kept only as a record; do not build on it unless Kim asks. Aimon's visual work goes to ChatGPT (Codex with its image
tool), see CLAUDE.md.

Status before the rejection: prototype on Nyamo (`assets/species/nyamo/rig/`). Nothing in the shipped app plays rigs yet; the frame
packs stay the release path until Kim approves the rig look.

## 1. Pieces

| Piece | Where | What |
|---|---|---|
| Parts sheet | `assets/species/<line>/rig/<form>/source/parts-sheet.png` | ChatGPT drawing of every part separately, hidden areas completed (images come only from ChatGPT/Gemini) |
| Rig source | `assets/species/<line>/rig/<form>/rig.json` | bones, parts (mesh, weights), slots, clips (keyframes), procedural settings |
| Atlas | `assets/species/<line>/rig/<form>/atlas.png` | the cut parts, premultiplied on export |
| Binary | `<form>.airg` | what the runtime loads (section 3), written by `tools/aimon_rig_build.py` |
| Runtime | `aimon_rig.c` / `aimon_rig.h` | load, evaluate, blend, procedural layers, rasterize to premultiplied BGRA |
| Preview | `tools/rig_render.c` | renders clips to frames for checks and comparison videos |

Rest pose = the approved reference drawing. Every ChatGPT part is registered onto the reference (palette-class
agreement + its outline lying on the reference's outlines, centre searched only where the body plan puts that
part, legs kept off legs already placed). Then:
- **Head, ears, ruff, tail, torso** use the reference's own pixels where they are visible. Each part's region grows
  through flat fill but never across a drawn outline, so a part carries its own outline and none of its
  neighbours'. Ears claim before the head, outside the head's shape. The torso is what is left of the body.
- **Hidden fill** (ChatGPT pixels, else the part's own colour extended 40 4x-px) only where a part in front covers
  it at rest and at least 6 4x-px inside the silhouette, so the rest pose is the reference exactly and a small
  move never opens a hole.
- **Limbs** come whole from the ChatGPT drawing, fitted in place: in a three-quarter view the four legs overlap,
  so legs cut from the reference carry their neighbours (dark streaks when they move). A limb in front of the
  torso fades in over its joint extension, so its rounded top never draws an outline across the body.
- The closed-eye face is the reference head with only the eye area from ChatGPT's closed-eye head.
- Cuts through flat fill (no outline) get a 5 4x-px soft edge.
Result on Nyamo: rest composite within 6.5/255 mean colour of the reference (the legs are ChatGPT's).

Meshes: grid cells of 40 4x-px for rigid parts (head, ears, ruff), 28 for the torso, 20 for legs and tail
(772 triangles for Nyamo).

## 2. Body plans

A body plan is a named skeleton (bone names and hierarchy) plus its motion library. Aimons with the same plan
share clips; per Aimon only the bone rest positions, the parts and a few signature clips differ.

`quad_small` (Nyamo): root -> hips -> spine -> chest -> neck -> head -> ear_near, ear_far, eyes; chest ->
leg_fn_up -> leg_fn_lo, leg_ff_up -> leg_ff_lo; hips -> leg_hn_up -> leg_hn_lo, leg_hf_up -> leg_hf_lo; hips ->
tail1 -> tail2 -> tail3 -> tail4.

Planned: biped_small, biped_large, bird, serpent, blob, floater.

## 3. Binary format AIRG v1 (little-endian, no padding)

```
char  magic[4] = "AIRG"; u32 version = 1
u32 canvas_w, canvas_h            render size at scale 1 (stage canvas, docs/ANIMATION.md 2)
f32 pivot_x, pivot_y              ground contact in canvas px
u32 atlas_w, atlas_h; u8 atlas[atlas_w*atlas_h*4]   premultiplied BGRA
u32 bone_count; per bone:
  char name[24]; i32 parent (-1 root, always < own index)
  f32 x, y, rot_deg, sx, sy       rest local transform (y down, rot clockwise in screen space)
  f32 spring_k, spring_d          0,0 = no spring; else secondary motion (section 4)
u32 slot_count; per slot (draw order, back to front):
  char name[24]; i32 default_attachment (-1 hidden)
u32 attachment_count; per attachment:
  char name[24]; i32 slot
  u32 vert_count; per vert: f32 x, y (rest, canvas px); f32 u, v (atlas px);
                            i32 b0, b1; f32 w0, w1 (w0 + w1 = 1; b1 = -1 when unused)
  u32 tri_count; u16 idx[tri_count*3]
u32 clip_count; per clip:
  char name[24]; f32 duration_s; u32 loop (0/1)
  u32 track_count; per track:
    u8 kind (0 rot, 1 tx, 2 ty, 3 sx, 4 sy, 5 attachment, 6 root_tx, 7 root_ty); u8 pad[3]
    i32 target (bone index, slot index for kind 5)
    u32 key_count; per key: f32 t, f32 value, u32 interp (0 linear, 1 smooth, 2 step)
```

Track values are offsets from the rest pose (rot in degrees, tx/ty in canvas px, sx/sy multipliers;
attachment = attachment index, -1 hidden). `smooth` is a cubic Hermite through neighbouring keys
(Catmull-Rom tangents, clamped at the ends) so motion has no corners. Root tracks move the whole drawing
(bob); horizontal travel is the host's.

## 4. Runtime

- `AimonRig *aimon_rig_load(const void *data, size_t len)` / `aimon_rig_free`.
- `AimonRigState`: per pet. `aimon_rig_play(state, clip, blend_s)` crossfades the local transforms of the
  old pose into the new clip over `blend_s` (smoothstep weight), so any clip can follow any clip without a
  drawn bridge.
- `aimon_rig_step(rig, state, dt_s, const AimonRigInput *in)`: advances time, then the procedural layers:
  - breath: chest/spine scale 1 +- `breath` at 0.25 Hz, always on unless the clip sets it to 0;
  - look-at: head and eyes turn toward `in->look_x, look_y` (-1..1) with a critically damped follow,
    head rot at most 8 deg;
  - springs: bones with `spring_k > 0` (ears, tail) lag their parent's motion (damped spring on the bone's
    world angle), so ears and tail follow through;
  - noise: low-frequency 1D value noise on head and tail (amplitude 1-2 deg) so no two loops are the same.
- `aimon_rig_render(rig, state, uint8_t *bgra, int w, int h, float scale, int mirror)`: linear blend skinning
  of every visible attachment, textured triangles with bilinear sampling, 4x4 supersampled coverage on edges,
  premultiplied "over" compositing in slot order. Same pixel format as `tm_motion_paint`.
- No malloc in step/render; C99 that builds with MinGW.org GCC 6.3 and mingw-w64 (`-Wall -Wextra -Werror`),
  and with the Android NDK.

## 5. Checks (to join docs/ANIMATION.md 9 once the rig ships)

`python -X utf8 tools/aimon_rig_check.py <form.airg> [--minutes 10] [--scale 2]` plays a random chain of the
rig's clips (0.3 s crossfades, wandering look target) and fails on:
- pieces: a detached fragment above 4 px (a part's outline left behind when its part moves);
- pop: silhouette change above 3 % of the body between two refreshes;
- cracks: see-through pixels inside the body (gaps up to ~2 px) more than 16 px (scale 1) beyond the rest pose's
  own (the drawing has gaps of its own: Nyamo's chin/back and leg gaps are 51 px at 1x);
- extent: drawing height off by more than 6 %.
It reports distinct images (the `aimon_pack_count.py` method). The builder prints the rest composite's colour error
against the reference. `tools/aimon_rig_compare.py <pack base> <form.airg> out.mp4` makes the side-by-side video
against the shipped pack.

## 6. Make a rig

1. Prompt ChatGPT with the approved reference attached for the body plan's parts sheet (Nyamo's prompt:
   `assets/species/nyamo/rig/nyamo/source/prompt.txt`; through Codex: `codex exec --skip-git-repo-check
   --image reference.png - < prompt.txt`). Keep the sheet in `rig/<form>/source/parts-sheet.png`.
2. `python -X utf8 tools/aimon_rig_build.py <species.json> <form> --debug <dir>`; look at `<dir>/regions.png`
   (one colour per part) and `<dir>/rest.png`.
3. `sh tools/rig_test.sh` once per runtime change; `tools/aimon_rig_check.py` on the form; the comparison video.
