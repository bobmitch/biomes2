"""Bake the broadleaf trees' leaf cards from the CC0 leaf scans.

    python -I tools/textures/build_tree_leaves.py            # fetch what is missing, bake what changed
    python -I tools/textures/build_tree_leaves.py --rebake   # bake again from the downloads
    python -I tools/textures/build_tree_leaves.py --sheet build/tree_leaves.png   # look at the cards

Run from the repository root. Needs numpy and Pillow. The scans are foliage.json's (its sha256s
are checked), cut into single leaves and drawn by build_foliage.py, which this borrows.

A tree's card is a disc of foliage at the end of a branch, turned any way round, so it is laid out
as one: a few twigs fanning out of the middle, leaves up both sides of each. A willow's hangs: a
strand down the card. Every card is filled to the COVERAGE of the procedural pattern it stands in
for (leaf.hlsli leaf_layer), so a crown keeps the density, the shade and the fill it was tuned to,
and its colour is stored as a RATIO to the card's own mean, so a species keeps the leaf colour
archetypes.json gives it. The scan brings the leaves' shapes, veins and unevenness; no tree
changes colour.

Written to assets/textures/packed/tree_leaves.bin, read by engine/trees/tree_renderer.cpp:

    magic 'TLF1', u32 size, u32 mips, u32 kinds, u32 variants
    per kind: char name[16]
    per layer (kind x variants), per mip: RGBA8  coverage, the far cards' cluster field, normal tilt u, v
    per layer, per mip:                   RGBA8  (colour / mean)^(1/2.2) / 2, thinness / its mean / 2
"""
import concurrent.futures
import json
import math
import os
import struct
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # -I leaves the script's folder out
import build_foliage as F  # noqa: E402

OUT = os.path.join(F.ROOT, 'assets', 'textures', 'packed', 'tree_leaves.bin')
VARIANTS = 4
RIM = 0.435              # the draw cuts a card's round rim at 0.45 of its width

# name: (scan sets, leaf length as a share of the card, squash, spread off the twig, twig colour)
KINDS = {
    'oak':    (('LeafSet016',), 0.180, (0.80, 1.05), 0.95, (0.085, 0.060, 0.040)),
    'maple':  (('LeafSet010',), 0.200, (0.85, 1.05), 1.05, (0.090, 0.050, 0.035)),
    'beech':  (('LeafSet014',), 0.160, (0.75, 1.00), 0.90, (0.080, 0.060, 0.045)),
    'birch':  (('LeafSet004',), 0.150, (0.80, 1.05), 1.00, (0.070, 0.040, 0.030)),
    'alder':  (('LeafSet024',), 0.165, (0.90, 1.10), 1.00, (0.070, 0.055, 0.040)),
    'apple':  (('LeafSet018',), 0.185, (0.70, 0.95), 0.85, (0.085, 0.055, 0.040)),
    'olive':  (('LeafSet022',), 0.150, (0.45, 0.60), 0.75, (0.120, 0.105, 0.085)),
    'willow': (('LeafSet022',), 0.115, (0.38, 0.50), 0.50, (0.130, 0.120, 0.045)),
}
NARROW = {'willow'}
STRAND = 0.37            # a strand card is about 2.7 times as tall as wide (tree_mesh.cpp)


# --- the pattern a card stands in for (leaf.hlsli) ----------------------------------------------

def hash2(x, y):
    m = 0xFFFFFFFF
    qx = (np.floor(x).astype(np.int64) + 0x4000) & m
    qy = (np.floor(y).astype(np.int64) + 0x4000) & m
    h = ((qx * 0x8da6b343) & m) ^ ((qy * 0xd8163841) & m)
    h = ((h ^ (h >> 13)) * 0xcb1ab31f) & m
    return h ^ (h >> 16)


def vnoise(x, y):
    cx, cy = np.floor(x), np.floor(y)
    fx, fy = x - cx, y - cy
    ux, uy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    h = lambda a, b: (hash2(a, b) & 0xFFFF) / 65535.0
    return ((h(cx, cy) * (1 - ux) + h(cx + 1, cy) * ux) * (1 - uy) +
            (h(cx, cy + 1) * (1 - ux) + h(cx + 1, cy + 1) * ux) * uy)


