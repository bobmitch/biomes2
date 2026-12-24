"""How much a head of hair moves from one frame to the next with nothing moving.

  build/engine.exe --hair-test look --hair-only shimmer
  python -I tools/profile/hair_shimmer.py

Reads build/hair_shimmer_<strands|sculpted>_<play|near>_<0..7>.bmp: over a box round
the head, the mean change in luma between consecutive raw frames, and the share of
pixels moving more than 8 and 20 levels.
"""
import numpy as np
from PIL import Image

for dist, half in (("play", 0.05), ("near", 0.16)):
    for kind in ("strands", "sculpted"):
        f = []
        for i in range(8):
            im = Image.open(f"build/hair_shimmer_{kind}_{dist}_{i}.bmp").convert("RGB")
            w, h = im.size
            r = int(h * half)
            f.append(np.asarray(im.crop((w // 2 - r, h // 2 - r, w // 2 + r, h // 2 + r)), dtype=np.float32) @ [0.2126, 0.7152, 0.0722])
        d = np.abs(np.diff(np.stack(f), axis=0))
        print(f"{dist:5s} {kind:9s} mean {d.mean():.3f}  over 8 levels {100 * (d > 8).mean():.2f}%  over 20 {100 * (d > 20).mean():.2f}%")
