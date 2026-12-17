#!/usr/bin/env python3
"""The schedules of a spectral frame, FFT -> processing of the bins -> inverse FFT, by phase :
which decomposition of the FFT leaves the least work at the last instant of a frame, and what an
added latency of d instants removes.

A frame of N real samples arrives one sample per instant (instants 0 .. N-1) ; the result j
leaves at the instant N - 1 + d + j. The graph of the frame is built here for several radix-2
decompositions of the forward and of the inverse FFT, with a processing of each bin that reads
its whole value (a gate : |X|^2 against a threshold), so that no algebra moves a bin across the
processing. Each node is one butterfly (10 operations), one processing of a bin (6 operations),
or the read of a sample (0) ; its release is the last sample it depends on, its deadline the
first result that needs it.

For each pair of decompositions, the script gives the work forced at the last instant N - 1
(released at N - 1 and due at N - 1 + d with d = 0), and the peak of a list schedule (by
earliest deadline, each node at the first instant its operands and the capacity allow) for
several added latencies d, in multiples of the flat level (the work of a frame over N).
"""

import sys

BUTTERFLY, PROCESS = 10, 6


def forward(kind, N, nodes):
    """the forward FFT of the N samples (nodes 0 .. N-1, real) : the list of the N nodes that
    hold the bins 0 .. N-1, in natural order"""
    L = N.bit_length() - 1
    rev = lambda i: int(format(i, f"0{L}b")[::-1], 2)
    if kind == "DIT":
        # bit-reversed input, natural output : stage s combines elements 2^(s-1) apart
        cur = [i for i in range(N)]
        cur = [cur[rev(i)] for i in range(N)]
        span = 1
        while span < N:
            nxt = list(cur)
            for start in range(0, N, 2 * span):
                for k in range(span):
                    a, b = start + k, start + k + span
                    n = len(nodes)
                    nodes.append((BUTTERFLY, [cur[a], cur[b]]))
                    nxt[a] = nxt[b] = n
            cur, span = nxt, span * 2
        return cur
    if kind == "DIF":
        # natural input, bit-reversed output : stage s combines elements N/2^s apart
        cur = [i for i in range(N)]
        span = N // 2
        while span >= 1:
            nxt = list(cur)
            for start in range(0, N, 2 * span):
                for k in range(span):
                    a, b = start + k, start + k + span
                    n = len(nodes)
                    nodes.append((BUTTERFLY, [cur[a], cur[b]]))
                    nxt[a] = nxt[b] = n
            cur, span = nxt, span // 2
        return [cur[rev(i)] for i in range(N)]
    raise ValueError(kind)


def _inverse(kind, N, bins, nodes):
    """the inverse FFT of the bins : the list of the N nodes of the results, in natural order"""
    L = N.bit_length() - 1
    rev = lambda i: int(format(i, f"0{L}b")[::-1], 2)
    if kind == "DIT":
        cur = [bins[rev(i)] for i in range(N)]
        span = 1
        while span < N:
            nxt = list(cur)
            for start in range(0, N, 2 * span):
                for k in range(span):
                    a, b = start + k, start + k + span
                    n = len(nodes)
                    nodes.append((BUTTERFLY, [cur[a], cur[b]]))
                    nxt[a] = nxt[b] = n
            cur, span = nxt, span * 2
        return cur
    if kind == "DIF":
        cur = list(bins)
        span = N // 2
        while span >= 1:
            nxt = list(cur)
            for start in range(0, N, 2 * span):
                for k in range(span):
                    a, b = start + k, start + k + span
                    n = len(nodes)
                    nodes.append((BUTTERFLY, [cur[a], cur[b]]))
                    nxt[a] = nxt[b] = n
            cur, span = nxt, span // 2
        return [cur[rev(i)] for i in range(N)]
    raise ValueError(kind)


def frame(fwd, inv, N):
    nodes = [(0, []) for _ in range(N)]  # the samples
    X = forward(fwd, N, nodes)
    Y = []
    for m in range(N):
        Y.append(len(nodes))
        nodes.append((PROCESS, [X[m]]))
    out = _inverse(inv, N, Y, nodes)
    return nodes, out


def windows(nodes, out, N):
    rel = [0] * len(nodes)
    for k, (c, preds) in enumerate(nodes):
        rel[k] = k if k < N else max(rel[p] for p in preds)
    INF = 1 << 40
    dl = [INF] * len(nodes)
    for j, k in enumerate(out):
        dl[k] = min(dl[k], N - 1 + j)
    for k in range(len(nodes) - 1, -1, -1):
        for p in nodes[k][1]:
            dl[p] = min(dl[p], dl[k])
    return rel, dl


def peak(nodes, rel, dl, d, lo, hi):
    order = sorted(range(len(nodes)), key=lambda k: (dl[k], k))

    def fits(cap):
        load, at = {}, [0] * len(nodes)
        for k in order:
            c, preds = nodes[k]
            t = max([rel[k]] + [at[p] for p in preds])
            while c and load.get(t, 0) + c > cap:
                t += 1
            if t > dl[k] + d:
                return False
            at[k] = t
            load[t] = load.get(t, 0) + c
        return True

    while lo < hi:
        mid = (lo + hi) // 2
        if fits(mid):
            hi = mid
        else:
            lo = mid + 1
    return lo


def main():
    sizes = [int(s) for s in (sys.argv[1] if len(sys.argv) > 1 else "64,256,1024").split(",")]
    print("\t".join(["N", "forward", "inverse", "work", "flat", "forced at N-1", "d=0", "d=N/32", "d=N/16", "d=N/8", "d=N/4", "d=N/2", "d=N"]))
    for N in sizes:
        for fwd in ("DIT", "DIF"):
            for inv in ("DIT", "DIF"):
                nodes, out = frame(fwd, inv, N)
                rel, dl = windows(nodes, out, N)
                work = sum(c for c, _ in nodes)
                flat = work / N
                forced = sum(c for k, (c, _) in enumerate(nodes) if rel[k] == N - 1 and dl[k] == N - 1)
                row = [str(N), fwd, inv, str(work), f"{flat:.0f}", f"{forced} ({100 * forced / work:.1f} %)"]
                for d in (0, N // 32, N // 16, N // 8, N // 4, N // 2, N):
                    p = peak(nodes, rel, dl, d, BUTTERFLY, work)
                    row.append(f"{p / flat:.2f}")
                print("\t".join(row), flush=True)


if __name__ == "__main__":
    main()
