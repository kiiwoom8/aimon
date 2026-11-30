# Art brief: Pebblet (template)

Copy this file to `assets/species/<line>/art/<form>/brief.md` for every form. Paste the identity block before every
pose prompt, in a new image-generation chat per clip, with the approved reference drawing attached. Rules:
docs/ANIMATION.md (sections 2, 4 and 8). Original designs only (docs/SPECIES.md 1).

## Identity block (paste first, every time)

> Draw the same small original creature as in the attached reference: a round, pebble-shelled hatchling about
> two heads tall, a smooth grey stone shell (#8d8a84) with lighter speckles (#c9c3b6) over a soft cream body
> (#f2efe8), slate-blue eyes (#5b6b8c), four stubby legs, a short tail with a flat stone tip. Match the reference's
> line weight, cel shading, proportions and three-quarter view facing the viewer's LEFT. Output ONE square
> transparent PNG, the creature full-body at the reference's scale, standing on the same ground line, with room
> around the shell and tail. No floor, shadow, glow, effects, props, text or border.

## Pose block (one per drawing)

> **<clip id>, drawing <n> of <count> (<key | breakdown | in-between at fraction f>).** <What moves, from which
> pose to which, what stays planted, where the eyes look, which parts lag behind (ears/tail 1-3 drawings).>
> Keep the feet that touch the ground exactly where they are in the reference.

## Hub poses to approve first

1. `stand` - the reference itself.
2. `sit` - rear down, front legs straight, shell level.
3. `lie` - shell down, legs tucked, chin on the ground, eyes closed.
4. `hang` - held by the top of the shell, legs dangling, tail down.
5. `ready` - battle stance: low, weight forward, eyes on the opponent (to the viewer's left).

## Per clip

List every clip of `assets/species/clips.json` here with its key drawings before generating, e.g.

- `walk` (8 drawings, 800 ms): contact L, down, passing, up, contact R, down, passing, up; the shell bobs 2 px at
  the down drawings; the tail tip trails one drawing behind.
- `attack_light` (8 drawings, 600 ms): ready, crouch (anticipation), crouch deeper, lunge, **impact** (shell
  forward, eyes shut), hold, recoil, ready.
