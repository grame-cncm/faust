#!/usr/bin/env python3
"""
The checks of -fftfir, a long FIR of constant coefficients computed by the construction of convolve
(LA-CONVOLUTION-PARTITIONNEE, "Un très long FIR").

The programs are FIRs written by fi.conv, compiled by faust -lang ocpp with -fftfir 1, run on
integer inputs of 24 bits over 2^23. Their coefficients are integers of 11 bits over 2^10, after d
zeros : the exact output, an integer over 2^33, is computed here exactly.

The judges of a FIR computed by the construction :
  replaced   the code holds the construction (a FaustConvolveM struct and an fFFTFir response) ;
  exact      the largest error against the exact output, relative to its largest value, in dB, below
             the threshold of the precision (-280 dB in double, -120 dB in float) ; the error of the
             direct form, the same program without -fftfir, is printed beside it, up to 1000
             coefficients (the C++ compiler takes minutes beyond) ;
  blocks     the same samples, bit for bit, with blocks of 64 and with blocks of the sizes 1, 7, 32,
             64, 512, 8192 ;
  cleared    the same samples, bit for bit, in a second run after instanceClear.

The longest FIR is 8192 coefficients : the normal form of fi.conv, a chain of M additions, costs
about M^2 (73 s at 8192 on a Mac M1, 306 s at 16384), with or without -fftfir.

The programs that keep the direct form : a FIR of at most 128 coefficients (the head alone), a sparse
FIR, a FIR whose output is converted to an integer, indexes a table or selects, and a FIR with a
coefficient that depends on the sample rate. Their judge, kept : the code under -fftfir 1 is the code
without it, but for the lines of the compilation options. Every program is compiled under
FAUST_OPT=FAUST_FFTFIR_NOMODEL, the threshold alone, but for the sparse FIR, which the model of the
partition refuses.

Judge 7, the two callers of the preparation : process = _ <: convolve("a", 1, M), fi.conv(h), its
element prepared with the response h ; the two outputs are the same bits, and the block prepared by
prepare and the block prepared by classInit are equal, byte for byte.

With -fircol, programs of several FIRs, one computed by the construction and another by columns. Their
judges : both, the code holds the two ; direct, the error against the program without either option,
below the threshold, with blocks of several sizes and after instanceClear.

Each planted fault (a mutation of the generated code of a FIR of 1000 coefficients or more) must make
one of the judges fail : the response not prepared, its last coefficient dropped, its first one.

  python3 fftfir-check.py [--faust build/bin/faust] [--cxx c++] [--options -double] [--plant]
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HARNESS = r"""
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#define private public
#define protected public
#include "generated.cpp"
#undef private
#undef protected
struct CUI : public UI {
    Convolve* zone = nullptr;
    size_t    bytes = 0;
    int       m = 0;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char*, FAUSTFLOAT*) override {}
    void addCheckButton(const char*, FAUSTFLOAT*) override {}
    void addVerticalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addHorizontalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addNumEntry(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
    void addConvolve(const char*, const char*, int, int length, size_t b, Convolve* z) override
    {
        zone = z; bytes = b; m = length;
    }
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
// the input of the script : the channel c starts at the sample 1000003 c
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
// argv : total, block (0 : the sizes 1, 7, 32, 64, 512, 8192), file, runs (2 : the output of a second
// run after instanceClear), and for judge 7 the file of the response (M doubles)
int main(int argc, char** argv) {
    const long total = atol(argv[1]); const int block = atoi(argv[2]); const int runs = atoi(argv[4]);
    mydsp* d = new mydsp();
    CUI ui; d->init(48000); d->buildUserInterface(&ui);
    void* data = nullptr;
#ifdef FFTFIR_DATA
    // judge 7 : the element prepared with the response of the FIR, and the two blocks compared
    {
        if (ui.zone == nullptr) { fprintf(stderr, "no convolve element\n"); return 1; }
        std::vector<double> h(ui.m);
        FILE* hf = fopen(argv[5], "rb");
        if (hf == nullptr || fread(h.data(), sizeof(double), ui.m, hf) != (size_t)ui.m) { fprintf(stderr, "no response\n"); return 1; }
        fclose(hf);
        if (posix_memalign(&data, 64, ui.bytes) != 0) { fprintf(stderr, "no memory\n"); return 1; }
        if (!d->prepare(ui.zone, h.data(), data)) { fprintf(stderr, "prepare refuses the zone\n"); return 1; }
        ui.zone->fData = data; ui.zone->fCount = 1; ui.zone->fCurrent = 0;
        const char* fir = mydsp::FFTFIR_DATA();
        if (memcmp(fir, data, ui.bytes) != 0) { fprintf(stderr, "the blocks of prepare and classInit differ\n"); return 2; }
    }
#endif
    const int NI = d->getNumInputs(), NO = d->getNumOutputs();
    std::vector<std::vector<FAUSTFLOAT>> in(NI, std::vector<FAUSTFLOAT>(total)), out(NO, std::vector<FAUSTFLOAT>(total));
    for (int c = 0; c < NI; c++) for (long n = 0; n < total; n++) in[c][n] = (FAUSTFLOAT)input_sample(n + 1000003L * c);
    std::vector<FAUSTFLOAT*> ip(NI), op(NO);
    static const int sz[6] = {1, 7, 32, 64, 512, 8192};
    for (int run = 0; run < runs; run++) {
        if (run > 0) d->instanceClear();
        long n = 0; int k = 0;
        while (n < total) {
            const int b = (int)std::min<long>(block ? block : sz[k++ % 6], total - n);
            for (int c = 0; c < NI; c++) ip[c] = &in[c][n];
            for (int c = 0; c < NO; c++) op[c] = &out[c][n];
            d->compute(b, ip.data(), op.data());
            n += b;
        }
    }
    FILE* f = fopen(argv[3], "wb");
    for (int c = 0; c < NO; c++) for (long i = 0; i < total; i++) { double v = (double)out[c][i]; fwrite(&v, sizeof v, 1, f); }
    fclose(f);
    delete d;
    free(data);
    return 0;
}
"""


def input_signal(total, offset=0):
    n = np.arange(offset, offset + total, dtype=np.uint64)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    return (s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000  # the input, times 2^23


def coefficients(M, r=0):
    k = np.arange(M, dtype=np.uint64)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (k * np.uint64(2246822519) + np.uint64(977) + np.uint64(r * 7919)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    c = (s & np.uint64(2047)).astype(np.int64) - 1024  # the coefficients, times 2^10
    c[c == 0] = 1  # every coefficient is non-zero : the first and the last fix d and M
    return c


def exact_convolution(xi, hi, total):
    """the convolution of two integer signals, exactly : the input in two halves of 12 bits, each
    product by a float FFT whose error stays below 1/4, rounded"""
    n = 1 << (total + len(hi)).bit_length()
    H = np.fft.rfft(hi.astype(np.float64), n)
    out = np.zeros(total, dtype=np.int64)
    hi12 = xi >> 12
    lo12 = xi - (hi12 << 12)
    for part, scale in ((hi12, 4096), (lo12, 1)):
        c = np.fft.irfft(np.fft.rfft(part.astype(np.float64), n) * H, n)[:total]
        r = np.rint(c)
        if np.max(np.abs(c - r)) > 0.25:
            raise SystemExit("the exact reference is not exact : an FFT error above 1/4")
        out += r.astype(np.int64) * scale
    return out


def literal(k):
    """the coefficient k / 2^10 as a Faust expression, exact in decimal"""
    v = repr(abs(int(k)) / 1024.0)
    return f"(0-{v})" if k < 0 else v


def fir_source(hi, d, wrap="{}"):
    coefs = ",".join(["0"] * d + [literal(k) for k in hi])
    return 'import("stdfaust.lib");\nprocess = ' + wrap.format(f"fi.conv(({coefs}))") + ";\n"


def db(err, ref):
    e = float(np.max(np.abs(err)))
    s = float(np.max(np.abs(ref)))
    return -np.inf if e == 0 else 20 * np.log10(e / s)


def bits(a, b):
    same = np.array_equal(a.view(np.uint64), b.view(np.uint64))
    return same, "bit for bit" if same else f"{int(np.sum(a.view(np.uint64) != b.view(np.uint64)))} samples differ"


def without_options(code):
    return "\n".join(line for line in code.splitlines() if "compile_options" not in line and "Compilation options" not in line and "Code generated with Faust" not in line)


class Work:
    def __init__(self, args, repo, work):
        self.args, self.repo, self.work = args, repo, work
        (work / "harness.cpp").write_text(HARNESS)

    def faust(self, name, source, options, nomodel=True):
        dsp = self.work / f"{name}.dsp"
        dsp.write_text(source)
        cmd = [str(self.args.faust), "-t", "900", "-lang", "ocpp"] + self.args.options.split() + options + [str(dsp)]
        env = {k: v for k, v in os.environ.items() if k != "FAUST_OPT"}
        env["FAUST_LIB_PATH"] = str(self.repo / "libraries")
        if "-fftfir" in options and nomodel:
            # the threshold alone decides : the construction is judged from M = H + 1 (nomodel=False :
            # the model of the partition decides too, as by default)
            env["FAUST_OPT"] = "FAUST_FFTFIR_NOMODEL"
        r = subprocess.run(cmd, capture_output=True, text=True, env=env)
        if r.returncode != 0:
            raise RuntimeError(f"faust fails : {r.stderr.strip()[:400]}")
        return r.stdout

    def build(self, name, code, defines=()):
        d = self.work / name
        d.mkdir(parents=True, exist_ok=True)
        (d / "generated.cpp").write_text(code)
        shutil.copy(self.work / "harness.cpp", d / "harness.cpp")
        exe = d / "run"
        ftype = "double" if "-double" in self.args.options else "float"
        cmd = [self.args.cxx, "-std=c++17"] + self.args.cxxflags.split() + [f"-DFAUSTFLOAT={ftype}", "-I", str(d),
               "-I", str(self.repo / "architecture"), str(d / "harness.cpp"), "-o", str(exe)] + [f"-D{x}" for x in defines]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"the C++ compiler fails : {r.stderr.strip()[:600]}")
        return exe

    def run(self, exe, total, block, runs=1, extra=()):
        out = exe.parent / "out.bin"
        r = subprocess.run([str(exe), str(total), str(block), str(out), str(runs)] + list(extra), capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"the run fails ({r.returncode}) : {r.stderr.strip()[:300]}")
        return np.fromfile(out, dtype=np.float64)


def judge_replaced(w, exe, total, threshold, ref, direct):
    out = []
    y = w.run(exe, total, 64)
    e = db(y - ref, ref)
    side = f"direct form {db(direct - ref, ref):.1f} dB" if direct is not None else "direct form not built"
    out.append(("exact", e <= threshold, f"{e:.1f} dB, {side}"))
    out.append(("blocks",) + bits(y, w.run(exe, total, 0)))
    out.append(("cleared",) + bits(y, w.run(exe, total, 64, runs=2)))
    return out


PLANTS = [
    # the response not prepared : silence
    ("response not prepared", r"\(([A-Za-z0-9_]+)::prepare\((fFFTFir\d+)Coefs\(\), (\d+), block\), true\)", r"(true)"),
    # the last coefficient of the table dropped
    ("last coefficient dropped", r", (-?[0-9.e+-]+)\};\n(\s*)return t;", r", 0};\n\2return t;"),
    # the first one
    ("first coefficient dropped", r"(static const double t\[\d+\] = \{\n\s*)(-?[0-9.e+-]+)", r"\g<1>0"),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O2 -ffp-contract=off")
    parser.add_argument("--options", default="-double", help="options of faust for this leg, '-double' or '' (float)")
    parser.add_argument("--plant", action="store_true", help="also check that each planted fault is caught")
    parser.add_argument("--keep", action="store_true", help="keep the working directory")
    args = parser.parse_args()
    args.faust = args.faust.resolve()
    v = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    cv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()
    print(f"# {args.faust}\n# {v[1] if len(v) > 1 else v}\n# {cv[0] if cv else args.cxx} ; {args.cxxflags}")
    print(f"# options : {args.options or '(float)'}")
    threshold = -280.0 if "-double" in args.options else -120.0
    work = Path(tempfile.mkdtemp(prefix="fftfir-check-"))
    w = Work(args, repo, work)
    failures, programs, plants_caught, plants_total = 0, 0, 0, 0
    fftfir = ["-fftfir", "1"]

    def report(name, verdicts):
        nonlocal failures, programs
        programs += 1
        ok = all(g for j, g, d in verdicts)
        failures += not ok
        print(f"{name:34s} {'PASS' if ok else 'FAIL'}  " + " ; ".join(f"{j} {'ok' if g else 'FAILS'} ({d})" for j, g, d in verdicts), flush=True)
        return ok

    try:
        # 1. the FIRs computed by the construction : M coefficients after d zeros
        for M, d in [(129, 0), (1000, 0), (1000, 1), (1000, 64), (1000, 1000), (4096, 0), (8192, 0), (8192, 7)]:
            name = f"fi.conv, M {M}, d {d}"
            hi = coefficients(M, M + d)
            total = max(4 * (M + d), 6 * 8192) + 1000
            xi = input_signal(total)
            ref = exact_convolution(xi, hi, total)
            ref = np.concatenate([np.zeros(d, dtype=np.int64), ref[:total - d]]).astype(np.float64) / 2.0**33
            try:
                src = fir_source(hi, d)
                code = w.faust(f"fir{M}-{d}", src, fftfir)
                # the direct form beside it, when the C++ compiler builds it in a short time (about two
                # minutes at 1000 coefficients under -O2)
                direct = (w.run(w.build("direct", w.faust(f"fir{M}-{d}-direct", src, [])), total, 64)
                          if M + d <= 1000 else None)
                replaced = "FaustConvolveM" in code and re.search(r"fFFTFir\d+Coefs", code) is not None
                verdicts = [("replaced", replaced, "the construction" if replaced else "the direct form")]
                exe = w.build("fftfir", code)
                verdicts += judge_replaced(w, exe, total, threshold, ref, direct)
            except RuntimeError as err:
                verdicts = [("run", False, str(err))]
            ok = report(name, verdicts)
            if args.plant and ok and M >= 1000:
                for pname, old, new in PLANTS:
                    plants_total += 1
                    mutated, count = re.subn(old, new, code, count=1)
                    if count != 1:
                        print(f"    plant '{pname}' : its text is not in the code, NOT PLANTED")
                        continue
                    try:
                        pv = judge_replaced(w, w.build("plant", mutated), total, threshold, ref, direct)
                    except RuntimeError as err:
                        pv = [("run", False, str(err))]
                    caught = [j for j, g, dd in pv if not g]
                    plants_caught += bool(caught)
                    print(f"    plant '{pname}' : " + (f"caught by {', '.join(caught)}" if caught else "NOT CAUGHT"), flush=True)

        # 2. the FIRs that keep the direct form
        h1000 = coefficients(1000, 5)
        kept = [
            ("head alone, M 128", fir_source(coefficients(128, 3), 0)),
            # refused by the model of the partition : the only program judged with it
            ("sparse, 2 of 47001", 'import("stdfaust.lib");\nprocess = _ <: 0.5*@(1000), 0.25*@(48000) :> _;\n'),
            ("converted to an integer", fir_source(h1000, 0, "{} : int : float")),
            ("a table index", fir_source(h1000, 0, "_ <: rdtable(1024, os.osc(100), int(abs({})) % 1024), _ : +")),
            ("a variable delay", fir_source(h1000, 0, "_ <: @(int(abs({}) * 10) % 100), _ : +")),
            ("a selector", fir_source(h1000, 0, "_ <: select2({} > 0, _, 0), _ : +")),
            ("a coefficient of ma.SR", 'import("stdfaust.lib");\nprocess = fi.conv((ma.SR / 48000' +
             "".join("," + literal(k) for k in h1000) + "));\n"),
        ]
        for name, src in kept:
            try:
                a = w.faust("kept", src, fftfir, nomodel=not name.startswith("sparse"))
                b = w.faust("kept", src, [])
                same = without_options(a) == without_options(b)
                verdicts = [("kept", same and "FaustConvolveM" not in a,
                             "the same code" if same else "the code differs")]
            except RuntimeError as err:
                verdicts = [("run", False, str(err))]
            report(name, verdicts)

        # 3. judge 7 : the two callers of the preparation
        for M in (1000, 4096, 8192):
            name = f"judge 7, convolve and FIR, M {M}"
            hi = coefficients(M, 11)
            total = max(4 * M, 6 * 8192) + 1000
            try:
                code = w.faust(f"j7-{M}", 'import("stdfaust.lib");\nprocess = _ <: convolve("a", 1, ' + str(M) + "), " +
                               f"fi.conv(({','.join(literal(k) for k in hi)}));\n", fftfir)
                names = re.findall(r"static const char\* (fFFTFir\d+Data)\(\)", code)
                if len(names) != 1:
                    raise RuntimeError(f"{len(names)} responses of the class, one expected")
                hfile = work / "h.bin"
                (hi.astype(np.float64) / 1024.0).tofile(hfile)
                exe = w.build("j7", code, [f"FFTFIR_DATA={names[0]}"])
                y = w.run(exe, total, 64, extra=[str(hfile)]).reshape(2, total)
                verdicts = [("blocks of prepare and classInit", True, "equal, byte for byte")]
                verdicts.append(("outputs",) + bits(y[0], y[1]))
            except RuntimeError as err:
                verdicts = [("judge 7", False, str(err))]
            report(name, verdicts)
        # 4. with -fircol, which computes by columns the longest of the FIRs left (80 coefficients or more)
        a300, b100, c100 = (f"fi.conv(({','.join(literal(k) for k in coefficients(M, r))}))" for M, r in ((300, 1), (100, 2), (100, 3)))
        together = [
            ("read by columns", f"{a300} : *(0.5) : {b100}"),
            ("reading columns", f"{b100} : *(0.5) : {a300}"),
            ("beside columns", f"_ <: {a300}, {b100}"),
            ("between two FIRs", f"{b100} : {a300} : *(0.25) : {c100}"),
            ("columns, then a pole", f"{a300} : {b100} : + ~ *(0.5)"),
        ]
        total = 30000
        for name, expr in together:
            src = 'import("stdfaust.lib");\nprocess = ' + expr + ";\n"
            try:
                direct = w.run(w.build("direct", w.faust("together-direct", src, ["-nofircol"])), total, 64)
                code = w.faust("together", src, ["-fftfir", "150"])
                both = re.search(r"fFFTFir\d+Coefs", code) is not None and "// the FIR of " in code
                verdicts = [("both", both, "the construction and the columns" if both else "one of them is missing")]
                exe = w.build("together", code)
                # a FIR computed by columns does not add its terms in the same order in a short block
                e = max(db(w.run(exe, total, block, runs=runs) - direct, direct) for block, runs in ((64, 1), (0, 1), (17, 1), (64, 2)))
                verdicts.append(("direct", e <= threshold, f"{e:.1f} dB from the direct form"))
            except RuntimeError as err:
                verdicts = [("run", False, str(err))]
            report(f"with -fircol, {name}", verdicts)
    finally:
        if args.keep:
            print(f"# kept : {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)
    print(f"# {programs} programs, {programs - failures} pass, {failures} fail" +
          (f" ; {plants_caught} of {plants_total} planted faults caught" if args.plant else ""))
    sys.exit(1 if failures or plants_caught != plants_total else 0)


if __name__ == "__main__":
    main()
