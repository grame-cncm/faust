#!/usr/bin/env python3
"""
The checks of convolve("label", N, M) in -lang ocpp, or in -lang cpp, by the FIR (LA-CONVOLUTION-PARTITIONNEE).

For each length M and number of channels N, the program process = convolve("e0", N, M) is compiled
and run on integer inputs of 24 bits over 2^23, with K responses of integer coefficients of 11 bits
over 2^10 : the exact output is an integer over 2^33, computed here exactly. The number of the
response changes every SW instants, written before each block of the host ; the response of a
sample is the number of the period of L_max that holds it (the frozen numbers).

The judges, per program :
  exact      the largest error against the exact output, relative to its largest value, in dB, below
             the threshold of the precision (-280 dB in double, -120 dB in float) ;
  schedule   the same samples, bit for bit, as the run where every unit of a frame runs at the end of
             its block (FAUST_CONV_ONE_BLOCK), without switching ;
  blocks     the same samples, bit for bit, with blocks of 64 and with blocks of the sizes 1, 7, 32,
             64, 512, 8192, without switching ;
  cleared    the same samples, bit for bit, in a second run after instanceClear ;
  compiler   with --reference-faust, the same samples, bit for bit, as the code of the reference
             compiler, with one response and switching ;
  bounds     a number K + 4 gives the samples of K - 1, a number -3 those of 0 ;
  silence    without data (fCount = 0), every sample is +0 ;
  run        prepare recognizes each zone, and returns false without writing for a foreign zone ;
  poly, polyvoices, par, glue
             through mydsp_poly (4 voices, all computed, with grouped or individual voice UIs), a
             dsp_parallelizer and the C glue : one zone per element, the voices of a polyphony sharing
             theirs, prepared once ; the output of the voices is the sum of 4 instances in the order of
             the mix, and two instances side by side give the output of one, bit for bit (for M up to
             4096 and the programs of several elements).

The programs are one element per length and number of channels, and two programs of two elements
of different lengths. The instance is a clone, seen through a decorator_dsp.

Each planted fault (a mutation of the generated code) must make one of the judges fail : that the
judges can fail is checked before they are trusted.

Planted faults of the architecture (--plant-architecture), on a copy of it, must make one of the
compositions judges fail.

  python3 convolve-check.py [--faust build/bin/faust] [--lang ocpp] [--cxx c++] [--options -double] [--plant]
                            [--plant-architecture] [--architecture <dir>]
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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
struct Element {
    Convolve* zone;
    int       n, m;
    size_t    bytes;
};
struct CUI : public UI {
    std::vector<Element> elements;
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
    void addConvolve(const char*, const char*, int channels, int length, size_t b, Convolve* z) override
    {
        elements.push_back(Element{z, channels, length, b});
    }
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
// the generators of the script : the input g starts at the sample 1000003 g ; the channel g of
// the response q has the coefficients of the seed 16 q + g (g counts the channels of all elements)
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
static double coefficient(long k, int r) {
    unsigned long s = (unsigned long)k * 2246822519UL + 977UL + (unsigned long)r * 7919UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    return (double)((long)(s & 2047UL) - 1024L) / 1024.0;
}
// argv : total, block (0 : the sizes 1, 7, 32, 64, 512, 8192), sw (0 : the response 0), K, count,
// file, force (the number written before every block, "-" : the number of sw), runs (2 : the
// output of a second run after instanceClear)
int main(int argc, char** argv) {
    const long total = atol(argv[1]); const int block = atoi(argv[2]); const long sw = atol(argv[3]);
    const int K = atoi(argv[4]); const int count = atoi(argv[5]);
    const bool forced = strcmp(argv[7], "-") != 0; const int force = forced ? atoi(argv[7]) : 0;
    const int runs = atoi(argv[8]);
    // the instance is a clone, seen through a decorator : prepare and addConvolve pass through
    mydsp* proto = new mydsp();
    dsp* d = new decorator_dsp(proto->clone());
    delete proto;
    CUI ui; d->init(48000); d->buildUserInterface(&ui);
    int N = 0;
    for (const Element& e : ui.elements) N += e.n;
    if (ui.elements.empty() || N != d->getNumInputs() || N != d->getNumOutputs()) { fprintf(stderr, "the convolve elements do not match the channels\n"); return 1; }
    std::vector<void*> data(ui.elements.size(), nullptr);
    int g0 = 0;
    for (size_t z = 0; z < ui.elements.size(); z++) {
        const Element& e = ui.elements[z];
        if (posix_memalign(&data[z], 64, e.bytes * K) != 0) { fprintf(stderr, "no memory\n"); return 1; }
        std::vector<double> h((size_t)e.n * e.m);
        for (int q = 0; q < K; q++) {
            for (int c = 0; c < e.n; c++) for (long k = 0; k < e.m; k++) h[(size_t)c * e.m + k] = coefficient(k, 16 * q + g0 + c);
            if (!d->prepare(e.zone, h.data(), (char*)data[z] + e.bytes * q)) { fprintf(stderr, "prepare refuses a zone\n"); return 1; }
        }
        Convolve other = {0, 0, nullptr};
        std::vector<char> probe(e.bytes, 0);
        if (d->prepare(&other, h.data(), probe.data())) { fprintf(stderr, "prepare accepts a foreign zone\n"); return 1; }
        for (char ch : probe) if (ch != 0) { fprintf(stderr, "prepare writes for a foreign zone\n"); return 1; }
        e.zone->fData = data[z]; e.zone->fCount = count;
        g0 += e.n;
    }
    std::vector<std::vector<FAUSTFLOAT>> in(N, std::vector<FAUSTFLOAT>(total)), out(N, std::vector<FAUSTFLOAT>(total));
    for (int c = 0; c < N; c++) for (long n = 0; n < total; n++) in[c][n] = (FAUSTFLOAT)input_sample(n + 1000003L * c);
    std::vector<FAUSTFLOAT*> ip(N), op(N);
    static const int sz[6] = {1, 7, 32, 64, 512, 8192};
    for (int run = 0; run < runs; run++) {
        if (run > 0) d->instanceClear();
        long n = 0; int k = 0;
        while (n < total) {
            const int b = (int)std::min<long>(block ? block : sz[k++ % 6], total - n);
            for (const Element& e : ui.elements) e.zone->fCurrent = forced ? force : sw ? (int)((n / sw) % K) : 0;
            for (int c = 0; c < N; c++) { ip[c] = &in[c][n]; op[c] = &out[c][n]; }
            d->compute(b, ip.data(), op.data());
            n += b;
        }
    }
    FILE* f = fopen(argv[6], "wb");
    for (int c = 0; c < N; c++) for (long i = 0; i < total; i++) { double v = (double)out[c][i]; fwrite(&v, sizeof v, 1, f); }
    fclose(f);
    delete d;
    for (void* p : data) free(p);
    return 0;
}
"""

