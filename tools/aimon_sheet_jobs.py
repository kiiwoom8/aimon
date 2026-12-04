"""Prepare ChatGPT sprite-sheet requests as job folders, one per clip (docs/ANIMATION.md 8, "Batch requests").

  python tools/aimon_sheet_jobs.py assets/species/<line>/species.json <form> <out dir> [clip ...]

For every plan clip (art/<form>/clips.plan.json), or only the named ones, writes <out dir>/<form>/<NN>-<clip>/ with
  1-canvas.png        the ruler sheet (tools/aimon_sheet_canvas.py)
  2-<hub>.png, ...    the approved poses the plan attaches, in upload order
  prompt.txt          the plan's template filled in for this clip
  save-as.txt         <form>--<clip>-sheet.png, the name the image is saved under
A browser worker uploads the PNGs in name order into a new chatgpt.com chat, pastes prompt.txt, and saves the image
(tools/aimon_image_inbox.py); tools/aimon_sheet_clean.py then goes to art/<form>/source/<clip>-sheet.png and
tools/aimon_build_plan.py builds the clip. A clip whose canvas cannot be made yet (a gait bridge before its cycle
exists) is reported and skipped.
"""
import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("species")
    ap.add_argument("form")
    ap.add_argument("out", type=Path)
    ap.add_argument("clips", nargs="*")
    args = ap.parse_args()
    species = Path(args.species).resolve()
    art = species.parent / "art" / args.form
    plan = json.loads((art / "clips.plan.json").read_text(encoding="utf-8"))
    root = args.out / args.form
    root.mkdir(parents=True, exist_ok=True)
    for i, c in enumerate(plan["clips"], 1):
        if args.clips and c["id"] not in args.clips:
            continue
        cols, rows = (int(x) for x in c["grid"].split("x"))
        r = subprocess.run([sys.executable, "-X", "utf8", "tools/aimon_sheet_canvas.py", str(species), args.form, c["id"]],
                           cwd=ROOT, capture_output=True, text=True)
        if r.returncode:
            print(f"skipped {c['id']}: {(r.stdout + r.stderr).strip()}")
            continue
        job = root / f"{i:02d}-{c['id']}"
        if job.exists():
            shutil.rmtree(job)
        job.mkdir()
        shutil.copyfile(art / "source" / f"{c['id']}-canvas.png", job / "1-canvas.png")
        for k, hub in enumerate(c["attach"], 2):
            shutil.copyfile(ROOT / plan["sources"][hub], job / f"{k}-{hub}.png")
        prompt = plan["template"].format(shape=plan["shapes"][c["grid"]], attached=", ".join(c["attach"]),
                                         n=cols * rows, action=c["action"], cols=cols, rows=rows,
                                         facing_note=c.get("facing_note", ""), detail=c["detail"])
        (job / "prompt.txt").write_text(prompt, encoding="utf-8")
        (job / "save-as.txt").write_text(f"{args.form}--{c['id']}-sheet.png", encoding="utf-8")
        print(f"{job.name}: {c['grid']}, {len(c['attach']) + 1} pictures")


if __name__ == "__main__":
    main()
