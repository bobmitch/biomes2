"""Download the CC0 leaf scans in assets/textures/foliage.json and bake the undergrowth's cards.

    python -I tools/textures/build_foliage.py            # fetch what is missing, bake what changed
    python -I tools/textures/build_foliage.py --rebake   # bake again from the downloads
    python -I tools/textures/build_foliage.py --record   # write each download's sha256 into the manifest
    python -I tools/textures/build_foliage.py --only fern,daisy   # those cards alone, the rest as they are
    python -I tools/textures/build_foliage.py --sheet build/foliage_sheet.png   # look at the cards

Run from the repository root. Needs numpy and Pillow.

A bush is drawn from CARDS, and a card is only as good as what is on it: a single scanned leaf
a card is a playing card, a procedural blob is a blob. So the scans' separate leaves are cut
out, turned and laid along a drawn twig into whole SPRIGS here, each leaf folded along its
midrib and shading the ones under it, and what no scan has (a fern's frond, flower heads, a
foxglove's spire) is drawn in the same form. Written to assets/textures/packed/foliage.bin,
read by engine/foliage/undergrowth.cpp:

    magic 'FOL1', u32 size, u32 mips, u32 layers
    per layer: char name[24], f32 mean linear albedo r g b, f32 mean roughness
    per layer, per mip from the largest: size_m^2 RGBA8 of A (sRGB albedo, coverage)
    per layer, per mip:                  size_m^2 RGBA8 of B (normal x, y as 0.5 + 0.5n, roughness, thinness)

v runs from the tip (0) to the base (1). The normal is +y UP the image (towards the tip).
THINNESS is how much light a point passes when the sun is behind it: a blade 1, its veins less,
a twig none -- which is what draws the vein network in a leaf held against the light.
Coverage mips keep the share of texels over one half that the top level has, so a bush does not
go bald with distance.

The zips are untrusted data: only members whose names end in a known map suffix are read, by
name, into memory; nothing from an archive is written to disk under its own path.
"""
import concurrent.futures
import hashlib
import io
import json
import math
import os
import struct
import sys
import urllib.request
import zipfile

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.getcwd()
MANIFEST = os.path.join(ROOT, 'assets', 'textures', 'foliage.json')
DOWNLOAD = os.path.join(ROOT, 'assets', 'textures', 'download')
OUT = os.path.join(ROOT, 'assets', 'textures', 'packed', 'foliage.bin')
SIZE = 512
W = SIZE * 2          # drawn at twice the size and averaged down


def to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1.0 / 2.4) - 0.055)


def blur(a, r):
    lo, hi = float(a.min()), float(a.max())
    if hi - lo < 1e-6:
        return a.copy()
    im = Image.fromarray(np.uint8(np.clip((a - lo) / (hi - lo), 0, 1) * 255.0))
    return np.asarray(im.filter(ImageFilter.GaussianBlur(r)), dtype=np.float32) / 255.0 * (hi - lo) + lo


# --- the scans, cut into leaves ---------------------------------------------------------------

class Leaf:
    """One leaf, upright (its stalk at the bottom middle), as float maps."""
    def __init__(self, rgb, a, n, rough):
        self.rgb, self.a, self.n, self.rough = rgb, a, n, rough
        lum = rgb.mean(axis=2)
        # Veins are paler and thicker than the blade: they pass less light.
        vein = np.clip((lum - blur(lum, max(2.0, lum.shape[0] / 60.0))) * 9.0, 0.0, 1.0)
        self.thin = np.clip(1.0 - 0.75 * vein, 0.15, 1.0)


def components(mask):
    """Boxes of the mask's separate shapes, on a grid a quarter the size."""
    s = 4
    h, w = mask.shape[0] // s, mask.shape[1] // s
    m = mask[:h * s, :w * s].reshape(h, s, w, s).max(axis=(1, 3)) > 0.5
    lab = np.zeros((h, w), np.int32)
    out = []
    for y in range(h):
        for x in np.nonzero(m[y] & (lab[y] == 0))[0]:
            if lab[y, x]:
                continue
            k = len(out) + 1
            stack, lab[y, x] = [(y, int(x))], k
            y0 = y1 = y
            x0 = x1 = int(x)
            n = 0
            while stack:
                cy, cx = stack.pop()
                n += 1
                y0, y1, x0, x1 = min(y0, cy), max(y1, cy), min(x0, cx), max(x1, cx)
                for ny, nx in ((cy - 1, cx), (cy + 1, cx), (cy, cx - 1), (cy, cx + 1),
                               (cy - 1, cx - 1), (cy - 1, cx + 1), (cy + 1, cx - 1), (cy + 1, cx + 1)):
                    if 0 <= ny < h and 0 <= nx < w and m[ny, nx] and not lab[ny, nx]:
                        lab[ny, nx] = k
                        stack.append((ny, nx))
            out.append((n, y0 * s, (y1 + 1) * s, x0 * s, (x1 + 1) * s, k))
    keep = max(n for n, *_ in out) * 0.12
    big = np.repeat(np.repeat(lab, s, 0), s, 1)
    return [(y0, y1, x0, x1, big[y0:y1, x0:x1] == k) for n, y0, y1, x0, x1, k in out if n > keep]


def read_maps(set_id):
    path = os.path.join(DOWNLOAD, f'{set_id}_1K-JPG.zip')
    with zipfile.ZipFile(path) as z:
        def load(suffix, mode):
            names = [n for n in z.namelist() if n.endswith(suffix) and '/' not in n.strip('/')]
            if not names:
                return None
            with z.open(names[0]) as f:
                im = Image.open(io.BytesIO(f.read()))
                im.load()
            return np.asarray(im.convert(mode), dtype=np.float32) / 255.0
        return (load('_Color.jpg', 'RGB'), load('_Opacity.jpg', 'L'), load('_NormalGL.jpg', 'RGB'),
                load('_Roughness.jpg', 'L'))


