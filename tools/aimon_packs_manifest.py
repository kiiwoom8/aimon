"""Write packs.json for the release (docs/SPECIES.md 8).

  python tools/aimon_packs_manifest.py assets/species/packs.list <out.json>

Each line of packs.list is `<species.json> <form> [preview]` (blank lines and #
comments are ignored; `preview` ships a form whose seam checks still fail). For every form this reads the committed pack files next to
species.json in pack/ and writes one entry:

  {form: {line, stage, vtm: sha256, z: sha256, clips: sha256, bytes}}

vtm is <form>.vtm (Windows, LZMS), z is <form>-z.vtm (Android, zlib), clips is
<form>.clips. `bytes` is the Windows pack size (the phone uses z). The clients
download the file they need from the rolling `latest` release and verify it with
these hashes; `line` and `stage` let a client fall back to the nearest form of
the same line whose art exists yet.
"""

import hashlib
import json
import sys
from pathlib import Path


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    listing, out = Path(sys.argv[1]), Path(sys.argv[2])
    entries = {}
    for raw in listing.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) not in (2, 3) or (len(parts) == 3 and parts[2] != "preview"):
            sys.exit(f"bad packs.list line: {raw!r}")
        species_path, form = Path(parts[0]), parts[1]
        sp = json.loads(species_path.read_text(encoding="utf-8"))
        forms = {f["id"]: f for f in sp["forms"]}
        if form not in forms:
            sys.exit(f"{form} is not a form of {species_path}")
        pack = species_path.parent / "pack"
        vtm, z, clips = pack / f"{form}.vtm", pack / f"{form}-z.vtm", pack / f"{form}.clips"
        for p in (vtm, z, clips):
            if not p.exists():
                sys.exit(f"missing {p}; pack it with tools/aimon_pack_species.py first")
        entries[form] = {
            "line": sp["id"],
            "stage": int(forms[form]["stage"]),
            "vtm": sha256(vtm),
            "z": sha256(z),
            "clips": sha256(clips),
            "bytes": vtm.stat().st_size,
        }
    out.write_text(json.dumps(entries, indent=1, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(entries)} forms -> {out}")


if __name__ == "__main__":
    main()
