"""Fit the far wake's cusp to the wave solver (ADR-026 phase 5).

`engine.exe --wake-test` writes build/far_dump.txt (a hull at 2.5 m/s) and
build/far_dump2.txt (3.7 m/s): x behind, y aside, the solver's height, the
far wake's. This replays engine/render/far_wake.h's fw_kelvin in numpy and
searches the three numbers stationary phase cannot give -- how much the
wedge narrows with the Froude number, the cusp's floor on |g''| and how
fast past the cusp it fades -- for the best correlation with the solver,
printing the gain (archetypes.json `far_gain`) at each.

    python -I tools/profile/far_wake_fit.py
"""
import numpy as np

AL, AC, P, D0, DS, KMAX = 1.5, 0.75, 0.15, 1 / 40, 0.004, 2 * np.pi


def load(fn, U, track):
    d = np.loadtxt(fn)
    X, Y, S = d[:, 0], np.abs(d[:, 1]), d[:, 2]
    m = (X >= 14) & (X <= 46)
    return X[m], Y[m], S[m], U, track


def sstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def model(X, Y, U, track, floor, slope, cw):
    narrow = min(max(1.0 + slope * U / np.sqrt(9.81 * 2 * AL), 1.05), 1.5)
    x, y = X, Y * narrow
    r = np.sqrt(x * x + y * y)
    c, s, tanth = x / r, y / r, y / x
    past = np.maximum(tanth - 0.35355, 0) / cw
    edge = np.exp(-past * past)
    tc = np.minimum(tanth, 0.35355 * 0.999)
    disc = np.sqrt(np.maximum(1 - 8 * tc * tc, 0))
    k0 = 9.81 / U ** 2
    h = np.zeros_like(x)
    age = x / U
    for j in range(2):
        t = 2 * tc / (1 + disc) if j == 0 else np.minimum((1 + disc) / np.maximum(4 * tc, 1e-4), 30)
        S2 = 1 + t * t
        Sq = np.sqrt(S2)
        cp, sp = 1 / Sq, -t / Sq
        g = Sq * (c - t * s)
        gpp = S2 * Sq * (c - 4 * t * s)
        k = k0 * S2
        hull = np.exp(-k * k * (AL * AL * cp * cp + AC * AC * sp * sp) / 16)
        band = 1 - sstep(0.8 * KMAX, KMAX, k)
        damp = np.exp(-age * (D0 + DS * k * k))
        made = x / (1 - 0.5 * cp * cp)
        mk = np.clip((track - made) / (0.1 * made + 4), 0, 1)
        amp = -P * AL * AC * k0 * k0 * S2 * S2 * hull * band * damp * mk * 2.5066283 / np.sqrt(
            k0 * r * np.maximum(np.abs(gpp), floor))
        ph = k0 * r * g + np.where(gpp >= 0, -np.pi / 4, np.pi / 4)
        h += amp * np.cos(ph)
    return h * edge


def main():
    sets = [load('build/far_dump.txt', 2.5, 100.0), load('build/far_dump2.txt', 3.7, 111.0)]
    rows = []
    for slope in (0.25, 0.3, 0.35):
        for floor in (0.5, 0.65, 0.8):
            for cw in (0.05, 0.065, 0.08):
                out = []
                for (X, Y, S, U, track) in sets:
                    F = model(X, Y, U, track, floor, slope, cw)
                    out.append((np.corrcoef(S, F)[0, 1], (S * F).sum() / (F * F).sum()))
                rows.append((min(o[0] for o in out), slope, floor, cw, out))
    rows.sort(key=lambda r: -r[0])
    for r in rows[:5]:
        print('narrow 1 + %.2f Fr, floor %.2f, cusp %.3f:' % (r[1], r[2], r[3]),
              ', '.join('corr %.3f gain %.3f' % o for o in r[4]))


if __name__ == '__main__':
    main()
