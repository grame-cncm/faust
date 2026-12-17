#!/usr/bin/env python3
"""The schedule by phase of the code of a frame : how much of the work of a frame has to run at
the last instant of the frame, and how much an added latency of d instants removes.

The code of a frame (the body of `if (iGuard0)` in the code of faust -lang ocpp for
interleaved(1, 1, C)) is a sequence of assignments. Each one has :
  - a release : the last sample of the frame it depends on (the sample j is fInFrame0[(j + 1) % N]),
    through the assignments it reads ;
  - a deadline : the first output that needs it (the result j, fFrame0[j], is the output at the
    instant N - 1 + j of the frame), through the assignments that read it.
An assignment can run at any instant between them, in the order of the sequence : the instants
are those of the frame (0 .. N - 1) and of the next one. The work released and due at the last
instant N - 1 is forced there : the end of the FFT, the processing of the bins, the start of the
inverse FFT. A latency of d more instants (interleaved(1, 1, C) : @(d), whose samples are the
same) moves every deadline d instants later.

For each d, the script gives the peak of a schedule : the smallest capacity per instant for
which a list schedule (the assignments by earliest deadline, each one at the first instant from
its release that its operands and the capacity allow) meets every deadline. It is an upper bound
of the best peak ; the forced work is a lower bound of it.
The cost of an assignment is its number of arithmetic operations, at least 1.
"""

import re
import sys

ASSIGN = re.compile(r"^\t\t\t\t((?:f|i)Temp\d+|fFrame0\[\d+\]) = (.*);\s*$")
TEMP = re.compile(r"\b(?:f|i)Temp\d+\b")


def analyse(code):
    N = int(re.search(r"double \tfInFrame0\[(\d+)\];", code).group(1))
    body = re.search(r"\t\t\tif \(iGuard0\) \{\n(.*?)\n\t\t\t\}\n", code, re.S).group(1).split("\n")
    st = [ASSIGN.match(l).groups() for l in body]
    cost = [1 + len(re.findall(r" [-+*/] |\?", e)) for _, e in st]
    defn, rel, reads = {}, [], []
    for k, (lhs, e) in enumerate(st):
        r = max([(int(i) - 1) % N for i in re.findall(r"fInFrame0\[(\d+)\]", e)] or [0])
        preds = [defn[t] for t in set(TEMP.findall(e)) if t in defn]
        for p in preds:
            r = max(r, rel[p])
        rel.append(r)
        reads.append(preds)
        if TEMP.fullmatch(lhs):
            defn[lhs] = k
    INF = 1 << 40
    dl = [INF] * len(st)
    for k in range(len(st) - 1, -1, -1):
        m = re.match(r"fFrame0\[(\d+)\]", st[k][0])
        if m:
            dl[k] = min(dl[k], N - 1 + int(m.group(1)))
        if dl[k] == INF:
            dl[k] = N - 1
        for p in reads[k]:
            dl[p] = min(dl[p], dl[k])
    return N, cost, rel, dl, reads


def fits(N, cost, rel, dl, reads, d, cap):
    """a list schedule : the assignments in the order of their deadlines (an order of their
    dependencies too : an operand is due no later than its reader, and comes first in the
    sequence), each one at the first instant from its release that its operands allow and its
    capacity holds"""
    load = {}
    at = [0] * len(cost)
    for k in sorted(range(len(cost)), key=lambda k: (dl[k], k)):
        c = cost[k]
        t = max([rel[k]] + [at[p] for p in reads[k]])
        while load.get(t, 0) + c > cap:
            t += 1
        if t > dl[k] + d:
            return False
        at[k] = t
        load[t] = load.get(t, 0) + c
    return True


def peak(N, cost, rel, dl, reads, d):
    lo, hi = max(cost), sum(cost)
    while lo < hi:
        mid = (lo + hi) // 2
        if fits(N, cost, rel, dl, reads, d, mid):
            hi = mid
        else:
            lo = mid + 1
    return lo


def main():
    print("\t".join(["program", "N", "work", "forced at N-1", "flat (work / N)", "peak d=0", "peak d=N/16", "peak d=N/8", "peak d=N/4"]))
    for path in sys.argv[1:]:
        N, cost, rel, dl, reads = analyse(open(path).read())
        total = sum(cost)
        forced = sum(c for c, r, e in zip(cost, rel, dl) if r == N - 1 and e == N - 1)
        row = [path, str(N), str(total), f"{forced} ({100 * forced / total:.1f} %)", f"{total / N:.1f}"]
        for d in (0, N // 16, N // 8, N // 4):
            p = peak(N, cost, rel, dl, reads, d)
            row.append(f"{p} ({p * N / total:.1f}x flat)")
        print("\t".join(row), flush=True)


if __name__ == "__main__":
    main()
