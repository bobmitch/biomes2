"""Splash sounds, made here rather than recorded (docs/adr-026-water-interaction.md, phase 2).

The committed Kenney packs hold no water, and a splash is a well-understood
sound: an impact (a burst of broadband noise), a body of churning water (noise
whose brightness falls away as it settles), and BUBBLES -- every bubble a
splash entrains rings as a damped sinusoid at its Minnaert frequency, about
3.26 kHz / (radius in mm), its pitch rising a little as it reaches the
surface. That last part is what makes water sound like water, and it is what
a noise burst alone lacks.

    python -I tools/audio/make_splashes.py

writes assets/audio/synth/{splash,plop,stroke}_{0..3}.wav, 44.1 kHz mono
16-bit, from fixed seeds (so they come out the same every time). CC0 / public
domain, like the rest of what this repository makes.
"""
import os
import sys
import wave

import numpy as np

RATE = 44100


def lowpass(x, cutoff):
    """One-pole low pass; `cutoff` may be an array (a sweep)."""
    a = np.exp(-2.0 * np.pi * np.broadcast_to(cutoff, x.shape) / RATE)
    y = np.empty_like(x)
    acc = 0.0
    for i in range(len(x)):
        acc = (1.0 - a[i]) * x[i] + a[i] * acc
        y[i] = acc
    return y


def highpass(x, cutoff):
    return x - lowpass(x, cutoff)


def bubble(t, onset, f0, decay, amp, rise):
    """A Minnaert bubble: a damped sine whose pitch rises by `rise` as it lives."""
    tt = t - onset
    out = np.zeros_like(t)
    m = tt >= 0.0
    tt = tt[m]
    f = f0 * (1.0 + rise * (1.0 - np.exp(-tt / decay)))
    phase = 2.0 * np.pi * np.cumsum(f) / RATE
    out[m] = amp * np.sin(phase) * np.exp(-tt / decay)
    return out


def make(kind, seed):
    rng = np.random.default_rng(seed)
    if kind == "splash":
        dur, impact_amp, body_amp, body_s, nb, bub_span, rbub = 1.4, 0.9, 0.55, 0.45, 26, 0.7, (1.0, 6.0)
    elif kind == "plop":
        dur, impact_amp, body_amp, body_s, nb, bub_span, rbub = 0.45, 0.35, 0.12, 0.08, 3, 0.05, (2.5, 5.0)
    else:  # stroke: a hand going in and pulling through
        dur, impact_amp, body_amp, body_s, nb, bub_span, rbub = 0.7, 0.3, 0.35, 0.22, 8, 0.35, (1.5, 5.5)
    n = int(dur * RATE)
    t = np.arange(n) / RATE
    noise = rng.standard_normal(n)
    # The impact: bright noise, a few milliseconds up and gone in ~80 ms.
    env_i = np.minimum(t / 0.004, 1.0) * np.exp(-t / (0.035 + 0.03 * rng.random()))
    impact = highpass(lowpass(noise, 5000.0), 250.0) * env_i * impact_amp
    # The body: noise churning down -- its brightness falls as it settles.
    cut = 3500.0 * np.exp(-t / (body_s * 1.2)) + 350.0
    env_b = np.minimum(t / 0.02, 1.0) * np.exp(-t / body_s)
    body = highpass(lowpass(rng.standard_normal(n), cut), 120.0) * env_b * body_amp
    # The bubbles: radii in mm, Minnaert's 3.26 kHz / r; small ones later
    # (the drops falling back), big ones early (the cavity closing).
    bub = np.zeros(n)
    for k in range(nb):
        r = rng.uniform(*rbub)
        onset = rng.uniform(0.0, bub_span) * (0.4 + 0.6 * (rbub[1] - r) / (rbub[1] - rbub[0]))
        f0 = 3260.0 / r
        decay = 0.012 + 0.05 * rng.random() * (r / rbub[1])
        amp = 0.35 * rng.uniform(0.3, 1.0) * (1.0 if kind != "plop" else 1.6)
        bub += bubble(t, onset, f0, decay, amp, rise=rng.uniform(0.05, 0.25))
    x = impact + body + bub
    # A short fade out and a normalisation to -3 dBFS peak.
    fade = np.minimum((dur - t) / 0.05, 1.0)
    x *= fade
    x /= max(np.max(np.abs(x)), 1e-9)
    x *= 0.7
    return x


def write(path, x):
    pcm = (np.clip(x, -1.0, 1.0) * 32767.0).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())


def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
    out = os.path.normpath(os.path.join(root, "assets", "audio", "synth"))
    os.makedirs(out, exist_ok=True)
    for kind, base in (("splash", 1000), ("plop", 2000), ("stroke", 3000)):
        for i in range(4):
            p = os.path.join(out, f"{kind}_{i}.wav")
            write(p, make(kind, base + i))
            print(p)
    return 0


if __name__ == "__main__":
    sys.exit(main())