def leaves(set_id, turn=0):
    """Every leaf of a set, in reading order, turned `turn` quarter turns anticlockwise to stand up."""
    rgb, a, n, rough = read_maps(set_id)
    if a is None:
        a = np.ones(rgb.shape[:2], np.float32)
    if rough is None:
        rough = np.full(a.shape, 0.6, np.float32)
    n = n * 2.0 - 1.0 if n is not None else np.dstack([a * 0, a * 0, a * 0 + 1])
    got = []
    for y0, y1, x0, x1, own in components(a):
        c, al = to_linear(rgb[y0:y1, x0:x1]), a[y0:y1, x0:x1] * own
        nn, r = n[y0:y1, x0:x1], rough[y0:y1, x0:x1]
        for _ in range(turn % 4):
            c, al, nn, r = np.rot90(c), np.rot90(al), np.rot90(nn), np.rot90(r)
            nn = np.dstack([-nn[..., 1], nn[..., 0], nn[..., 2]])
        got.append(((y0 // 200, x0), Leaf(c.copy(), al.copy(), nn.copy(), r.copy())))
    got.sort(key=lambda g: g[0])
    return [g[1] for g in got]


# --- a card being drawn -----------------------------------------------------------------------

class Card:
    def __init__(self):
        self.rgb = np.zeros((W, W, 3), np.float32)
        self.a = np.zeros((W, W), np.float32)
        self.n = np.zeros((W, W, 3), np.float32)
        self.n[..., 2] = 1.0
        self.rough = np.full((W, W), 0.6, np.float32)
        self.thin = np.zeros((W, W), np.float32)
        gy, gx = np.mgrid[0:W, 0:W].astype(np.float32)
        self.x, self.y = (gx + 0.5) / W, (gy + 0.5) / W

    def over(self, box, a, rgb, n, rough, thin, shade=0.0):
        y0, y1, x0, x1 = box
        s = np.s_[y0:y1, x0:x1]
        if shade > 0.0:
            # What this one covers sits in its shade, softly, a little past its edge.
            under = blur(a, W / 90.0) * shade
            self.rgb[s] *= (1.0 - under)[..., None]
        k = a[..., None]
        self.rgb[s] = self.rgb[s] * (1 - k) + rgb * k
        self.n[s] = self.n[s] * (1 - k) + n * k
        self.rough[s] = self.rough[s] * (1 - a) + rough * a
        self.thin[s] = self.thin[s] * (1 - a) + thin * a
        self.a[s] = np.maximum(self.a[s], a)

    def leaf(self, lf, bx, by, ang, length, tint=(1, 1, 1), fold=0.35, squash=1.0, shade=0.45, bend=0.0):
        """A leaf with its stalk at (bx, by), pointing `ang` radians clockwise of up, `length` of the
        card long; `squash` narrows it, as a leaf turned partly edge-on is."""
        h, w = lf.a.shape
        sc = length * W / h
        L, half = length * W, 0.5 * w * sc * squash
        ca, sa = math.cos(ang), math.sin(ang)
        r = L + half + 4
        px, py = bx * W, by * W
        x0, x1 = max(0, int(px - r)), min(W, int(px + r))
        y0, y1 = max(0, int(py - r)), min(W, int(py + r))
        if x1 <= x0 or y1 <= y0:
            return
        gy, gx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        dx, dy = gx + 0.5 - px, gy + 0.5 - py
        up = dx * sa - dy * ca                      # along the leaf
        ac = dx * ca + dy * sa                      # across it
        ac = ac - bend * up * up / max(L, 1.0)
        u = ac / (sc * squash) + 0.5 * w
        v = h - up / sc
        inside = (u >= 0) & (u < w - 1.001) & (v >= 0) & (v < h - 1.001)
        if not inside.any():
            return
        # Only the leaf's own pixels are read: most of its window is empty.
        u0, v0 = u[inside], v[inside]
        iu, iv = u0.astype(np.int32), v0.astype(np.int32)
        fu, fv = u0 - iu, v0 - iv

        def samp(m):
            if m.ndim == 3:
                a1, b1 = fu[..., None], fv[..., None]
            else:
                a1, b1 = fu, fv
            out = np.zeros(inside.shape + m.shape[2:], np.float32)
            out[inside] = ((m[iv, iu] * (1 - a1) + m[iv, iu + 1] * a1) * (1 - b1) +
                           (m[iv + 1, iu] * (1 - a1) + m[iv + 1, iu + 1] * a1) * b1)
            return out
        a = samp(lf.a)
        n = samp(lf.n)
        side = np.clip(ac / max(half, 1.0), -1.0, 1.0)
        nx = n[..., 0] + fold * side
        ny = n[..., 1] - 0.18 * np.clip(up / L, 0, 1)
        # The leaf's own frame into the card's: +x across (ca, sa down the image), +y along.
        rx, ry = nx * ca + ny * sa, -nx * sa + ny * ca
        nn = np.dstack([rx, ry, np.maximum(n[..., 2], 0.2)])
        self.over((y0, y1, x0, x1), a, samp(lf.rgb) * np.asarray(tint, np.float32), nn, samp(lf.rough),
                  samp(lf.thin), shade)

    def twig(self, pts, w0, w1, col=(0.075, 0.048, 0.028), thin=0.0, rough=0.8):
        """A tapering line through `pts`, round to the light."""
        pts = np.asarray(pts, np.float32) * W
        n = len(pts) - 1
        for i in range(n):
            p, q = pts[i], pts[i + 1]
            ra, rb = (w0 + (w1 - w0) * i / n) * W, (w0 + (w1 - w0) * (i + 1) / n) * W
            m = max(ra, rb) + 3
            x0, x1 = max(0, int(min(p[0], q[0]) - m)), min(W, int(max(p[0], q[0]) + m))
            y0, y1 = max(0, int(min(p[1], q[1]) - m)), min(W, int(max(p[1], q[1]) + m))
            if x1 <= x0 or y1 <= y0:
                continue
            gy, gx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
            d = q - p
            l2 = max(float(d @ d), 1e-6)
            t = np.clip(((gx - p[0]) * d[0] + (gy - p[1]) * d[1]) / l2, 0, 1)
            ox, oy = gx - (p[0] + d[0] * t), gy - (p[1] + d[1] * t)
            dist = np.hypot(ox, oy)
            rad = ra + (rb - ra) * t
            a = np.clip(rad - dist + 0.5, 0, 1)
            nn = np.dstack([ox / rad, -oy / rad, np.sqrt(np.clip(1 - (dist / rad) ** 2, 0.05, 1))])
            self.over((y0, y1, x0, x1), a, np.asarray(col, np.float32)[None, None], nn, rough, thin)

    def window(self, cx, cy, r):
        """The coordinates of the square within `r` of a point; what `shape` is given next is over it."""
        x0, x1 = max(0, int((cx - r) * W)), min(W, int((cx + r) * W) + 1)
        y0, y1 = max(0, int((cy - r) * W)), min(W, int((cy + r) * W) + 1)
        self.at = (y0, x0)
        return self.x[y0:y1, x0:x1], self.y[y0:y1, x0:x1]

    def shape(self, a, rgb, nx=0.0, ny=0.0, rough=0.55, thin=0.8, shade=0.3):
        """A coverage field with its colour, over the last window (the whole card without one)."""
        ys, xs = np.nonzero(a > 0.002)
        if len(ys) == 0:
            return
        y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
        s = np.s_[y0:y1, x0:x1]
        oy, ox = self.at if a.shape != (W, W) else (0, 0)
        f = lambda m: m[s] if isinstance(m, np.ndarray) and m.ndim >= 2 else m
        full = lambda m: np.broadcast_to(f(m), (y1 - y0, x1 - x0)).astype(np.float32)
        col = f(rgb) if isinstance(rgb, np.ndarray) and rgb.ndim == 3 else np.asarray(rgb, np.float32)[None, None]
        self.over((y0 + oy, y1 + oy, x0 + ox, x1 + ox), a[s], col, np.dstack([full(nx), full(ny), full(1.0)]), full(rough), full(thin), shade)


def curve(x0, y0, x1, y1, sag, n=10):
    t = np.linspace(0, 1, n)
    return [(x0 + (x1 - x0) * k + sag * math.sin(math.pi * k), y0 + (y1 - y0) * k) for k in t]


def jit(rng, c, k=0.12):
    v = 1.0 + (rng.random() - 0.5) * 2 * k
    return tuple(float(x) * v * (1.0 + (rng.random() - 0.5) * k) for x in c)


# --- the sprigs -------------------------------------------------------------------------------

def sprig(ls, rng, count, length, spread, tint, stem=(0.5, 0.99, 0.5, 0.42), sag=0.05, tip=True, alt=0.5,
          squash=(0.75, 1.0), twig=0.007, jitter=0.12):
    """Leaves alternating up a twig, the lower ones drawn first, and one at its end."""
    c = Card()
    s = sag * (1 if rng.random() < 0.5 else -1)
    pts = curve(*stem, s, 14)
    c.twig(pts, twig, twig * 0.45)
    P = np.asarray(pts)
    for i in range(count):
        t = (i + 0.35 + 0.3 * rng.random()) / count
        k = t * (len(P) - 1)
        j = min(int(k), len(P) - 2)
        x, y = P[j] + (P[j + 1] - P[j]) * (k - j)
        side = 1 if (i % 2 == 0) else -1
        ang = side * (spread * (1.0 - 0.35 * t) + (rng.random() - 0.5) * 0.35)
        ln = length * (0.80 + 0.35 * rng.random()) * (1.0 - 0.18 * abs(t - 0.4) * 2)
        lf = ls[rng.integers(len(ls))]
        c.leaf(lf, x, y, ang, ln, jit(rng, tint, jitter), squash=squash[0] + (squash[1] - squash[0]) * rng.random(),
               bend=side * 0.12)
    if tip:
        c.leaf(ls[rng.integers(len(ls))], P[-1][0], P[-1][1] + 0.01, (rng.random() - 0.5) * 0.4, length * 0.95,
               jit(rng, tint, jitter))
    return c


def hazel(seed):
    rng = np.random.default_rng(seed)
    ls = leaves('LeafSet024')[:6] + leaves('LeafSet001')[3:]
    return sprig(ls, rng, 7, 0.36, 1.15, (0.80, 0.92, 0.62), stem=(0.5, 0.99, 0.5, 0.38))


def box(seed):
    rng = np.random.default_rng(seed)
    ls = leaves('LeafSet002')
    return sprig(ls, rng, 6, 0.44, 0.75, (0.72, 0.82, 0.60), stem=(0.5, 0.99, 0.5, 0.46), squash=(0.85, 1.05))


def laurel(seed):
    rng = np.random.default_rng(seed)
    al = leaves('LeafSet022')
    ls = [al[i] for i in (1, 2, 4, 5) if i < len(al)]
    return sprig(ls, rng, 7, 0.44, 1.0, (0.62, 0.78, 0.62), stem=(0.5, 0.99, 0.5, 0.45), squash=(0.6, 0.95))


def rose(seed):
    """Dog rose: three compound leaves of seven small leaflets."""
    rng = np.random.default_rng(seed)
    ls = leaves('LeafSet001')
    c = Card()
    c.twig(curve(0.5, 0.99, 0.5, 0.45, 0.04, 12), 0.007, 0.004, (0.10, 0.07, 0.03))
    for bx, by, ang, L in ((0.49, 0.86, -1.05, 0.46), (0.51, 0.72, 1.0, 0.46), (0.5, 0.56, -0.75, 0.44),
                           (0.5, 0.47, 0.45, 0.42), (0.5, 0.50, -0.08, 0.44)):
        ang += (rng.random() - 0.5) * 0.25
        dx, dy = math.sin(ang), -math.cos(ang)
        c.twig([(bx, by), (bx + dx * L * 0.72, by + dy * L * 0.72)], 0.0035, 0.002, (0.13, 0.13, 0.04))
        tint = jit(rng, (1.0, 1.30, 0.85))
        for k in range(3):
            q = L * (0.22 + 0.22 * k)
            for s in (-1, 1):
                c.leaf(ls[rng.integers(len(ls))], bx + dx * q, by + dy * q, ang + s * 1.05, 0.150 + 0.012 * k,
                       jit(rng, tint, 0.06), shade=0.3)
        c.leaf(ls[rng.integers(len(ls))], bx + dx * L * 0.70, by + dy * L * 0.70, ang, 0.185, jit(rng, tint, 0.06), shade=0.3)
    return c


def juniper(seed):
    rng = np.random.default_rng(seed)
    ls = leaves('LeafSet019', turn=3)
    c = Card()
    c.twig(curve(0.5, 0.99, 0.5, 0.30, 0.03, 10), 0.010, 0.004, (0.07, 0.045, 0.03))
    for bx, by, ang, L in ((0.5, 0.92, -0.95, 0.50), (0.5, 0.90, 0.95, 0.50), (0.5, 0.76, -0.62, 0.54),
                           (0.5, 0.74, 0.65, 0.54), (0.5, 0.62, -0.30, 0.52), (0.5, 0.60, 0.34, 0.54), (0.5, 0.62, 0.0, 0.60)):
        c.leaf(ls[rng.integers(len(ls))], bx, by, ang + (rng.random() - 0.5) * 0.2, L,
               jit(rng, (1.15, 1.10, 1.25)), fold=0.5, shade=0.5)
    return c


def scrub(seed):
    """Dry country: narrow grey leaves in pairs up a pale twig, a few missing."""
    rng = np.random.default_rng(seed)
    al = leaves('LeafSet013')
    ls = [al[i] for i in (1, 3, 4) if i < len(al)]
    c = Card()
    pts = np.asarray(curve(0.5, 0.99, 0.5, 0.25, 0.05, 14))
    c.twig(pts, 0.008, 0.003, (0.21, 0.17, 0.12))
    for i in range(9):
        if rng.random() < 0.1:
            continue
        x, y = pts[1 + int(i * 12 / 9)]
        for s in (-1, 1):
            lum = (0.62, 0.62, 1.7) if rng.random() < 0.85 else (1.1, 0.75, 0.9)
            c.leaf(ls[rng.integers(len(ls))], x, y, s * (0.85 - 0.04 * i + 0.3 * rng.random()), 0.27 + 0.06 * rng.random(),
                   jit(rng, lum), shade=0.3)
    c.leaf(ls[0], pts[-1][0], pts[-1][1], 0.0, 0.24, (0.62, 0.62, 1.7))
    return c


def single(set_id, idx, turn, tint, centred=False, fill=0.96, fold=0.25):
    ls = leaves(set_id, turn)
    lf = ls[idx % len(ls)]
    c = Card()
    h, w = lf.a.shape
    L = fill * min(1.0, h / w)
    c.leaf(lf, 0.5, 0.5 + 0.5 * L if centred else 0.985, 0.0, L, tint, fold=fold, shade=0.0)
    return c


def strips(set_id, idx, tint, n, fold=0.3):
    """`n` tall narrow things side by side, each in its own n-th of the card."""
    ls = leaves(set_id)
    c = Card()
    for k in range(n):
        lf = ls[idx[k] % len(ls)]
        h, w = lf.a.shape
        L = min(0.97, 0.90 / n * h / w)
        c.leaf(lf, (k + 0.5) / n, 0.985, 0.0, L, tint, fold=fold, shade=0.0,
               squash=min(1.0, 0.90 / n / (L * w / h)))
    return c


# --- what is drawn rather than scanned --------------------------------------------------------

def fern(seed):
    """A frond: pinnae in pairs up a rachis, each cut into rounded lobes, shortest at tip and foot."""
    rng = np.random.default_rng(seed)
    c = Card()
    pairs = 20
    for i in range(pairs - 1, -1, -1):
        f = (i + 0.5) / pairs                                  # 0 at the foot
        y = 0.93 - 0.90 * f ** 0.93
        prof = min(1.0, 0.45 + 2.6 * f) * (1.0 - f) ** 0.72 * 1.12
        L = max(0.485 * prof, 0.012)
        w = 0.0300 * (0.35 + 0.65 * (1 - f)) + 0.004
        for s in (-1, 1):
            ang = s * (1.22 - 0.42 * f + (rng.random() - 0.5) * 0.08)
            dx, dy = math.sin(ang), -math.cos(ang)
            wx, wy = c.window(0.5 + 0.5 * dx * L, y + 0.5 * dy * L, 0.62 * L + 0.05)
            gx, gy = wx - 0.5, wy - y - (0.006 if s > 0 else 0.0)
            t = (gx * dx + gy * dy) / L
            d = -gx * dy + gy * dx
            d = d - s * 0.10 * L * t * t                       # sweeps up towards the tip
            lobes = max(5, int(17 * prof))
            ph = t * lobes
            lobe = 0.24 + 0.76 * np.sqrt(np.clip(1 - (2 * (ph - np.floor(ph)) - 1) ** 2, 0, 1))
            half = w * np.clip(1 - np.clip(t, 0, 1) ** 1.6, 0, 1) ** 0.85 * lobe
            a = np.clip((half - np.abs(d)) * W * 0.8 + 0.5, 0, 1) * (t > 0) * (t < 1)
            q = np.clip(d / np.maximum(half, 1e-4), -1, 1)
            mid = np.exp(-(d * W / 2.2) ** 2)
            g = np.asarray(jit(rng, (0.055, 0.155, 0.026), 0.10), np.float32)
            young = np.asarray((0.115, 0.23, 0.04), np.float32)
            col = g[None, None] * (0.75 + 0.35 * lobe)[..., None]
            col = col + (young - g)[None, None] * (np.clip(f * 0.8 + 0.25 * t, 0, 1) * 0.7)[..., None]
            col = col * (1 + 0.6 * mid)[..., None]
            c.shape(a, col, nx=q * 0.5 * -dy * 1.0, ny=-q * 0.5 * dx * -1.0, rough=0.62, thin=np.clip(1 - 0.6 * mid, 0, 1), shade=0.3)
    c.twig([(0.5, 0.995), (0.5, 0.5), (0.5, 0.05)], 0.0075, 0.0015, (0.16, 0.17, 0.055), thin=0.15)
    return c


def flower(petals, col, deep, eye, eye_r, width, notch=0.0, layers=1, seed=1, veins=0.35, length=0.47, centre_dark=0.0,
           ruffle=0.0):
    """A flower head from above."""
    rng = np.random.default_rng(seed)
    c = Card()
    col, deep = np.asarray(col, np.float32), np.asarray(deep, np.float32)
    for lay in range(layers):
        k = 1.0 - 0.20 * lay
        order = rng.permutation(petals)
        for p in order:
            a0 = 2 * math.pi * (p + 0.5 * (lay % 2)) / petals + (rng.random() - 0.5) * 0.10
            L = length * k * (0.92 + 0.08 * rng.random())
            wx, wy = c.window(0.5 + 0.5 * L * math.sin(a0), 0.5 - 0.5 * L * math.cos(a0), L * (0.55 + 0.75 * width) + 0.01)
            dx, dy = wx - 0.5, wy - 0.5
            along = (dx * math.sin(a0) - dy * math.cos(a0)) / L
            across = (dx * math.cos(a0) + dy * math.sin(a0)) / L
            across = across + ruffle * np.sin(along * 17 + p * 2.1) * 0.02
            t = np.clip(along, 0, 1)
            half = width * np.sin(math.pi * np.clip(t, 0, 1) ** 0.75 * 0.5 + 0.12) * np.sqrt(np.clip(1.0 - t ** 7, 0, 1))
            edge = along + notch * np.exp(-(across / (0.28 * width)) ** 2)
            a = np.clip((half - np.abs(across)) * L * W * 0.7 + 0.5, 0, 1) * np.clip((1.0 - edge) * L * W * 0.5, 0, 1) * (along > 0)
            q = np.clip(across / np.maximum(half, 1e-4), -1, 1)
            vn = 0.5 + 0.5 * np.cos(q * 15.0 + np.sin(t * 6) * 0.5)
            m = np.clip(1.0 - t * 1.25, 0, 1) ** 1.5
            pc = col * (0.92 + 0.12 * rng.random())
            cc = pc[None, None] * (1 - veins * 0.45 * vn * (1 - 0.6 * t))[..., None]
            cc = cc + (deep - pc)[None, None] * m[..., None]
            cc = cc * (1.0 - 0.18 * np.abs(q) ** 3)[..., None]
            nx = q * 0.45 * math.cos(a0) + (0.25 - 0.5 * t) * math.sin(a0)
            ny = -q * 0.45 * math.sin(a0) + (0.25 - 0.5 * t) * math.cos(a0)
            c.shape(a, cc, nx, ny, rough=0.62, thin=0.9 - 0.3 * vn, shade=0.35)
    if eye_r > 0:
        wx, wy = c.window(0.5, 0.5, eye_r + 0.02)
        dx, dy = wx - 0.5, wy - 0.5
        r = np.hypot(dx, dy)
        a = np.clip((eye_r - r) * W + 0.5, 0, 1)
        q = np.clip(r / eye_r, 0, 1)
        dots = np.zeros_like(r)
        for i in range(150):                                   # florets on the sunflower spiral
            rr, aa = eye_r * math.sqrt((i + 0.5) / 150), i * 2.399963
            d2 = (dx - rr * math.sin(aa)) ** 2 + (dy + rr * math.cos(aa)) ** 2
            dots = np.maximum(dots, np.exp(-d2 / (eye_r * 0.05) ** 2))
        ec = np.asarray(eye, np.float32)[None, None] * ((0.55 + 0.75 * dots) * (1.0 - 0.35 * q ** 3))[..., None]
        if centre_dark:
            ec = ec * (1 - centre_dark * np.exp(-(r / (eye_r * 0.5)) ** 2))[..., None]
        c.shape(a, ec, dx / eye_r * 0.8, -dy / eye_r * 0.8, rough=0.8, thin=0.1, shade=0.5)
    return c


def spire(seed):
    """A foxglove's raceme from the side: bells hanging off a stem, buds at the tip."""
    rng = np.random.default_rng(seed)
    c = Card()
    c.twig(curve(0.5, 0.995, 0.5, 0.02, 0.012, 10), 0.010, 0.004, (0.10, 0.17, 0.045), thin=0.2)
    rows = 14
    for i in range(rows):
        f = i / (rows - 1)                                     # 0 the lowest, the biggest
        y = 0.90 - 0.86 * f ** 0.92 + (rng.random() - 0.5) * 0.012
        sz = (0.150 * (1 - f) ** 0.70 + 0.016) * (0.85 + 0.3 * rng.random())
        for s in (rng.permutation([-1, 1, 0]) if f < 0.8 else [-1, 1]):
            ang = s * (1.25 + 0.35 * rng.random()) + (0.2 if s == 0 else 0) * (rng.random() - 0.5) * 6 + math.pi * 0.0
            down = 0.75 if f < 0.7 else -0.2
            dirx, diry = math.sin(ang) if s else 0.25 * (rng.random() - 0.5), down * (1.0 if s == 0 else 0.55)
            nrm = math.hypot(dirx, diry)
            dirx, diry = dirx / nrm, diry / nrm
            x0 = 0.5 + 0.008 * s
            wx, wy = c.window(x0 + 0.5 * dirx * sz, y + 0.5 * diry * sz, sz * 1.0 + 0.01)
            gx, gy = wx - x0, wy - y
            t = (gx * dirx + gy * diry) / sz
            d = (-gx * diry + gy * dirx) / sz
            half = 0.10 + 0.24 * np.clip(t, 0, 1) ** 0.55 + 0.09 * np.clip((t - 0.82) / 0.18, 0, 1) ** 2
            a = np.clip((half - np.abs(d)) * sz * W * 0.7 + 0.5, 0, 1) * (t > 0) * np.clip((1.02 - 0.10 * (d / 0.4) ** 2 - t) * sz * W * 0.6, 0, 1)
            q = np.clip(d / half, -1, 1)
            base = np.asarray(jit(rng, (0.40, 0.13, 0.33), 0.16), np.float32)
            bud = np.asarray((0.22, 0.30, 0.10), np.float32)
            col = (base * (1 - f ** 3 * 0.8) + bud * f ** 3 * 0.8)[None, None] * (1.12 - 0.35 * np.abs(q) ** 2)[..., None]
            mouth = np.exp(-((t - 0.95) / 0.07) ** 2)
            col = col + (np.asarray((0.80, 0.55, 0.72), np.float32)[None, None] - col) * (mouth * 0.75)[..., None]
            sp = (np.sin(t * 46 + 2 * np.sin(q * 9)) * np.sin(q * 13) > 0.55) * (t > 0.72)
            col = col * (1 - 0.6 * sp)[..., None]
            c.shape(a, col, nx=-q * diry * 0.7, ny=-q * dirx * 0.7, rough=0.55, thin=0.75, shade=0.5)
    return c


def heather(seed):
    rng = np.random.default_rng(seed)
    c = Card()
    stems = [(0.5, 0.0, 0.92)] + [(0.5 + s * 0.02, s * (0.28 + 0.16 * k), 0.78 - 0.13 * k) for k in range(3) for s in (-1, 1)]
    for bx, lean, L in stems[::-1]:
        x1, y1 = bx + math.sin(lean) * L, 0.99 - math.cos(lean) * L
        pts = np.asarray(curve(bx, 0.99, x1, y1, 0.0, 30))
        c.twig(pts, 0.006, 0.002, (0.12, 0.07, 0.045))
        n = 46
        for i in range(n):
            f = i / n
            p = pts[0] + (pts[-1] - pts[0]) * (0.10 + 0.90 * f)
            s = 1 if i % 2 else -1
            a0 = lean + s * (0.9 + 0.5 * rng.random())
            if f < 0.38:
                ln, wd, col = 0.036, 0.0055, jit(rng, (0.06, 0.12, 0.035))
            else:
                ln, wd = 0.030 * (1.15 - 0.55 * f), 0.0105 * (1.15 - 0.5 * f)
                col = jit(rng, (0.36, 0.17, 0.33) if rng.random() < 0.75 else (0.48, 0.30, 0.44), 0.18)
            q = p + np.array([math.sin(a0), -math.cos(a0)]) * ln
            c.twig([p, (p + q) / 2, q], wd * 0.7, wd, col, thin=0.7, rough=0.7)
    return c


def blade(seed):
    """A reed's leaf: parallel veins, narrowing to its tip, a keel down the middle."""
    c = Card()
    q = (c.x - 0.5) / (0.46 * np.clip(c.y * 2.6, 0.0, 1.0) ** 0.55 + 1e-4)
    a = np.clip((1 - np.abs(q)) * 60, 0, 1) * (c.y > 0.004)
    vn = 0.5 + 0.5 * np.cos(c.x * W * 0.13)
    streak = blur(np.random.default_rng(seed).random((W, W)).astype(np.float32).mean(axis=0, keepdims=True).repeat(W, 0), 3)
    streak = (streak - streak.mean()) / (streak.std() + 1e-6)
    keel = np.exp(-(q * 9) ** 2)
    dry = np.clip(1 - c.y * 5, 0, 1)[..., None]
    g = np.asarray((0.095, 0.185, 0.045), np.float32)[None, None] * (0.85 + 0.2 * vn + 0.06 * streak + 0.35 * keel)[..., None]
    col = g + (np.asarray((0.36, 0.27, 0.12), np.float32)[None, None] - g) * dry
    c.shape(a, col, nx=np.clip(q, -1, 1) * 0.35 + 0.12 * np.sin(c.x * W * 0.13), ny=0.0, rough=0.5, thin=1 - 0.4 * vn - 0.4 * keel, shade=0)
    return c


def bark(set_id):
    rgb, _, n, rough = read_maps(set_id)
    c = Card()
    grow = lambda m, mode: np.asarray(Image.fromarray(np.uint8(np.clip(m, 0, 1) * 255), mode).resize((W, W), Image.LANCZOS), np.float32) / 255.0
    c.rgb = to_linear(grow(rgb, 'RGB'))
    c.n = grow(n, 'RGB') * 2 - 1
    c.rough = grow(rough, 'L')
    c.a[:] = 1.0
    return c


LAYERS = {
    'hazel_a': lambda: hazel(11), 'hazel_b': lambda: hazel(12),
    'box_a': lambda: box(21), 'box_b': lambda: box(22),
    'laurel_a': lambda: laurel(31), 'laurel_b': lambda: laurel(32),
    'rose_a': lambda: rose(41), 'rose_b': lambda: rose(42),
    'juniper_a': lambda: juniper(51), 'juniper_b': lambda: juniper(52),
    'scrub_a': lambda: scrub(61), 'scrub_b': lambda: scrub(62),
    'geranium': lambda: single('LeafSet025', 4, 0, (0.85, 0.80, 0.9), centred=True),
    'dock': lambda: single('LeafSet023', 0, 1, (0.55, 0.66, 0.8), fold=0.3),
    'dandelion': lambda: strips('LeafSet020', (3, 4, 0), (0.55, 0.72, 0.5), 3),
    'seed_a': lambda: strips('Foliage002', (0, 1, 2, 3), (1.15, 1.1, 1.0), 4),
    'seed_b': lambda: strips('Foliage003', (0, 1, 2, 3), (1.5, 1.7, 1.2), 4),
    'fern': lambda: fern(71),
    'blade': lambda: blade(81),
    'daisy': lambda: flower(21, (0.80, 0.80, 0.78), (0.62, 0.66, 0.50), (0.78, 0.47, 0.03), 0.135, 0.125, notch=0.03, seed=91, veins=0.18),
    'fl_geranium': lambda: flower(5, (0.42, 0.20, 0.62), (0.70, 0.62, 0.78), (0.45, 0.50, 0.25), 0.035, 0.40, notch=0.05, seed=92, veins=0.8),
    'fl_rose': lambda: flower(5, (0.80, 0.36, 0.47), (0.86, 0.80, 0.72), (0.72, 0.50, 0.08), 0.085, 0.50, notch=0.10, seed=93, veins=0.2, ruffle=1.0),
    'fl_poppy': lambda: flower(4, (0.74, 0.050, 0.022), (0.05, 0.012, 0.012), (0.10, 0.12, 0.05), 0.070, 0.80, seed=94, veins=0.35, ruffle=2.0, centre_dark=0.6, length=0.41),
    'fl_dandelion': lambda: flower(30, (0.86, 0.60, 0.020), (0.80, 0.42, 0.01), (0.82, 0.48, 0.01), 0.07, 0.085, layers=4, seed=95, veins=0.25),
    'spire': lambda: spire(101),
    'heather': lambda: heather(111),
    'bark': lambda: bark('Bark011'),
}
OPAQUE = {'bark'}


# --- packing ----------------------------------------------------------------------------------

def down2(a):
    return 0.25 * (a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2])


def bake(name):
    c = LAYERS[name]()
    n = c.n / np.maximum(np.linalg.norm(c.n, axis=2, keepdims=True), 1e-6)
    k = c.a[..., None]
    a = down2(c.a)
    maps = np.dstack([c.rgb, n, c.rough[..., None], c.thin[..., None]])
    pre = down2(maps * k)
    # Colour under the gaps, from ever coarser averages, so a mip never pulls in black.
    full = pre.copy()
    aw = a.copy()
    chain = [(pre, a)]
    while chain[-1][0].shape[0] > 1:
        chain.append((down2(chain[-1][0]), down2(chain[-1][1])))
    fill = chain[-1][0] / max(float(chain[-1][1][0, 0]), 1e-6)
    for p, q in reversed(chain[:-1]):
        fill = np.repeat(np.repeat(fill, 2, 0), 2, 1)
        w = np.clip(q, 0, 1)[..., None]
        fill = np.where(w > 1e-4, p / np.maximum(w, 1e-4) * w + fill * (1 - w), fill)
    full = fill
    solid = a > 0.5
    mean = full[solid].mean(axis=0) if solid.any() else full.mean(axis=(0, 1))
    cover = float(solid.mean())
    A, B = b'', b''
    m, al = full, a
    lvl = SIZE
    while True:
        out_a = al
        if name not in OPAQUE and lvl < SIZE and 0.0 < cover < 1.0:
            t = float(np.quantile(al, 1.0 - cover))
            if t > 1e-3:
                out_a = np.clip(al * (0.5 / t), 0, 1)
        nn = m[..., 3:6] / np.maximum(np.linalg.norm(m[..., 3:6], axis=2, keepdims=True), 1e-6)
        ia = np.dstack([to_srgb(m[..., :3]), out_a])
        ib = np.dstack([nn[..., 0] * 0.5 + 0.5, nn[..., 1] * 0.5 + 0.5, m[..., 6], m[..., 7]])
        A += np.round(np.clip(ia, 0, 1) * 255).astype(np.uint8).tobytes()
        B += np.round(np.clip(ib, 0, 1) * 255).astype(np.uint8).tobytes()
        if lvl == 1:
            break
        w = np.maximum(al, 1e-3)[..., None]
        m, al = down2(m * w) / down2(np.repeat(w, 1, 2)), down2(al)
        lvl //= 2
    return name, mean, A, B, cover


def read_pack():
    """The cards already baked, by name."""
    if not os.path.exists(OUT):
        return {}
    with open(OUT, 'rb') as f:
        magic, size, mips, n = f.read(4), *struct.unpack('<III', f.read(12))
        if magic != b'FOL1' or size != SIZE:
            return {}
        heads = [(f.read(24).rstrip(b'\0').decode('ascii'), struct.unpack('<4f', f.read(16))) for _ in range(n)]
        each = sum(4 * (size >> m) ** 2 for m in range(mips))
        a = [f.read(each) for _ in range(n)]
        b = [f.read(each) for _ in range(n)]
    return {h[0]: (h[0], np.array([*h[1][:3], 0, 0, 0, h[1][3]]), a[i], b[i], 0.0) for i, h in enumerate(heads)}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def fetch(item):
    set_id, info, record = item
    if not set_id.isalnum():
        raise RuntimeError(f'bad set id {set_id!r}')
    path = os.path.join(DOWNLOAD, f'{set_id}_1K-JPG.zip')
    if not os.path.exists(path):
        req = urllib.request.Request(f'https://ambientcg.com/get?file={set_id}_1K-JPG.zip',
                                     headers={'User-Agent': 'texture-fetch/1.0'})
        with urllib.request.urlopen(req, timeout=120) as r, open(path + '.part', 'wb') as f:
            while True:
                block = r.read(1 << 20)
                if not block:
                    break
                f.write(block)
        os.replace(path + '.part', path)
        print(f'downloaded {set_id} ({os.path.getsize(path) / 1e6:.1f} MB)')
    digest = sha256(path)
    if not record and info.get('sha256') and info['sha256'] != digest:
        raise RuntimeError(f'{set_id}: sha256 {digest} does not match the manifest')
    return set_id, digest


def main():
    record = '--record' in sys.argv
    with open(MANIFEST, encoding='utf-8') as f:
        manifest = json.load(f)
    os.makedirs(DOWNLOAD, exist_ok=True)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(6) as ex:
        for set_id, digest in ex.map(fetch, [(k, v, record) for k, v in manifest['sets'].items()]):
            if record:
                manifest['sets'][set_id]['sha256'] = digest
    if record:
        with open(MANIFEST, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(manifest, f, indent=2)
            f.write('\n')
    newest = max([os.path.getmtime(os.path.abspath(__file__))] +
                 [os.path.getmtime(os.path.join(DOWNLOAD, f'{k}_1K-JPG.zip')) for k in manifest['sets']])
    only = sys.argv[sys.argv.index('--only') + 1].split(',') if '--only' in sys.argv else []
    if not only and '--rebake' not in sys.argv and '--sheet' not in sys.argv and os.path.exists(OUT) and os.path.getmtime(OUT) > newest:
        print('foliage.bin is up to date')
        return
    names = list(LAYERS)
    with concurrent.futures.ProcessPoolExecutor(min(10, max(1, (os.cpu_count() or 4) // 2))) as ex:
        old = read_pack() if only else {}
        fresh = {d[0]: d for d in ex.map(bake, [n for n in names if n in only or n not in old])}
    done = [fresh.get(n) or old[n] for n in names]
    mips = int(math.log2(SIZE)) + 1
    with open(OUT + '.tmp', 'wb') as f:
        f.write(b'FOL1' + struct.pack('<III', SIZE, mips, len(done)))
        for name, mean, _, _, _ in done:
            f.write(name.encode('ascii').ljust(24, b'\0') + struct.pack('<4f', *[float(x) for x in mean[:3]], float(mean[6])))
        for d in done:
            f.write(d[2])
        for d in done:
            f.write(d[3])
    os.replace(OUT + '.tmp', OUT)
    for name, mean, _, _, cover in done:
        print(f'{name:14s} covers {cover * 100:4.1f}%  albedo {mean[0]:.3f} {mean[1]:.3f} {mean[2]:.3f}')
    print(f'{OUT}: {len(done)} cards at {SIZE}^2, {os.path.getsize(OUT) / 1e6:.0f} MB')
    if '--sheet' in sys.argv:
        path = sys.argv[sys.argv.index('--sheet') + 1]
        cols, t = 7, 256
        sheet = Image.new('RGB', (cols * t, ((len(done) + cols - 1) // cols) * (t + 14)), (96, 100, 110))
        dr = ImageDraw.Draw(sheet)
        for i, d in enumerate(done):
            im = Image.frombytes('RGBA', (SIZE, SIZE), d[2][:SIZE * SIZE * 4]).resize((t, t), Image.LANCZOS)
            sheet.paste(im, (i % cols * t, i // cols * (t + 14)), im)
            dr.text((i % cols * t + 4, i // cols * (t + 14) + t), d[0], fill=(255, 255, 255))
        sheet.save(path)


if __name__ == '__main__':
    main()
