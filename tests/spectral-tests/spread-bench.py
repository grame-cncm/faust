#!/usr/bin/env python3
"""Measure the distribution of a frame over the instants of the next frame (spread-prototype.py)
against the code of faust that computes the whole frame at its last instant.

For each Faust program given (a .dsp with interleaved(1, 1, C)), it compiles the code of faust,
rewrites it by spread-prototype.py, and :
  - checks that the spread code gives the samples of the faust code delayed by N, bit for bit
    (the same assignments, run at other instants), over 8 N + 13 samples in blocks of 7 ;
  - measures both : the mean cost per sample, and the cost of the worst block. The worst block
    is the largest, over the blocks, of the smallest time of the block over the runs : a block
    that an interruption of the system slows in one run is measured by the other runs.

The C++ code is compiled under the execution contract of the measures : no -ffast-math,
-ffp-contract=fast, -fno-math-errno, denormals flushed to zero (ftz.h).
"""

import argparse
import math
import os
import platform
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import importlib.util

spec = importlib.util.spec_from_file_location("spread_prototype", HERE / "spread-prototype.py")
spread_prototype = importlib.util.module_from_spec(spec)
spec.loader.exec_module(spread_prototype)

MAIN = r"""
#define FAUSTFLOAT double
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#ifdef __APPLE__
#include <mach/mach_time.h>
static double now_ns() {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) mach_timebase_info(&tb);
    return (double)mach_absolute_time() * tb.numer / tb.denom;
}
#else
static double now_ns() {
    return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
#endif
#include "CODE"
struct RUI : public UI {
    std::map<std::string, FAUSTFLOAT*> z;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addCheckButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addVerticalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addNumEntry(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
int main(int argc, char** argv) {
    long total = atol(argv[1]); int block = atoi(argv[2]); int repeat = atoi(argv[3]); int dump = atoi(argv[4]);
    double t = atof(argv[5]);
    std::vector<double> in(total), out(total);
    for (long n = 0; n < total; n++) in[n] = input_sample(n);
    long nb = total / block;
    std::vector<double> best(nb, 1e300);
    double mean = 1e300;
    for (int r = 0; r < (dump ? 1 : repeat); r++) {
        mydsp* d = new mydsp(); RUI ui; d->init(48000); d->buildUserInterface(&ui);
        if (ui.z.count("g")) *ui.z["g"] = 0.375;
        if (ui.z.count("t")) *ui.z["t"] = t;
        double t0 = now_ns();
        for (long b = 0; b < nb; b++) {
            double* ip[1] = {&in[b * block]}; double* op[1] = {&out[b * block]};
            double a = now_ns();
            d->compute(block, ip, op);
            best[b] = std::min(best[b], now_ns() - a);
        }
        mean = std::min(mean, (now_ns() - t0) / (nb * block));
        delete d;
    }
    if (dump) { for (long n = 0; n < nb * block; n++) printf("%a\n", out[n]); return 0; }
    double worst = *std::max_element(best.begin(), best.end());
    std::vector<double> s(best); std::sort(s.begin(), s.end());
    double sum = 0; for (long n = 0; n < total; n++) sum += out[n];
    printf("%.3f %.3f %.3f %.6g\n", mean, worst / 1000.0, s[nb / 2] / 1000.0, sum);
    return 0;
}
"""


def sh(cmd, cwd, timeout=None, env=None):
    t0 = time.monotonic()
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return None, time.monotonic() - t0
    return r, time.monotonic() - t0


def main():
    repo = HERE.parents[1]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dsp", nargs="+", type=Path, help="programs interleaved(1, 1, C) ; N is read from 'N = <n>;'")
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    parser.add_argument("--samples", type=int, default=1 << 20)
    parser.add_argument("--block", type=int, default=64)
    parser.add_argument("--repeat", type=int, default=7)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    faust = args.faust.resolve()
    version = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout
    commit = [l for l in version.splitlines() if l.startswith("Source commit")]
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"# faust : {faust} ({commit[0] if commit else '?'}) ; -lang ocpp -double -t 0")
    print(f"# C++ : {cxxv} ; {args.cxx} {args.cxxflags} -include ftz.h ; machine : {platform.machine()} {platform.platform()}")
    print(f"# runs : {args.samples} samples in blocks of {args.block}, {args.repeat} runs")
    print("\t".join(["program", "N", "faust s", "carried", "burst ns/sample", "burst worst us", "burst median us",
                     "spread ns/sample", "spread worst us", "spread median us", "check"]), flush=True)
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h"), "-I", str(repo / "architecture")]
    for dsp in args.dsp:
        dsp = dsp.resolve()
        N = int(re.search(r"^N = (\d+);", dsp.read_text(), re.M).group(1))
        cwd = args.work / dsp.stem
        cwd.mkdir(parents=True, exist_ok=True)
        row = [dsp.stem, str(N)]
        r, dt = sh([str(faust), "-t", "0", "-lang", "ocpp", "-double", str(dsp), "-o", "burst.cpp"], cwd, 7200, env)
        if r is None or r.returncode != 0:
            print("\t".join(row + [f"{dt:.1f}", "faust failed"]), flush=True)
            continue
        row.append(f"{dt:.1f}")
        code, carried, _ = spread_prototype.spread((cwd / "burst.cpp").read_text())
        (cwd / "spread.cpp").write_text(code)
        row.append(str(carried))
        thr = math.floor(N / 3 * 8) / 8
        res, dumps = {}, {}
        for tag in ("burst", "spread"):
            (cwd / f"main-{tag}.cpp").write_text(MAIN.replace("CODE", f"{tag}.cpp"))
            b, _ = sh([args.cxx, *flags, f"main-{tag}.cpp", "-o", tag], cwd, 7200)
            if b is None or b.returncode != 0:
                res[tag] = None
                continue
            d, _ = sh([f"./{tag}", str(8 * N + 13), "7", "1", "1", repr(thr)], cwd, 600)
            dumps[tag] = d.stdout.split() if d and d.returncode == 0 else None
            m, _ = sh([f"./{tag}", str(args.samples), str(args.block), str(args.repeat), "0", repr(thr)], cwd, 7200)
            res[tag] = m.stdout.split()[:3] if m and m.returncode == 0 else None
        for tag in ("burst", "spread"):
            row += res[tag] if res.get(tag) else ["?", "?", "?"]
        check = "?"
        if dumps.get("burst") and dumps.get("spread"):
            a, s = dumps["burst"], dumps["spread"]
            same = all(s[t] == a[t - N] for t in range(N, len(s)))
            zero = all(float.fromhex(v) == 0.0 for v in s[:N])
            check = "delayed by N, bit for bit" if same and zero else "DIFFERENT"
        row.append(check)
        print("\t".join(row), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
