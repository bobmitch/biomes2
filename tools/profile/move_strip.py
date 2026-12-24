"""Lay out --move-sheet's stills: a strip a view, and a slow GIF.

    python -I tools/profile/move_strip.py <move id> [ms a frame, 90] [frames a row, 8]

Reads build/move_<id>_<view>_<nn>.bmp; writes build/move_<id>.png (every view)
and build/move_<id>_<view>.gif.
"""
import glob, sys
from PIL import Image

mid = sys.argv[1]
ms = int(sys.argv[2]) if len(sys.argv) > 2 else 90
per = int(sys.argv[3]) if len(sys.argv) > 3 else 8
rows = []
for view in ("side", "front", "play"):
    fs = sorted(glob.glob(f"build/move_{mid}_{view}_[0-9][0-9].bmp"))
    if not fs:
        continue
    ims = [Image.open(f).convert("RGB") for f in fs]
    ims[0].save(f"build/move_{mid}_{view}.gif", save_all=True, append_images=ims[1:], duration=ms, loop=0)
    w, h = ims[0].size
    cut = [i.crop((int(w * .14), 0, int(w * .86), h)) for i in ims] if view != "side" else ims
    rows += [cut[i:i + per] for i in range(0, len(cut), per)]
W = max(sum(i.width for i in r) for r in rows)
out = Image.new("RGB", (W, sum(r[0].height for r in rows)))
y = 0
for r in rows:
    x = 0
    for i in r:
        out.paste(i, (x, y))
        x += i.width
    y += r[0].height
out.save(f"build/move_{mid}.png")
print(out.size)