COMPOSE = r"""
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "faust/gui/CGlue.h"
#include "generated.cpp"
#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/dsp-combiner.h"
std::list<GUI*> GUI::fGuiList;
ztimedmap GUI::gTimedZoneMap;
struct Element {
    Convolve* zone;
    int       n, m;
    size_t    bytes;
};
struct CUI : public GenericUI {
    std::vector<Element> elements;
    void addConvolve(const char*, const char*, int channels, int length, size_t b, Convolve* z) override
    {
        elements.push_back(Element{z, channels, length, b});
    }
};
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
static double coefficient(long k, int r) {
    unsigned long s = (unsigned long)k * 2246822519UL + 977UL + (unsigned long)r * 7919UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    return (double)((long)(s & 2047UL) - 1024L) / 1024.0;
}
// argv : total, K, force, file, mode : poly (4 voices, all computed, grouped controls), polyvoices (the
// same, with the UI of each voice), par (two instances side by side), glue (the C glue only)
int main(int argc, char** argv) {
    const long total = atol(argv[1]); const int K = atoi(argv[2]); const int force = atoi(argv[3]);
    const std::string mode = argv[5];
    // the element count of one instance
    CUI one; { mydsp m; m.buildUserInterface(&one); }
    if (mode == "glue") {
        // a C glue made from a C++ UI reaches its addConvolve
        CUI ui; UIGlue glue; buildUIGlue(&glue, &ui, sizeof(FAUSTFLOAT) == 8);
        Convolve z = {0, 0, nullptr};
        glue.addConvolve(glue.uiInterface, "x", "u", 2, 3, 128, &z);
        if (ui.elements.size() != 1 || ui.elements[0].zone != &z || ui.elements[0].n != 2 || ui.elements[0].m != 3 || ui.elements[0].bytes != 128) {
            fprintf(stderr, "the C glue does not reach addConvolve\n"); return 1;
        }
        FILE* f = fopen(argv[4], "wb"); fclose(f);
        return 0;
    }
    dsp* d = nullptr; int copies = 1;
    if (mode == "poly" || mode == "polyvoices") {
        d = new mydsp_poly(new mydsp(), 4, false, mode == "poly");
    } else if (mode == "par") {
        d = new dsp_parallelizer(new mydsp(), new mydsp()); copies = 2;
    } else { fprintf(stderr, "unknown mode\n"); return 1; }
    CUI ui; d->init(48000); d->buildUserInterface(&ui);
    // one zone per element and per copy : the voices of a polyphony share theirs
    if (ui.elements.size() != one.elements.size() * copies) {
        fprintf(stderr, "%d convolve zones published, %d expected\n", int(ui.elements.size()), int(one.elements.size() * copies)); return 1;
    }
    const int N = d->getNumInputs();
    std::vector<void*> data(ui.elements.size(), nullptr);
    for (size_t z = 0; z < ui.elements.size(); z++) {
        const Element& e = ui.elements[z];
        // the seeds of one instance : a second copy repeats them
        int g0 = 0;
        for (size_t w = 0; w < z % one.elements.size(); w++) g0 += one.elements[w].n;
        if (posix_memalign(&data[z], 64, e.bytes * K) != 0) { fprintf(stderr, "no memory\n"); return 1; }
        std::vector<double> h((size_t)e.n * e.m);
        for (int q = 0; q < K; q++) {
            for (int c = 0; c < e.n; c++) for (long k = 0; k < e.m; k++) h[(size_t)c * e.m + k] = coefficient(k, 16 * q + g0 + c);
            if (!d->prepare(e.zone, h.data(), (char*)data[z] + e.bytes * q)) { fprintf(stderr, "prepare refuses a zone\n"); return 1; }
        }
        Convolve other = {0, 0, nullptr};
        std::vector<char> probe(e.bytes, 0);
        if (d->prepare(&other, h.data(), probe.data())) { fprintf(stderr, "prepare accepts a foreign zone\n"); return 1; }
        for (char ch : probe) if (ch != 0) { fprintf(stderr, "prepare writes for a foreign zone\n"); return 1; }
        e.zone->fData = data[z]; e.zone->fCount = K; e.zone->fCurrent = force;
    }
    // the inputs of one instance, repeated for a second copy
    const int N1 = N / copies;
    std::vector<std::vector<FAUSTFLOAT>> in(N, std::vector<FAUSTFLOAT>(total)), out(d->getNumOutputs(), std::vector<FAUSTFLOAT>(total));
    for (int c = 0; c < N; c++) for (long n = 0; n < total; n++) in[c][n] = (FAUSTFLOAT)input_sample(n + 1000003L * (c % N1));
    std::vector<FAUSTFLOAT*> ip(N), op(d->getNumOutputs());
    for (long n = 0; n < total; n += 64) {
        const int b = (int)std::min<long>(64, total - n);
        for (int c = 0; c < N; c++) ip[c] = &in[c][n];
        for (int c = 0; c < d->getNumOutputs(); c++) op[c] = &out[c][n];
        d->compute(b, ip.data(), op.data());
    }
    FILE* f = fopen(argv[4], "wb");
    for (int c = 0; c < d->getNumOutputs(); c++) for (long i = 0; i < total; i++) { double v = (double)out[c][i]; fwrite(&v, sizeof v, 1, f); }
    fclose(f);
    delete d;
    for (void* p : data) free(p);
    return 0;
}
"""

