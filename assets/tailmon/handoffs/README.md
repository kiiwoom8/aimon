# Tailmon action bridges

The 200 numbered PNGs are the midpoint drawings for directed transitions between
the 24 desktop animations. Every action has at least eight outgoing and eight
incoming bridges. In `routes.json`, `source_trim` counts backward from the source
clip length to the last frame to show. `entry` is the zero-based frame where the
destination clip resumes. `art` records the selected midpoint's source.

Build the routing table and export seven-frame animated PNGs with:

```powershell
python tools/export_tailmon_bridges.py assets/tailmon/animations assets/tailmon/handoffs --output build/tailmon-bridge-previews
```

Use `--first 101` to export only the second batch. Each preview plays three
source frames, the midpoint, and three destination frames at 33 ms per drawing.
The pack stores the midpoint once and the application uses the existing action
frames on either side.

## Artwork

For bridges 001–100, GPT Image generated 13 atlases with one draft per route,
using paired sprites from the existing desktop artwork. The selected frames use 69
new drawings and 31 matching drawings from the desktop clips. The selection
compared silhouette overlap, alignment, and changes of direction across each
cut. The first atlas used the prompt below. Each subsequent atlas used the same
instructions with its own numbered reference panels and row count.

> Draw 8 precise new in-between cels for the white Tailmon desktop kitten shown in this reference. Output a single clean transparent RGBA sprite atlas with exactly two equal columns and 4 equal rows. One complete, isolated cat per cell. Input panel reading order is 001, 002, 003, 004, 005, 006, 007, 008. The left sprite inside each numbered input panel is the last pose of the outgoing action. The right sprite is the entering pose of the next action. Each output cell must show the animation drawing halfway from those two specific endpoint poses. Follow the pictured endpoints literally. These are very short bridges, so most changes should be small shifts of paw, eye, head tilt, or tail. Keep the torso, foot contact, head scale and face the same when those details do not move. When it changes, the tail follows one smooth clean arc from the outgoing pose to the next. Keep the same black line artwork, peach ears, lavender tufts and striped tail, white fur and hind paws, blue eyes and yellow clawed front gloves. Do not put any added expression or effects in a cell. Keep all sprites at the same apparent size and fully visible with generous transparent gaps on all sides. Real clear alpha. No matte, glow, text, borders, lighting effects or scenery.

For bridges 101–200, GPT Image generated a fresh midpoint drawing for each
pair. The second batch uses all 100 new drawings. The reference panels use
the outgoing and incoming sprites from the desktop artwork. Each new drawing
is scaled and positioned on the same canvas before the exit and entry frames
are selected.

After adding drawings, normalize the fur to the original seated pose before
packing or exporting them. From the repository root, run
`python tools/normalize_tailmon_fur.py assets/tailmon assets/tailmon`.
