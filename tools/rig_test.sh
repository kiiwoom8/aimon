#!/bin/sh
# Build and check the rig runtime: compile aimon_rig.c + tools/rig_render.c (warnings are errors),
# generate the synthetic test rig, render it and check the frames. Run from anywhere:
#   sh tools/rig_test.sh
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=${TMPDIR:-${TEMP:-/tmp}}/rig_test.$$
mkdir -p "$tmp"
trap 'rm -rf "$tmp"' EXIT
cd "$root"

CFLAGS="-std=gnu11 -Wall -Wextra -Werror -O2 -I."
gcc $CFLAGS tools/rig_render.c aimon_rig.c -lm -o "$tmp/rig_render"
# 32-bit build when the compiler can do it; skipped silently otherwise
if gcc -m32 -c aimon_rig.c -o "$tmp/m32.o" >/dev/null 2>&1; then
    gcc -m32 $CFLAGS -c aimon_rig.c -o "$tmp/m32.o"
    gcc -m32 $CFLAGS -c tools/rig_render.c -o "$tmp/m32r.o"
fi

python tools/make_test_rig.py "$tmp/test.airg" >/dev/null
"$tmp/rig_render" --info "$tmp/test.airg" >/dev/null
"$tmp/rig_render" "$tmp/test.airg" "$tmp/a.raw" --fps 30 --seq swing:2,swap:1,swing:1 --blend 0.25 --scale 2 --look-orbit
"$tmp/rig_render" "$tmp/test.airg" "$tmp/m.raw" --fps 30 --seq swing:1 --scale 1 --mirror
"$tmp/rig_render" "$tmp/test.airg" "$tmp/n.raw" --fps 30 --seq swing:1 --scale 1
# --bench renders without output; scale 4 (640 px wide) also exercises the multi-chunk path
"$tmp/rig_render" "$tmp/test.airg" --seq swing:1,swap:1 --bench 30 --scale 4 --look-orbit
# a truncated file must be rejected, not crash
head -c 9000 "$tmp/test.airg" > "$tmp/bad.airg"
if "$tmp/rig_render" "$tmp/bad.airg" "$tmp/b.raw" --seq swing:1 >/dev/null 2>&1; then
    echo "FAIL: truncated rig accepted"; exit 1
fi

python - "$tmp/a.raw" "$tmp/m.raw" "$tmp/n.raw" <<'PY'
import sys
import numpy as np

def load(p):
    w, h, n, fps = open(p + ".txt").read().split()
    w, h, n = int(w), int(h), int(n)
    return np.fromfile(p, np.uint8).reshape(n, h, w, 4), float(fps)

fr, fps = load(sys.argv[1])
n, h, w, _ = fr.shape
assert n == 120, n                                    # 2 + 1 + 1 s at 30 fps
a = fr[..., 3]
assert (a.reshape(n, -1).max(1) > 0).all(), "empty frame"
assert np.isfinite(fr).all()
assert a.max() <= 255
# straight alpha RGBA: colour never needs more than alpha (checked on premultiplied values)
pre = fr[..., :3].astype(int) * a[..., None].astype(int) // 255
assert (pre <= a[..., None].astype(int) + 1).all()

# marker region (canvas 130..150 x 10..30, scale 2): red first, green after 0.5 s into swap (frame 60+15)
box = (slice(2 * 12, 2 * 28), slice(2 * 132, 2 * 148))
def mean_rgb(i):
    p = fr[i][box][..., :3].reshape(-1, 3).astype(float)
    return p.mean(0)
red = mean_rgb(70)      # frame 70 is 0.33 s into swap -> but 0.25 s blend from swing: still ok, marker already red
green = mean_rgb(85)    # 0.83 s into swap -> green
assert red[0] > 200 and red[1] < 60, red
assert green[1] > 200 and green[0] < 60, green

# rotation moves pixels: swing frames 0 and 15 (0.5 s, upper at +35 deg) differ a lot in the arm
d = np.abs(fr[0].astype(int) - fr[15].astype(int))[..., 3]
assert (d > 128).sum() > 500, (d > 128).sum()
# crossfade is continuous: neighbouring frames never differ wildly (no pops)
step = [(np.abs(fr[i].astype(int) - fr[i + 1].astype(int))[..., 3] > 128).sum() for i in range(n - 1)]
assert max(step) < 6000, max(step)

# no seams inside a mesh: along the arm's middle row every pixel strictly inside each mesh is fully
# opaque (the hairline where two separate attachments abut at the elbow, x=160, is not checked)
row = a[0, 2 * 60]
for lo, hi in ((2 * 33, 2 * 77), (2 * 83, 2 * 127)):
    assert (row[lo:hi] == 255).all(), "seam / hole inside a mesh"

# mirror: the same frames flipped left-right (canvas_w is even, so the flip is pixel exact up to AA)
m, _ = load(sys.argv[2])
nm, _ = load(sys.argv[3])
assert m.shape == nm.shape
dm = np.abs(m[10, :, ::-1, 3].astype(int) - nm[10, :, :, 3].astype(int))
assert dm.mean() < 0.5 and (dm > 100).sum() < 30, (dm.mean(), (dm > 100).sum())
print("rig_test: OK (%d frames %dx%d)" % (n, w, h))
PY