# The planted faults : (name, the text of the generated code, its mutation, needs switching)
PLANTS = {"ocpp": [
    ("drop a part", "hr[p] = p <= M ? R[p] / T(2 * L) : T(0);", "hr[p] = (p <= M && m != P - 1) ? R[p] / T(2 * L) : T(0);", False),
    ("number of the frame before", "const int rn = nums[(g * L / LMAX) % NR];",
     "const int rn = nums[((g > 0 ? g - 1 : 0) * L / LMAX) % NR];", True),
    ("head with the number of the instant", "const T* h = headOf(base, dbytes, nb, nums[(s / LMAX) % NR]);",
     "const T* h = headOf(base, dbytes, nb, nums[(t / LMAX) % NR]);", True),
    ("head of the past grains dropped", "\t\t\theadNext(t, base, dbytes, nb);", "\t\t\tfor (int i = 0; i < GR; i++) { ys[i] = 0; }", False),
    ("last slot of a frame skipped", "if (rg < 0 || rg >= span) continue;", "if (rg < 0 || rg >= span - GR) continue;", False),
    ("number bounded one below", "Count - 1 : ", "Count - 2 : ", False),
    ("clock not cleared", "\t\tnow = 0;", "\t\t(void)0;", False),
    ("foreign zone accepted", "\treturn false;\n", "\treturn true;\n", False),
], "cpp": [  # (regular expressions : the code of the FIR has numbered names)
    ("drop a part", r"int iSize0 = \(\(\(iFirst0 \+ 64\) < \d+\) \? 64 :", "int iSize0 = ((n13 == 3) ? 0 : (((iFirst0 + 64) < 1000) ? 64 :"
     " 0)) + (((iFirst0 + 64) < 1000) ? 0 :", False),
    ("number of the period of the present", r"\(iAgo0 > 0\) \? \(iAgo0 \+ 63\) / 64 : 0", "0", True),
    ("head with the number of the present", r"iConvPeriod0 - n\d+ \+ 5", "iConvPeriod0 + 5", True),
    ("head of the past grains dropped", r"\+ iConvHead0 \+ 128 \+ 1;", "+ iConvHead0 + 127;", False),
    ("last slot of a frame skipped", r"int iOldest0 = \((\d+) - iConvAt1\) / 64", r"int iOldest0 = (\1 - 16 - iConvAt1) / 64", False),
    ("number bounded one below", r"iConvCount0 - 1 : iConvCur0", "iConvCount0 - 2 : iConvCur0", False),
    ("clock not cleared", r"\t\tiNowConv0 = 0;\n\t\t", "\n\t\t", False),
    ("foreign zone accepted", r"\treturn false;\n", "\treturn true;\n", False),
]}


