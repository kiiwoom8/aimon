"""PC empty-state art: scales assets/ui/empty-*.png (960x720, from ChatGPT) to 320x240 (1.5x of the 213x160 block) into
assets/ui/pc/, which vim.rc embeds as EMPTY_NOTES / EMPTY_ALARMS / EMPTY_CALENDAR / EMPTY_OFFLINE. Scale only: no pixel is drawn or
retouched. Run again when an assets/ui picture changes: python -X utf8 tools/empty_art_pc.py"""
import os
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "assets", "ui")
OUT = os.path.join(SRC, "pc")
NAMES = ["empty-notes", "empty-alarms", "empty-calendar", "empty-offline"]

os.makedirs(OUT, exist_ok=True)
for n in NAMES:
    im = Image.open(os.path.join(SRC, n + ".png")).convert("RGBA")
    im.resize((320, 240), Image.LANCZOS).save(os.path.join(OUT, n + ".png"), optimize=True)
    print(n, im.size, "-> 320x240")
