#!/usr/bin/env python3
"""The responses of the examples of convolve, computed: no recording, hence no licence to look for.

    python3 make-responses.py

writes room.wav, hall.wav and plate.wav (stereo), combo.wav and stack.wav (mono), 16 bits,
44100 Hz, in the folder of the script. The same files at each run.
"""

import math
import random
import struct
import wave
from pathlib import Path

SR = 44100
HERE = Path(__file__).resolve().parent


def write(name, channels, energy):
    """16 bits; each channel has the energy given, unless its largest sample would exceed 0.95"""
    gain = min(min(math.sqrt(energy / sum(x * x for x in h)), 0.95 / max(map(abs, h))) for h in channels)
    data = bytearray()
    for frame in zip(*channels):
        for x in frame:
            data += struct.pack("<h", round(32767 * gain * x))
    with wave.open(str(HERE / name), "wb") as f:
        f.setnchannels(len(channels))
        f.setsampwidth(2)
        f.setframerate(SR)
        f.writeframes(bytes(data))
    print(f"{name}: {len(channels)} channel(s), {len(channels[0])} samples, {len(data) // 1024} KB")


def biquad(x, b, a):
    y, x1, x2, y1, y2 = [], 0.0, 0.0, 0.0, 0.0
    for v in x:
        w = (b[0] * v + b[1] * x1 + b[2] * x2 - a[1] * y1 - a[2] * y2) / a[0]
        x2, x1, y2, y1 = x1, v, y1, w
        y.append(w)
    return y


def lowpass(x, f, q=0.7071):
    w = 2 * math.pi * f / SR
    c, s = math.cos(w), math.sin(w) / (2 * q)
    return biquad(x, [(1 - c) / 2, 1 - c, (1 - c) / 2], [1 + s, -2 * c, 1 - s])


def highpass(x, f, q=0.7071):
    w = 2 * math.pi * f / SR
    c, s = math.cos(w), math.sin(w) / (2 * q)
    return biquad(x, [(1 + c) / 2, -1 - c, (1 + c) / 2], [1 + s, -2 * c, 1 - s])


def peak(x, f, gain, q):
    g = 10 ** (gain / 40)
    w = 2 * math.pi * f / SR
    c, s = math.cos(w), math.sin(w) / (2 * q)
    return biquad(x, [1 + s * g, -2 * c, 1 - s * g], [1 + s / g, -2 * c, 1 - s / g])


def echoes(n, size, source, ear, absorption, until):
    """The first echoes of a shoebox, by the images of the source in its walls (Allen and Berkley, 1979)"""
    h = [0.0] * n
    reach = [int(340 * until / (2 * s)) + 1 for s in size]
    for ix in range(-reach[0], reach[0] + 1):
        for iy in range(-reach[1], reach[1] + 1):
            for iz in range(-reach[2], reach[2] + 1):
                for p in range(8):
                    side = (p & 1, p >> 1 & 1, p >> 2 & 1)
                    images = (ix, iy, iz)
                    d = math.dist(ear, [(1 - 2 * q) * s + 2 * i * l for q, s, i, l in zip(side, source, images, size)])
                    t = d / 340
                    if t < until:
                        walls = sum(abs(i - q) + abs(i) for i, q in zip(images, side))
                        at = t * SR
                        k = int(at)
                        a = (1 - absorption) ** walls / max(d, 0.3)
                        if k + 1 < n:  # between two samples
                            h[k] += a * (k + 1 - at)
                            h[k + 1] += a * (at - k)
    return h


def tail(n, seed, start, bands):
    """A noise whose bands (low, high, level, duration for 60 dB) decay each at its own speed, from 'start' on"""
    draw = random.Random(seed)
    h = [0.0] * n
    first = int(start * SR)
    for low, high, level, t60 in bands:
        x = lowpass(highpass([draw.gauss(0, 1) for _ in range(n)], low), high)
        for k in range(first // 2, n):
            rise = min(1.0, (k - first // 2) / max(1, first // 2))
            h[k] += rise * level * x[k] * 10 ** (-3 * k / SR / t60)
    return h


def end(h):
    """The last tenth fades out"""
    n, m = len(h), len(h) // 10
    return [x * min(1.0, 0.5 - 0.5 * math.cos(math.pi * (n - k) / m)) if n - k < m else x for k, x in enumerate(h)]


def space(seconds, size, source, ears, absorption, until, level, bands):
    n = int(seconds * SR)
    channels = []
    for c, ear in enumerate(ears):
        early = highpass(echoes(n, size, source, ear, absorption, until), 40)
        late = tail(n, 100 + c, until, bands)
        channels.append(end([a + level * b for a, b in zip(early, late)]))
    return channels


def cabinet(resonance, bright, top):
    x = [1.0] + [0.0] * 1499
    x = highpass(x, resonance, 1.3)
    x = peak(x, resonance * 4, -4, 0.8)
    x = peak(x, bright, 7, 1.4)
    return [end(lowpass(lowpass(x, top, 0.9), top * 1.15, 0.6))]


write("room.wav", space(0.5, (5.2, 4.1, 2.7), (1.3, 2.9, 1.4), ((3.6, 1.5, 1.5), (3.6, 1.7, 1.5)), 0.25, 0.06, 0.012,
                        [(150, 1000, 1.0, 0.5), (1000, 5000, 0.9, 0.4), (5000, 12000, 0.5, 0.25)]), 2.0)
write("hall.wav", space(2.0, (38, 23, 15), (6, 11, 1.8), ((21, 10, 1.7), (21, 10.4, 1.7)), 0.12, 0.1, 0.0035,
                        [(80, 500, 1.0, 2.6), (500, 3000, 1.0, 2.1), (3000, 9000, 0.7, 1.1)]), 2.0)
write("plate.wav", [end(tail(int(1.5 * SR), 200 + c, 0.004, [(200, 1200, 0.7, 1.7), (1200, 6000, 1.0, 1.5), (6000, 15000, 1.0, 1.0)]))
                    for c in range(2)], 2.0)
write("combo.wav", cabinet(105, 2800, 5200), 2.0)
write("stack.wav", cabinet(75, 2300, 4600), 2.0)
