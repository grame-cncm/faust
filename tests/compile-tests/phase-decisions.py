#!/usr/bin/env python3
"""Regression test: an integer decision on a phase is exact.

A phase n/N, with n = ba.period(N) = t mod N, is in [0, 1[. Multiplied by an integer k and
converted to an integer, it selects one of k regions : int(k * n / N) changes value exactly
where k * n is a multiple of N, a point where the exact quotient is an integer. An evaluation
that rounds below it there (n * fl(1/N), then times k) truncates to the region before, one
sample too long ; the voice selector of pm.SFFormantModelBP, int(5*ba.period(5*P)/(5*P)),
switched voices one sample late at 48 kHz.

For every sample of a whole period, the output must equal the exact integer quotient
floor(k * (t mod N) / N), computed in 64-bit integers by the runner : with a literal period
N, and with the period of the formant model, k * P with P = int(SR/10), at several sampling
rates. Single precision keeps N below 2^24, where t mod N is exact in a float.

The literal periods 49 and 98 are a known defect, printed and not counted : the normal form
writes the division by the literal N as a product by fl(1/N), a real constant, and the
integer quotient is no longer visible (int(fl(1/49) * float(7 * 7)) is 0 in double).
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

# literal periods : rates, their tenths, small and prime periods, 2^16 + 1, and periods x for
# which x * fl(1/x) is not 1 (49 and 98 in double), known defects (KNOWN_N)
LITERAL_K = [2, 3, 5, 7, 10, 12, 16]
LITERAL_N = [3, 7, 49, 98, 100, 641, 1000, 4410, 9600, 24000, 44100, 48000, 65537, 96000]
KNOWN_N = [49, 98]
# the period of the formant model : k * int(SR/10), at these rates (490 : P = 49)
RATE_K = [1, 2, 3, 4, 5, 8, 10]
RATES = [490, 980, 8000, 22050, 44100, 48000, 88200, 96000, 176400, 192000]


def dsp_source():
    outs = [f"int({k}*ba.period({n})/{n})" for k in LITERAL_K for n in LITERAL_N]
    outs += [f"int({k}*ba.period({k}*P)/({k}*P))" for k in RATE_K]
    return 'import("stdfaust.lib");\nP = int(ma.SR/10);\nprocess = ' + ",\n    ".join(outs) + ";\n"


def runner_source():
    lit = ",".join(f"{{{k},{n},{int(n in KNOWN_N)}}}" for k in LITERAL_K for n in LITERAL_N)
    rk = ",".join(str(k) for k in RATE_K)
    rates = ",".join(str(r) for r in RATES)
    return f"""
#include <cstdio>
#include <algorithm>
#include <cstdint>
#include <vector>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include "generated.cpp"

struct Case {{ int64_t k, n; int known; }};
static const Case kLiteral[] = {{{lit}}};
static const int64_t kRateK[] = {{{rk}}};
static const int kRates[] = {{{rates}}};

int main()
{{
    const int nl = sizeof(kLiteral) / sizeof(Case), nr = sizeof(kRateK) / sizeof(int64_t);
    int bad = 0, known = 0;
    for (int rate : kRates) {{
        mydsp dsp;
        dsp.init(rate);
        const int outs = dsp.getNumOutputs();
        if (outs != nl + nr) {{ std::printf("    %d outputs, expected %d\\n", outs, nl + nr); return 1; }}
        const int64_t P = rate / 10;
        int64_t len = 0;
        for (int i = 0; i < nl; i++) len = std::max(len, kLiteral[i].n);
        for (int i = 0; i < nr; i++) len = std::max(len, kRateK[i] * P);
        const int B = 4096;
        std::vector<std::vector<FAUSTFLOAT>> buf(outs, std::vector<FAUSTFLOAT>(B));
        std::vector<FAUSTFLOAT*> ptr(outs);
        for (int o = 0; o < outs; o++) ptr[o] = buf[o].data();
        std::vector<int> miss(outs, 0), first(outs, -1);
        for (int64_t t0 = 0; t0 < len + 1; t0 += B) {{
            dsp.compute(B, nullptr, ptr.data());
            for (int i = 0; i < B; i++) {{
                const int64_t t = t0 + i;
                for (int o = 0; o < outs; o++) {{
                    int64_t k, n;
                    if (o < nl) {{ k = kLiteral[o].k; n = kLiteral[o].n; }} else {{ k = kRateK[o - nl]; n = k * P; }}
                    if (t >= n) continue;  // one whole period of each output
                    const int64_t exact = k * (t % n) / n;
                    if (int64_t(buf[o][i]) != exact) {{
                        if (miss[o]++ == 0) first[o] = int(t);
                    }}
                }}
            }}
        }}
        for (int o = 0; o < outs; o++) {{
            if (!miss[o]) continue;
            const bool isKnown = o < nl && kLiteral[o].known;
            if (isKnown) known++; else bad++;
            if (o < nl) std::printf("    SR %d : int(%lld*period(%lld)/%lld) wrong at %d samples, first t = %d%s\\n", rate,
                                    (long long)kLiteral[o].k, (long long)kLiteral[o].n, (long long)kLiteral[o].n, miss[o], first[o],
                                    isKnown ? " (known)" : "");
            else std::printf("    SR %d : int(%lld*period(%lld*P)/(%lld*P)), P = %lld, wrong at %d samples, first t = %d\\n", rate,
                             (long long)kRateK[o - nl], (long long)kRateK[o - nl], (long long)kRateK[o - nl], (long long)P,
                             miss[o], first[o]);
        }}
    }}
    std::printf("%d wrong outputs, %d known\\n", bad, known);
    return bad ? 1 : 0;
}}
"""


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--langs", nargs="+", default=["cpp", "ocpp"])
    args = parser.parse_args()

    failures = 0
    for lang in args.langs:
        for precision in ["single", "double"]:
            with tempfile.TemporaryDirectory(prefix="faust-phase-decisions-") as temp:
                work = Path(temp)
                (work / "phase.dsp").write_text(dsp_source())
                r = subprocess.run([str(args.faust), "-lang", lang, "-" + precision, "phase.dsp",
                                    "-o", "generated.cpp"], cwd=work, capture_output=True, text=True, timeout=300)
                if r.returncode != 0:
                    print(f"FAIL [{lang} {precision}]: faust failed: {r.stderr.strip()}")
                    failures += 1
                    continue
                (work / "runner.cpp").write_text(runner_source())
                define = ["-DFAUSTFLOAT=double"] if precision == "double" else []
                r = subprocess.run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", *define,
                                    "-I", str(repo / "architecture"), "runner.cpp", "-o", "runner"],
                                   cwd=work, capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL [{lang} {precision}]: C++ compilation failed:\n{r.stderr.strip()[:2000]}")
                    failures += 1
                    continue
                r = subprocess.run([str(work / "runner")], cwd=work, capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL [{lang} {precision}]:\n{r.stdout.rstrip()}")
                    failures += 1
                    continue
                known = r.stdout.strip().splitlines()[-1] if r.stdout.strip() else ""
                print(f"ok   [{lang} {precision}] {known}")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
