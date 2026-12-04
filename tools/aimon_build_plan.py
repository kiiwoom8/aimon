"""Rebuild a form's clips from its approved sources and its plan (art/<form>/clips.plan.json).

  python tools/aimon_build_plan.py assets/species/<line>/species.json <form> [clip ...]

Named clips are the only ones the head fit and the head steadying rewrite; with none named, the whole form.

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
    video = set(plan.get("video_clips", {}))   # made from a generated video (tools/aimon_video_clip.py): keep them
    for c in plan["clips"]:
        if c["id"] in video or (only and c["id"] not in only):
            continue
        sheet = art / "source" / f"{c['id']}-sheet.png"
        if not sheet.exists():
            print(f"- {c['id']}: no sheet yet")
            continue
        run(tool, str(sheet), species, form, c["id"], "--grid", c["grid"], "--ms", c["ms"], "--scale", c["scale"],
            "--anchor", c["anchor"], "--first-hub", c["first"], *(["--last-hub", c["last"]] if c.get("last") else []),
            *(["--order", c["order"]] if c.get("order") else []),   # play order, e.g. to skip a cell drawn wrong
            *(["--hub-ends"] if c.get("hub_ends") else []))   # the approved hub drawings as the clip's ends
        if not c.get("no_refine"):
            # a plant/fold clip (guard) can drift its feet through RIFE in-betweens; its drawn cells already pass
            run(tool, "--refine", c["id"], species, form,
                *(["--max-step", str(c["refine_max_step"])] if c.get("refine_max_step") else []),
                *(["--seam"] if c.get("refine_seam") else []))   # a cycle's last -> first gap too
    for cid, how in plan.get("derived_commands", {}).items():
        if cid in video or (only and cid not in only):
            continue
        w = how.split()
        if w[0] in ("--sway", "--breath"):   # flag modes take no value: "--sway --as hang_loop ..."
            run(tool, w[0], species, form, *w[1:])
        else:
            run(tool, *w[:1], *w[1:2], species, form, *w[2:])
    # one character size across every pose, measured on the head (docs/ANIMATION.md 4.10)
    # fit twice: a growth clip (the eye measured on a ~30 px feature at 4x) can round a pixel short on the first
    # pass; the second pass settles it (docs/ANIMATION.md 4.10, "every drawing rescaled about the ground pivot")
    sp = json.loads(Path(species).read_text(encoding="utf-8"))
    # the egg has no eyes: no head ruler, so no head fit or seam placement (the checker skips the head test at stage 0)
    has_head = any(fm.get("id") == form and "head_ruler" in fm for fm in sp["forms"])
    # clips named on the command line: fit and steady only those (a re-run over the whole form resamples settled
    # clips by a pixel: a bag_on build rewrote 19 other clips)
    scope = ["--only", *sorted(only)] if only else []
    if has_head:
        for step in ("fit", "fit", "place"):
            if run("tools/aimon_head_scale.py", step, species, form, *(scope if step == "fit" else [])):
                return 1
        if run("tools/aimon_head_steady.py", "fix", species, form, *scope):   # one head size from drawing to drawing
            return 1
        if run("tools/aimon_head_scale.py", "place", species, form):
            return 1
    # A planted clip whose sheet draws its cells a pixel apart: shift each drawing's front toe onto the pivot
    align = plan.get("align_front", [])
    if align and not only:
        run("tools/aimon_align_front.py", species, form, *align)
        # the toe moves of the hub ends shift the seams: lay them again, then the toes once more (settles in two rounds)
        if has_head:
            run("tools/aimon_head_scale.py", "place", species, form)
            run("tools/aimon_align_front.py", species, form, *align)
    return run("tools/aimon_anim_check.py", species, "--form", form)


if __name__ == "__main__":
    sys.exit(main())
