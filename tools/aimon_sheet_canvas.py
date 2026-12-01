"""Make the ruler sheet to attach to every ChatGPT / Gemini sprite-sheet request (docs/ANIMATION.md 8.5).

  python tools/aimon_sheet_canvas.py assets/species/<line>/species.json <form> <clip>

Image tools keep the scale of a drawing that is already on the page far better than a scale described in words.
So the request is an edit of this sheet, not a blank page: the clip's grid (from art/<form>/clips.plan.json), with
the approved start pose already drawn in cell 1 and, when the clip ends on a hub, the approved end pose in the last
cell, both at one size and on one ground line. The image tool fills the empty cells at the size of cell 1.
tools/aimon_assemble_clip.py --scale ruler then measures the returned cell 1 against the approved drawing (same
pose, so the outline comparison is exact), and tools/aimon_head_scale.py fit puts both ends exactly on their hubs.

Writes art/<form>/source/<clip>-canvas.png (transparent; 1536x1024 for a landscape grid, 1024x1024 for a square one).
"""

import argparse
import json
import sys
from pathlib import Path

from PIL import Image

SIZES = {"SQUARE": (1024, 1024), "LANDSCAPE (3:2)": (1536, 1024)}
FILL = 0.92          # the form's canvas spans this share of the cell's shorter side


def hub_drawing(out, hub):
    """An approved hub drawing, or the first drawing of a cycle clip (walk, run) when the clip starts from one."""
    if (out / f"clips/{hub}@4x.png").exists() and hub not in ("stand", "sit", "lie", "hang", "ready"):
        with Image.open(out / f"clips/{hub}@4x.png") as im:
            return im.convert("RGBA").copy()
    path = out / ("reference@4x.png" if hub == "stand" else f"hubs/{hub}@4x.png")
    if not path.exists():
        sys.exit(f"no approved {hub} drawing at {path}")
    return Image.open(path).convert("RGBA")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("clip")
    args = ap.parse_args()
    sp_path = Path(args.species)
    sp = json.loads(sp_path.read_text(encoding="utf-8"))
    form = next((f for f in sp["forms"] if f["id"] == args.form), None)
    if not form:
        sys.exit(f"no form {args.form}")
    out = sp_path.parent / "art" / form["id"]
    plan = json.loads((out / "clips.plan.json").read_text(encoding="utf-8"))
    clip = next((c for c in plan["clips"] if c["id"] == args.clip), None)
    if not clip:
        sys.exit(f"{args.clip} is not in {out / 'clips.plan.json'}")
    cols, rows = (int(v) for v in clip["grid"].lower().split("x"))
    sheet_w, sheet_h = SIZES[plan["shapes"][clip["grid"]]]
    cell_w, cell_h = sheet_w // cols, sheet_h // rows
    sheet = Image.new("RGBA", (sheet_w, sheet_h), (0, 0, 0, 0))
    # One factor for both rulers: the form's whole canvas (pivot, ground line, margins) fitted into a cell, so the
    # pose sits in the cell as it will sit in the app.
    canvas4 = form["canvas"][0] * 4, form["canvas"][1] * 4
    k = FILL * min(cell_w / canvas4[0], cell_h / canvas4[1])
    placed = [(0, clip["first"])]
    if clip.get("last"):
        placed.append((cols * rows - 1, clip["last"]))
    for cell, hub in placed:
        drawing = hub_drawing(out, hub).resize((round(canvas4[0] * k), round(canvas4[1] * k)), Image.LANCZOS)
        x = (cell % cols) * cell_w + (cell_w - drawing.width) // 2
        y = (cell // cols) * cell_h + (cell_h - drawing.height) // 2
        sheet.alpha_composite(drawing, (x, y))
    path = out / "source" / f"{args.clip}-canvas.png"
    path.parent.mkdir(exist_ok=True)
    sheet.save(path)
    rulers = " and the last cell" if clip.get("last") else ""
    print(f"{path}: {clip['grid']} grid, {sheet_w}x{sheet_h}, cell 1{rulers} drawn. Attach it with the plan's "
          f"prompt, then: python tools/aimon_assemble_clip.py <returned sheet> {args.species} {args.form} "
          f"{args.clip} --grid {clip['grid']} --scale ruler --anchor {clip['anchor']} --first-hub {clip['first']}"
          + (f" --last-hub {clip['last']}" if clip.get("last") else ""))


if __name__ == "__main__":
    main()