# The planted faults of the architecture : (name, file, text, mutation) ; $T is the FAUSTFLOAT of the leg
ARCH_PLANTS = [
    ("voices not updated", "faust/dsp/poly-dsp.h", "            updateConvolveZones();\n", ""),
    ("voice zone published", "faust/dsp/poly-dsp.h", "                        zone = it->second;\n", ""),
    ("voice UIs not filtered", "faust/dsp/poly-dsp.h", "fVoiceTable[i]->buildUserInterface(&voice_ui);",
     "fVoiceTable[i]->buildUserInterface(ui_interface);"),
    ("combiner forwards to one", "faust/dsp/dsp-combiner.h",
     "return fDSP1->prepare(zone, coefficients, data) || fDSP2->prepare(zone, coefficients, data);",
     "return fDSP1->prepare(zone, coefficients, data);"),
    ("glue slot misplaced", "faust/gui/CGlue.h", "        virtual int sizeOfFAUSTFLOAT() { return sizeof($T); }\n", ""),
]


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
    return (s & np.uint64(2047)).astype(np.int64) - 1024  # the coefficients, times 2^10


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


def block_starts(total, block):
    if block:
        return list(range(0, total, block))
    sz, n, k, out = (1, 7, 32, 64, 512, 8192), 0, 0, []
    while n < total:
        out.append(n)
        n += sz[k % 6]
        k += 1
    return out


