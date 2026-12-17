#!/usr/bin/env python3
"""Lower bound of the peak of any schedule of overlapping spectral frames (FFT DIF -> gate ->
inverse DIT), one frame every h = N/R instants : the largest density over a window [a, b] of
the work released at or after a and due at or before b, in multiples of the flat level
(R * W / N). EDF reaches it up to rounding (unit-size operations, precedence folded into the
releases and the deadlines)."""
import sys, numpy as np
import importlib.util
from pathlib import Path
spec = importlib.util.spec_from_file_location("pf", Path(__file__).resolve().parent / "progressive-fft.py"); pf = importlib.util.module_from_spec(spec); spec.loader.exec_module(pf)

def frame_rel_dl(N, d):
    ops, holder = pf.build(N)
    rel = []
    for kind, a, b, w, preds in ops:
        rel.append(max((-(1 + p)) if p < 0 else rel[p] for p in preds))
    INF = 1 << 40
    dl = [INF] * len(ops)
    for j, k in enumerate(holder):
        dl[k] = min(dl[k], N - 1 + j + d)
    for k in range(len(ops) - 1, -1, -1):
        for p in ops[k][4]:
            if p >= 0: dl[p] = min(dl[p], dl[k])
    cost = [pf.BUTTERFLY if o[0] != 1 else pf.GATE for o in ops]
    return np.array(rel), np.array(dl), np.array(cost, dtype=float)

def bound(N, R, d):
    h = N // R
    rel, dl, cost = frame_rel_dl(N, d)
    W = cost.sum()
    M = 16 * R + 8                     # frames m = 0 .. M-1, frame m starts at m*h
    T = M * h + 2 * N + d
    G = np.zeros((T, T))
    for m in range(M):
        np.add.at(G, (rel + m * h, dl + m * h), cost)
    # S[a, b] = work with rel >= a and dl <= b
    S = np.cumsum(np.cumsum(G[::-1, :], axis=0)[::-1, :], axis=1)
    lo, hi = 2 * N + d, (M - 1) * h   # windows inside the steady part : every frame that can touch them exists
    best = 0.0
    a_idx = np.arange(lo, hi)
    for a in a_idx:
        b = np.arange(a, hi)
        dens = S[a, b] / (b - a + 1)
        best = max(best, dens.max())
    flat = R * W / N
    return best / flat

N = int(sys.argv[1]) if len(sys.argv) > 1 else 256
print(f"N = {N} : peak of the best schedule, in multiples of the flat level (R frames of work per N instants)")
print("R\thop\t" + "\t".join(f"d={lab}" for lab in ["0", "N/32", "N/16", "N/8", "N/4", "N/2", "N"]))
for R in (1, 2, 4, 8):
    row = [bound(N, R, d) for d in (0, N // 32, N // 16, N // 8, N // 4, N // 2, N)]
    print(f"{R}\tN/{R}\t" + "\t".join(f"{v:.2f}" for v in row), flush=True)