def leaf_layer(u, v, seed, narrow):
    gx, gy = u * 7.0, v * 7.0
    cx, cy = np.floor(gx), np.floor(gy)
    hh = hash2(cx + seed * 97.0, cy + seed * 97.0)
    h0, h1, h2 = (hh & 1023) / 1023.0, ((hh >> 10) & 1023) / 1023.0, ((hh >> 20) & 1023) / 1023.0
    dx, dy = gx - cx - 0.5 - (h1 - 0.5) * 0.18, gy - cy - 0.5 - (h2 - 0.5) * 0.18
    ca, sa = np.cos(h0 * 2 * np.pi), np.sin(h0 * 2 * np.pi)
    rx, ry = dx * ca + dy * sa, -dx * sa + dy * ca
    wid = (0.10 if narrow else 0.25) * (1 - 0.55 * np.clip(rx / 0.47 + 0.5, 0, 1))
    e = rx * rx / 0.47 ** 2 + ry * ry / wid ** 2
    return np.where(h2 < 0.06, 0.0, np.clip((1 - e) / 0.2, 0, 1))


def target(narrow):
    """The share of a card's disc the procedural leaves cover, over a few seeds."""
    g = (np.arange(256) + 0.5) / 256
    u, v = np.meshgrid(g, g)
    disc = np.hypot(u - 0.5, v - 0.5) < 0.45
    return float(np.mean([(np.maximum(leaf_layer(u, v, s, narrow), leaf_layer(u + 0.5 / 7, v + 0.5 / 7, s + 0.37, narrow))
                           > 0.5)[disc].mean() for s in (0.1, 0.3, 0.5, 0.7, 0.9)]))


# --- the cards ----------------------------------------------------------------------------------

def along(pts, t):
    k = min(max(t, 0.0), 0.9999) * (len(pts) - 1)
    i = int(k)
    p = pts[i] + (pts[i + 1] - pts[i]) * (k - i)
    d = pts[i + 1] - pts[i]
    return p, math.atan2(d[0], -d[1])            # clockwise of up, as Card.leaf takes it


def bough(ls, rng, length, squash, spread, col, want):
    c = F.Card()
    disc = np.hypot(c.x - 0.5, c.y - 0.5) < 0.45
    n = int(rng.integers(5, 7))
    a0 = rng.random() * 2 * math.pi
    twigs = []
    for i in range(n):
        a = a0 + 2 * math.pi * (i + 0.5 * (rng.random() - 0.5)) / n
        L = 0.27 + 0.07 * rng.random()
        bend = (rng.random() - 0.5) * 0.5
        o = np.array([0.5, 0.5]) + (rng.random(2) - 0.5) * 0.06
        pts = [o]
        for k in range(8):
            b = a + bend * (k / 8 - 0.3)
            pts.append(pts[-1] + np.array([math.sin(b), -math.cos(b)]) * L / 8)
        twigs.append(np.asarray(pts))
        c.twig(pts, 0.0050, 0.0022, col)
    slot, side = 0, 1
    for _ in range(400):
        # Along each twig in turn, tip leaves last, so a leaf lies over the ones nearer the middle.
        ring = slot // n
        t = [0.30, 0.62, 0.95, 0.15, 0.46, 0.80][ring % 6] + (rng.random() - 0.5) * 0.16
        p, d = along(twigs[slot % n], t)
        side = -side if slot % n == 0 else side
        s = side if (slot % n) % 2 == 0 else -side
        off = (rng.random() - 0.5) * 0.7 if t > 0.88 else s * spread * (1.0 - 0.3 * t) + (rng.random() - 0.5) * 0.5
        ln = length * (0.78 + 0.40 * rng.random())
        slot += 1
        ang = d + off
        end = p + np.array([math.sin(ang), -math.cos(ang)]) * ln
        if np.hypot(*(end - 0.5)) > RIM:
            continue
        v = 1.0 + (rng.random() - 0.5) * 0.36
        tint = (v * (1.0 + (rng.random() - 0.5) * 0.18), v, v * (1.0 + (rng.random() - 0.5) * 0.14))
        c.leaf(ls[rng.integers(len(ls))], p[0], p[1], ang, ln, tint,
               squash=squash[0] + (squash[1] - squash[0]) * rng.random(), fold=0.4, shade=0.5, bend=s * 0.15)
        if (c.a > 0.5)[disc].mean() >= want:
            break
    return c