def exact_output(elements, lmax, K, sw, total, block):
    """per channel g of the elements (N, M), y[n] = sum_k h^(rbar(n - k))_k x[n - k] exactly, over 2^33 :
    r(t) the number written before the block of t, rbar(t) = r(L_max floor(t / L_max)), L_max that of
    the length of the element"""
    starts = block_starts(total, block) + [total]
    r = np.zeros(total, dtype=np.int64)
    if sw:
        for a, b in zip(starts[:-1], starts[1:]):
            r[a:b] = (a // sw) % K
    ys, g = [], 0
    for N, M in elements:
        rbar = r[(np.arange(total) // lmax[M]) * lmax[M]]
        for c in range(N):
            xi = input_signal(total, 1000003 * g)
            out = np.zeros(total, dtype=np.int64)
            for q in range(K):
                if np.any(rbar == q):
                    out += exact_convolution(np.where(rbar == q, xi, 0), coefficients(M, 16 * q + g), total)
            ys.append(out.astype(np.float64) / 2.0**33)
            g += 1
    return np.array(ys)


class Program:
    """a program of convolve elements (N, M), compiled once, its code built per variant"""

    def __init__(self, args, repo, work, elements):
        self.args, self.repo, self.elements = args, repo, elements
        self.N = sum(n for n, m in elements)
        self.dir = work / "-".join(f"N{n}M{m}" for n, m in elements)
        self.dir.mkdir(parents=True)
        text = ", ".join(f'convolve("e{i}", {n}, {m})' for i, (n, m) in enumerate(elements))
        (self.dir / "t.dsp").write_text(f"process = {text};\n")
        (self.dir / "main.cpp").write_text(HARNESS)
        (self.dir / "compose.cpp").write_text(COMPOSE)
        self.code = {}
        variants = [("sched", "", args.faust, args.lang), ("one", "FAUST_CONV_ONE_BLOCK", args.faust, args.lang)]
        if args.reference_faust:
            variants.append(("ref", "", args.reference_faust, args.lang))
        # the partition, the same for every backend, is read in the code of -lang ocpp
        variants.append(("ocpp", "", args.faust, "ocpp"))
        for variant, opt, compiler, lang in variants:
            r = subprocess.run([str(compiler), "-lang", lang, *args.options.split(), "t.dsp", "-o", f"{variant}.cpp"],
                               cwd=self.dir, capture_output=True, text=True, timeout=300,
                               env=dict(os.environ, FAUST_OPT=opt))
            if r.returncode != 0:
                raise RuntimeError(f"faust fails : {r.stderr.strip()[:400]}")
            self.code[variant] = (self.dir / f"{variant}.cpp").read_text()
        self.lmax = {int(m): int(l) for m, l in
                     re.findall(r"struct FaustConvolveM(\d+) \{.*?LMAX = (\d+)", self.code["ocpp"], re.S)}
        if sorted(self.lmax) != sorted(set(m for n, m in elements)):
            raise RuntimeError(f"the structs of the lengths are not found : {self.lmax}")

    def name(self):
        return " + ".join(f"N {n} M {m}" for n, m in self.elements)

    def build(self, name, text, main="main.cpp"):
        (self.dir / "generated.cpp").write_text(text)
        precision = "-DFAUSTFLOAT=double" if "-double" in self.args.options else "-DFAUSTFLOAT=float"
        b = subprocess.run([self.args.cxx, "-std=c++17", *self.args.cxxflags.split(), precision, "-I",
                            str(self.args.architecture), main, "-o", name],
                           cwd=self.dir, capture_output=True, text=True, timeout=600)
        if b.returncode != 0:
            raise RuntimeError(f"the code does not build : {b.stderr.strip()[:600]}")
        return name

    def run(self, exe, total, block, sw, K, count, force="-", runs=1):
        f = self.dir / f"{exe}-{block}-{sw}-{count}-{force}-{runs}.bin"
        r = subprocess.run([f"./{exe}", str(total), str(block), str(sw), str(K), str(count), str(f), str(force), str(runs)],
                           cwd=self.dir, capture_output=True, text=True, timeout=600)
        if r.returncode != 0 or r.stderr.strip():
            raise RuntimeError(f"the run fails ({r.returncode}) : {r.stderr.strip()[:300]}")
        return np.fromfile(f, dtype=np.float64).reshape(self.N, total)


    def compose(self, exe, total, K, force, mode):
        f = self.dir / f"{exe}-{mode}-{force}.bin"
        r = subprocess.run([f"./{exe}", str(total), str(K), str(force), str(f), mode],
                           cwd=self.dir, capture_output=True, text=True, timeout=600)
        if r.returncode != 0 or r.stderr.strip():
            raise RuntimeError(f"the {mode} run fails ({r.returncode}) : {r.stderr.strip()[:300]}")
        return np.fromfile(f, dtype=np.float64)


def judge_compositions(p, exe, total, K):
    """prepare and addConvolve through mydsp_poly, a combiner and the C glue : one zone per element, the
    voices sharing theirs ; the output of 4 voices, all computed, is the sum of 4 instances in the order
    of the mix, and two instances side by side give the output of one, bit for bit"""
    y = p.run("sched", total, 64, 0, K, K, force=1)
    ftype = np.float64 if "-double" in p.args.options else np.float32
    yf = y.astype(ftype)
    s = np.zeros_like(yf)
    for _ in range(4):
        s = (s + yf).astype(ftype)
    out = []
    for mode in ("poly", "polyvoices"):
        z = p.compose(exe, total, K, 1, mode).reshape(p.N, total)
        out.append((mode,) + bits(z, s.astype(np.float64)))
    z = p.compose(exe, total, K, 1, "par").reshape(2 * p.N, total)
    out.append(("par",) + bits(z, np.concatenate([y, y])))
    p.compose(exe, total, K, 1, "glue")
    out.append(("glue", True, "addConvolve reached"))
    return out


def db(err, ref):
    e = float(np.max(np.abs(err)))
    s = float(np.max(np.abs(ref)))
    return -np.inf if e == 0 else 20 * np.log10(e / s)


def bits(a, b):
    same = np.array_equal(a.view(np.uint64), b.view(np.uint64))
    return same, "bit for bit" if same else f"{int(np.sum(a.view(np.uint64) != b.view(np.uint64)))} samples differ"


def judge(p, exe, total, K, sw, threshold, ref_sw, ref_fixed, sched):
    """the verdicts of a build : a list of (judge, passed, detail)"""
    out = []
    y = p.run(exe, total, 0, sw, K, K)
    e = db(y - ref_sw, ref_sw)
    out.append(("exact, switching", e <= threshold, f"{e:.1f} dB"))
    y64 = p.run(exe, total, 64, 0, K, K)
    e0 = db(y64 - ref_fixed, ref_fixed)
    out.append(("exact, one response", e0 <= threshold, f"{e0:.1f} dB"))
    out.append(("blocks",) + bits(y64, p.run(exe, total, 0, 0, K, K)))
    out.append(("schedule",) + bits(y64, sched))
    out.append(("cleared",) + bits(y64, p.run(exe, total, 64, 0, K, K, runs=2)))
    # a number beyond the responses is bounded : K + 4 reads as K - 1, -3 as 0
    hi = bits(p.run(exe, total, 64, 0, K, K, force=K + 4), p.run(exe, total, 64, 0, K, K, force=K - 1))
    lo = bits(p.run(exe, total, 64, 0, K, K, force=-3), y64)
    out.append(("bounds", hi[0] and lo[0], f"above : {hi[1]}, below : {lo[1]}"))
    z = p.run(exe, total, 0, sw, K, 0)
    silent = bool(np.all(z.view(np.uint64) == 0))
    out.append(("silence", silent, "+0" if silent else "not silent"))
    return out


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--lang", default="ocpp", choices=("ocpp", "cpp"))
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O2 -ffp-contract=off")
    parser.add_argument("--options", default="-double", help="options of faust for this leg, '-double' or '' (float)")
    parser.add_argument("--lengths", default="1,7,100,128,129,1000,4096,48000")
    parser.add_argument("--channels", default="1,2")
    parser.add_argument("--responses", type=int, default=3)
    parser.add_argument("--switch", type=int, default=5003)
    parser.add_argument("--reference-faust", type=Path,
                        help="a reference compiler : the judge compiler asks for its samples, bit for bit")
    parser.add_argument("--plant", action="store_true", help="also check that each planted fault is caught")
    parser.add_argument("--keep", action="store_true", help="keep the working directory")
    parser.add_argument("--architecture", type=Path, default=repo / "architecture", help="the architecture files")
    parser.add_argument("--plant-architecture", action="store_true",
                        help="also check that each planted fault of the architecture is caught by the compositions")
    args = parser.parse_args()
    args.faust = args.faust.resolve()
    if args.reference_faust:
        args.reference_faust = args.reference_faust.resolve()
    args.architecture = args.architecture.resolve()
    v = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    cv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()
    print(f"# {args.faust}\n# {v[1] if len(v) > 1 else v}\n# {cv[0] if cv else args.cxx} ; {args.cxxflags}")
    if args.reference_faust:
        rv = subprocess.run([str(args.reference_faust), "--version"], capture_output=True, text=True).stdout.splitlines()
        print(f"# reference {args.reference_faust}\n# {rv[1] if len(rv) > 1 else rv}")
    print(f"# -lang {args.lang} ; options : {args.options or '(float)'} ; K = {args.responses}, switch every {args.switch} instants ; architecture {args.architecture}")
    threshold = -280.0 if "-double" in args.options else -120.0
    work = Path(tempfile.mkdtemp(prefix="convolve-check-"))
    K, sw = args.responses, args.switch
    failures, programs, plants_caught, plants_total = 0, 0, 0, 0
    try:
        plan = [[(N, M)] for M in [int(v) for v in args.lengths.split(",")] for N in [int(v) for v in args.channels.split(",")]]
        # several elements of different lengths in one program : prepare tells their zones apart
        plan += [[(1, 1000), (2, 4096)], [(1, 129), (1, 48000)]]
        for elements in plan:
            Mx = max(m for n, m in elements)
            total = max(4 * Mx, 6 * 8192) + 1000
            programs += 1
            p = None
            try:
                p = Program(args, repo, work, elements)
                ref_sw = exact_output(elements, p.lmax, K, sw, total, 0)
                ref_fixed = exact_output(elements, p.lmax, K, 0, total, 64)
                one = p.build("one", p.code["one"])
                sched_ref = p.run(one, total, 64, 0, K, K)
                exe = p.build("sched", p.code["sched"])
                verdicts = judge(p, exe, total, K, sw, threshold, ref_sw, ref_fixed, sched_ref)
                if "ref" in p.code:
                    rexe = p.build("ref", p.code["ref"])
                    a = bits(p.run(exe, total, 64, 0, K, K), p.run(rexe, total, 64, 0, K, K))
                    b = bits(p.run(exe, total, 0, sw, K, K), p.run(rexe, total, 0, sw, K, K))
                    verdicts.append(("compiler", a[0] and b[0], f"one response : {a[1]}, switching : {b[1]}"))
                if Mx <= 4096 or len(elements) > 1:
                    cexe = p.build("compose", p.code["sched"], "compose.cpp")
                    verdicts += judge_compositions(p, cexe, total, K)
            except RuntimeError as err:
                verdicts = [("run", False, str(err))]
            ok = all(v[1] for v in verdicts)
            failures += not ok
            name = p.name() if p else str(elements)
            lm = ",".join(str(v) for v in p.lmax.values()) if p else "?"
            print(f"{name:24s} L_max {lm:10s} {'PASS' if ok else 'FAIL'}  " +
                  " ; ".join(f"{j} {'ok' if g else 'FAILS'} ({d})" for j, g, d in verdicts), flush=True)
            if args.plant and ok and len(elements) == 1 and Mx >= 1000:
                for pname, old, new, needs_sw in PLANTS[args.lang]:
                    plants_total += 1
                    if args.lang == "ocpp":
                        found, planted = p.code["sched"].count(old), p.code["sched"].replace(old, new)
                    else:
                        planted, found = re.subn(old, new, p.code["sched"])
                    if found != 1:
                        print(f"    plant '{pname}' : its text is {found} times in the code, NOT PLANTED")
                        continue
                    exe = p.build("plant", planted)
                    try:
                        pv = judge(p, exe, total, K, sw, threshold, ref_sw, ref_fixed, sched_ref)
                    except RuntimeError as err:
                        pv = [("run", False, str(err))]
                    caught = [j for j, g, d in pv if not g]
                    plants_caught += bool(caught)
                    print(f"    plant '{pname}' : " + (f"caught by {', '.join(caught)}" if caught else "NOT CAUGHT"), flush=True)
        if args.plant_architecture:
            # one program, its compositions judged on a mutated copy of the architecture
            elements = [(2, 1000)]
            total = 6 * 8192 + 1000
            p = Program(args, repo, work / "arch-plants", elements)
            p.build("sched", p.code["sched"])
            ftype = "double" if "-double" in args.options else "float"
            for pname, fname, old, new in ARCH_PLANTS:
                plants_total += 1
                old = old.replace("$T", ftype)
                arch = work / "arch"
                shutil.rmtree(arch, ignore_errors=True)
                shutil.copytree(args.architecture, arch)
                text = (arch / fname).read_text()
                if text.count(old) != 1:
                    print(f"    architecture plant '{pname}' : its text is {text.count(old)} times in {fname}, NOT PLANTED")
                    continue
                (arch / fname).write_text(text.replace(old, new))
                saved, args.architecture = args.architecture, arch
                try:
                    cexe = p.build("compose", p.code["sched"], "compose.cpp")
                    pv = judge_compositions(p, cexe, total, K)
                except RuntimeError as err:
                    pv = [("run", False, str(err))]
                finally:
                    args.architecture = saved
                caught = [j for j, g, d in pv if not g]
                plants_caught += bool(caught)
                print(f"    architecture plant '{pname}' : " + (f"caught by {', '.join(caught)}" if caught else "NOT CAUGHT"), flush=True)
    finally:
        if args.keep:
            print(f"# kept : {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)
    print(f"# {programs} programs, {programs - failures} pass, {failures} fail" +
          (f" ; {plants_caught} of {plants_total} planted faults caught" if args.plant or args.plant_architecture else ""))
    sys.exit(1 if failures or plants_caught != plants_total else 0)


if __name__ == "__main__":
    main()
