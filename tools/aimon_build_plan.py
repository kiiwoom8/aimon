"""Rebuild a form's clips from its approved sources and its plan (art/<form>/clips.plan.json).

  python tools/aimon_build_plan.py assets/species/<line>/species.json <form> [clip ...]

For each plan clip whose sheet is kept in art/<form>/source/<clip>-sheet.png: cut, scale and place it
(tools/aimon_assemble_clip.py with the plan's grid, timing, scale, anchor and first hub), then let RIFE add
in-betweens where the body jumps (--refine). Then the plan's derived clips, the head-size fit
(tools/aimon_head_scale.py), then the checker on the form.
"""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    print("+", " ".join(args[2:]))
    return subprocess.run([sys.executable, "-X", "utf8", *args], cwd=ROOT).returncode


def main():
    species, form = sys.argv[1], sys.argv[2]
    only = set(sys.argv[3:])
    art = Path(species).parent / "art" / form
    plan = json.loads((art / "clips.plan.json").read_text(encoding="utf-8"))
    tool = "tools/aimon_assemble_clip.py"
    for c in plan["clips"]:
        if only and c["id"] not in only:
            continue
        sheet = art / "source" / f"{c['id']}-sheet.png"
        if not sheet.exists():
            print(f"- {c['id']}: no sheet yet")
            continue
        run(tool, str(sheet), species, form, c["id"], "--grid", c["grid"], "--ms", c["ms"], "--scale", c["scale"],
            "--anchor", c["anchor"], "--first-hub", c["first"], *(["--last-hub", c["last"]] if c.get("last") else []),
            *(["--order", c["order"]] if c.get("order") else []))   # play order, e.g. to skip a cell drawn wrong
        run(tool, "--refine", c["id"], species, form,
            *(["--max-step", str(c["refine_max_step"])] if c.get("refine_max_step") else []))
    for cid, how in plan.get("derived_commands", {}).items():
        if only and cid not in only:
            continue
        run(tool, *how.split()[:1], *how.split()[1:2], species, form, *how.split()[2:])
    # one character size across every pose, measured on the head (docs/ANIMATION.md 4.10)
    if run("tools/aimon_head_scale.py", "fit", species, form):
        return 1
    if run("tools/aimon_head_scale.py", "place", species, form):   # every clip meets its hubs in place
        return 1
    if run("tools/aimon_head_steady.py", "fix", species, form):   # one head size from drawing to drawing
        return 1
    if run("tools/aimon_head_scale.py", "place", species, form):
        return 1
    return run("tools/aimon_anim_check.py", species, "--form", form)


if __name__ == "__main__":
    sys.exit(main())