def strand(ls, rng, length, squash, spread, col, want):
    """A willow's: drawn true to shape down the middle of a square, then that strip is the card."""
    c = F.Card()
    x0, x1 = int((0.5 - STRAND / 2) * F.W), int((0.5 + STRAND / 2) * F.W)
    disc = np.hypot((c.x - 0.5) / STRAND, c.y - 0.5) < 0.45
    lines = []
    for k in range(3):
        bx = 0.5 + (k - 1) * 0.085 + (rng.random() - 0.5) * 0.03
        pts = np.asarray(F.curve(bx, 0.03, bx + (rng.random() - 0.5) * 0.05, 0.97, (rng.random() - 0.5) * 0.05, 16))
        lines.append(pts)
        c.twig(pts, 0.0026, 0.0014, col)
    for i in range(600):
        p, d = along(lines[i % 3], rng.random())
        s = 1 if (i // 3) % 2 else -1
        ang = d + s * spread * (0.5 + rng.random())
        ln = length * (0.75 + 0.5 * rng.random())
        v = 1.0 + (rng.random() - 0.5) * 0.30
        c.leaf(ls[rng.integers(len(ls))], p[0], p[1], ang, ln, (v * (1 + (rng.random() - 0.5) * 0.15), v, v),
               squash=squash[0] + (squash[1] - squash[0]) * rng.random(), fold=0.4, shade=0.4, bend=s * 0.2)
        if (c.a > 0.5)[disc].mean() >= want:
            break

    def stretch(m):
        if m.ndim == 3:
            return np.dstack([stretch(m[..., k]) for k in range(m.shape[2])])
        return np.asarray(Image.fromarray(m[:, x0:x1].astype(np.float32), 'F').resize((F.W, F.W), Image.BILINEAR))
    c.rgb, c.a, c.n, c.rough, c.thin = (stretch(m) for m in (c.rgb, c.a, c.n, c.rough, c.thin))
    return c


def card(kind, var):
    sets, length, squash, spread, col = KINDS[kind]
    ls = [lf for s in sets for lf in F.leaves(s)]
    if kind in ('olive', 'willow'):
        ls = [ls[i] for i in (1, 2, 4, 5)]       # the set's two spotted leaves would read as litter
    rng = np.random.default_rng(1000 + 37 * list(KINDS).index(kind) + var)
    return (strand if kind in NARROW else bough)(ls, rng, length, squash, spread, col, target(kind in NARROW))


def bake(job):
    kind, var = job
    name = f'{kind}_{var}'
    F.LAYERS[name] = lambda: card(kind, var)
    if kind not in NARROW:
        F.OPAQUE.add(name)     # plain averages: the draw hands these to its cluster field with distance
    _, _, A, B, cover = F.bake(name)
    mean = thin = None
    masks, cols = b'', b''
    off, lvl = 0, F.SIZE
    s = (var + 0.5) / VARIANTS
    while True:
        a = np.frombuffer(A, np.uint8, lvl * lvl * 4, off).reshape(lvl, lvl, 4).astype(np.float32) / 255.0
        b = np.frombuffer(B, np.uint8, lvl * lvl * 4, off).reshape(lvl, lvl, 4).astype(np.float32) / 255.0
        lin = F.to_linear(a[..., :3])
        if mean is None:
            w = a[..., 3:4]
            mean = (lin * w).sum((0, 1)) / w.sum()
            thin = float((b[..., 3] * w[..., 0]).sum() / w.sum())
        g = (np.arange(lvl) + 0.5) / lvl
        u, v = np.meshgrid(g, g)
        field = 0.65 * vnoise(u * 3.2 + s * 13.7, v * 3.2 + s * 29.3) + 0.35 * vnoise(u * 6.5 + s * 29.3 + 7, v * 6.5 + s * 13.7 + 7)
        # The scan's normal is +y up the image, v runs down it.
        m = np.dstack([a[..., 3], field, b[..., 0], 1.0 - b[..., 1]])
        c = np.dstack([0.5 * (lin / mean) ** (1 / 2.2), 0.5 * b[..., 3] / thin])
        masks += np.round(np.clip(m, 0, 1) * 255).astype(np.uint8).tobytes()
        cols += np.round(np.clip(c, 0, 1) * 255).astype(np.uint8).tobytes()
        off += lvl * lvl * 4
        if lvl == 1:
            break
        lvl //= 2
    return name, masks, cols, cover


def main():
    with open(F.MANIFEST, encoding='utf-8') as f:
        manifest = json.load(f)
    os.makedirs(F.DOWNLOAD, exist_ok=True)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    need = sorted({s for k in KINDS.values() for s in k[0]})
    with concurrent.futures.ThreadPoolExecutor(6) as ex:
        list(ex.map(F.fetch, [(s, manifest['sets'][s], False) for s in need]))
    newest = max([os.path.getmtime(p) for p in (os.path.abspath(__file__), os.path.abspath(F.__file__))] +
                 [os.path.getmtime(os.path.join(F.DOWNLOAD, f'{s}_1K-JPG.zip')) for s in need])
    if '--rebake' not in sys.argv and '--sheet' not in sys.argv and os.path.exists(OUT) and os.path.getmtime(OUT) > newest:
        print('tree_leaves.bin is up to date')
        return
    jobs = [(k, v) for k in KINDS for v in range(VARIANTS)]
    with concurrent.futures.ProcessPoolExecutor(min(10, max(1, (os.cpu_count() or 4) // 2))) as ex:
        done = list(ex.map(bake, jobs))
    with open(OUT + '.tmp', 'wb') as f:
        f.write(b'TLF1' + struct.pack('<IIII', F.SIZE, int(math.log2(F.SIZE)) + 1, len(KINDS), VARIANTS))
        for k in KINDS:
            f.write(k.encode('ascii').ljust(16, b'\0'))
        for d in done:
            f.write(d[1])
        for d in done:
            f.write(d[2])
    os.replace(OUT + '.tmp', OUT)
    print(f'procedural fill {target(False):.3f}, narrow {target(True):.3f} of the disc')
    for i, k in enumerate(KINDS):
        print(f'{k:8s} covers ' + ' '.join(f'{d[3] * 100:4.1f}%' for d in done[i * VARIANTS:(i + 1) * VARIANTS]))
    print(f'{OUT}: {len(done)} cards at {F.SIZE}^2, {os.path.getsize(OUT) / 1e6:.0f} MB')
    if '--sheet' in sys.argv:
        t = 384
        sheet = Image.new('RGB', (len(KINDS) * t, 2 * t), (150, 170, 200))
        for i, d in enumerate(done):
            if i % VARIANTS > 1:
                continue
            n = F.SIZE * F.SIZE
            m = np.frombuffer(d[1], np.uint8, n * 4).reshape(F.SIZE, F.SIZE, 4)
            c = np.frombuffer(d[2], np.uint8, n * 4).reshape(F.SIZE, F.SIZE, 4) / 255.0 * 2
            rgb = np.clip(c[..., :3] * (0.33, 0.45, 0.16), 0, 1)
            im = Image.fromarray(np.uint8(np.dstack([rgb * 255, np.where(m[..., 0] > 127, 255, 0)])), 'RGBA').resize((t, t), Image.LANCZOS)
            sheet.paste(im, (i // VARIANTS * t, i % VARIANTS * t), im)
        sheet.save(sys.argv[sys.argv.index('--sheet') + 1])


if __name__ == '__main__':
    main()
