#!/usr/bin/env python3
"""convolve in the clock regions and in the recursions, against its definition.

convolve("label", N, M) is a FIR whose coefficients are given at run time : in a region, it counts the
instants of the region, and in a loop, the sample of delay of ~ is enough, for it adds no latency.

- programs : random programs of tests/compile-tests/random-regions.py, that nest the regions ondemand,
  upsampling, downsampling, interleaved, oneof and spectral, where some functions are convolutions, of
  one or two channels, in a loop or not, some of them sharing an element of the user interface. Each
  one is compared with the same program where the convolutions are written as sums of delays, FIR(s, M),
  with the coefficients that the architecture gives to convolve. One out of five runs under the address
  and undefined behaviour sanitizers. The convolutions are also compiled with -cut, and in one block
  (FAUST_CONV_ONE_BLOCK).
- -fftfir : the sums of delays of the definition, up to 200 coefficients, computed by the construction of
  convolve (-fftfir 1, FAUST_FFTFIR_NOMODEL), against the definition ; the FIRs so computed are counted. Those of
  the loops (CVL) stay out of it, as -fftfir leaves them in direct form, and so do the programs with a
  spectral, that the cases cover.
- cases : a convolution in each region, in nested ones, in and around a loop, on a constant and on a signal
  of the outside, an element shared by several regions ; the same comparison, under the sanitizers.
- ratios : the rate of the region that is declared to the architecture, clock_ratio, in the code and in the
  json ; an element used at two rates is refused.
- switching : in ondemand and in upsampling, the response changes from a block to another. The output is,
  bit for bit, that of the convolution alone on the signal of the region.
- witness : the two writings of the FIR, a sum of delays and a loop on the coefficients, give the
  values of convolve ; a coefficient changed in the definition must be seen.
"""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("random_regions", REPO / "tests/compile-tests/random-regions.py")
regions = importlib.util.module_from_spec(spec)
spec.loader.exec_module(regions)

LENGTHS = [1, 16, 40, 128, 129, 200, 300, 450, 700]  # the head alone up to 128, then one segment or more

# h(s, k) is the coefficient k of the channel s ; the element number s of n channels has the channels s, s+1...
# FIR is written as a sum of delays (SUM), or, beyond 40 coefficients, as a loop on the coefficients (LOOP) :
# the k-th of the M instants of an upsampling adds the product of h(s, k) and of the sample x@k, kept in a
# table ; a sum of 700 delays in each bin of a spectral would give megabytes of code
DIRECT = """h(s,k)=(((k+WITNESS)*7919+s*4243)%257-128)/8192.0;
SUM(s,M)=_<:par(k,M,@(k)*h(s,k)):>_;
LOOP(s,M)=(M,_):upsampling(\\(x).(term(x) : (+ ~ *(k!=0)))) with { t=(+(1)~_)-1; k=t%M; n=int(t/M);
  term(x)=h(s,k)*rwtable(1024,0.0,n&1023,x,(n-k)&1023); };
FIR(s,M)=case{(1,M)=>SUM(s,M); (0,M)=>LOOP(s,M);}(M<=40,M);
CV1(s,M)=FIR(s,M); CV2(s,M)=FIR(s,M),FIR(s+1,M); CVL(s,M)=case{(1,M)=>SUM(s,M); (0,M)=>LOOP(s,M);}(M<41,M);
"""
ELEMENT = 'CV1(s,M)=convolve("e%s",1,M); CV2(s,M)=convolve("e%s",2,M); CVL=CV1;\n'

CASES = {
    "ondemand": "process = (h0, x0) : od(CV1(100,300));",
    "upsampling": "process = x0 : us(3,CV1(100,300));",
    "downsampling": "process = x0 : ds(3,CV1(100,300));",
    "interleaved": "process = (x0, x1) : IL(2,2,(CV2(100,300), CV1(200,129), _));",
    "oneof": "process = (ramp%3, x0) : ONE(1,1,(CV1(100,300), CV1(200,129), _));",
    "spectral": "process = x0 : SP(16,2,3,par(ib,9,(CV1(100,300), CV1(200,129))));",
    "nested": "process = (h0, x0) : od(us(3,\\(x).((x : ds(2,CV1(100,300))) + (x : CV1(200,129)))));",
    "loops": "process = (h0, x0) : od((+ : CV1(100,300)) ~ *(0.25)), (x1 : us(2,(+ : @(3)) ~ (*(0.25) : CV1(200,450))));",
    "loop around": "process = x0 : (+ <: (h1,_) : od(CV1(100,300))) ~ *(0.5);",
    "one element": "process = (h0, x0) : od(CV1(100,300)), (((h1, x1) : ONE(1,1,(CV1(100,300), _)))), (x0 : CV1(100,300));",
    "one element, one rate": "process = (x0 : us(2,CV1(100,300))), (x1 : us(4,ds(2,CV1(100,300))));",
    "same input": "process = (h0, x0) : od(CV1(100,300)), ((h1, x0) : od(CV1(100,300))), (x0 : CV1(100,300));",
    "outer signals": "process = h0 : ondemand((x0 : CV1(100,300)) + (c0 : CV1(200,129)) + (0.5 : CV1(300,200)));",
    "past": "process = (h0, x0) : od(CV1(100,300) <: _', @(7)) :> _;",
}

UI = r"""#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/MapUI.h"
#include "faust/gui/meta.h"
#include "%s"
static double h(long s, long k) { return double((k * 7919 + s * 4243) %% 257 - 128) / 8192.0; }
// the element "e<s>" has the channels s, s + 1... ; its response number q has the channels of s + 10 q
struct Responses : public MapUI {
    dsp* d; int K; std::vector<Convolve*> zones;
    struct Element { Convolve* z; int s, n, m; size_t bytes; };
    std::vector<Element> elements;
    void addConvolve(const char* label, const char*, int n, int m, size_t bytes, Convolve* z) override { elements.push_back({z, atoi(label + 1), n, m, bytes}); }
    Responses(dsp* dd, int k) : d(dd), K(k) {
        d->buildUserInterface(this);
        for (const Element& e : elements) {
            void* p = nullptr;
            if (posix_memalign(&p, 64, e.bytes * K)) exit(3);
            for (int q = 0; q < K; q++) {
                std::vector<double> c(size_t(e.n) * e.m);
                for (int i = 0; i < e.n; i++) for (int j = 0; j < e.m; j++) c[size_t(i) * e.m + j] = h(e.s + i + 10 * q, j);
                if (!d->prepare(e.z, c.data(), (char*)p + q * e.bytes)) exit(4);
            }
            e.z->fData = p; e.z->fCount = K; e.z->fCurrent = 0; zones.push_back(e.z);
        }
    }
    ~Responses() { for (Convolve* z : zones) free(z->fData); }
};
"""
MAIN = UI + r"""
int main(){static mydsp d; d.init(44100); Responses r(&d, 1); static FAUSTFLOAT o[8][512]; FAUSTFLOAT*op[8]; for(int c=0;c<8;c++)op[c]=o[c]; int sz[]={7,1,64,3,512,165},k=0,n=0;
while(n<%d){int b=sz[k++%%6]; d.compute(b,nullptr,op); for(int i=0;i<b;i++)for(int c=0;c<d.getNumOutputs();c++){double v=o[c][i]; fwrite(&v,8,1,stdout);} n+=b;}}
"""
# argv[1] : 'region', the program of the region on blocks of the parent ; 'alone', the convolution on the
# instants of these blocks. The upsampling by 3 gives the last output of its 3 instants
SWITCH = UI + r"""
static double x(long n) { unsigned long s = (unsigned long)n * 2654435761UL + 12345UL; s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15; return double(long(s & 0xFFFFUL) - 0x8000L) / 32768.0; }
int main(int, char** argv) {
    static mydsp d; d.init(44100); Responses r(&d, 4);
    const bool region = !strcmp(argv[1], "region"), up = !strcmp(argv[2], "up");
    const int sz[] = {7, 1, 64, 3, 512, 165}; long n = 0, t = 0; double held = 0;
    for (int k = 0; n < 30000; k++) {
        const int b = sz[k %% 6]; r.zones[0]->fCurrent = (k / 5) %% 4;
        std::vector<FAUSTFLOAT> h(b), in(b), y(3 * b), z; std::vector<int> runs(b);
        for (int i = 0; i < b; i++) { in[i] = x(n + i); runs[i] = up ? 3 : ((n + i) * 7919 %% 13 < 5); h[i] = runs[i]; for (int j = 0; j < runs[i]; j++) z.push_back(in[i]); }
        if (region) { FAUSTFLOAT* ip[] = {up ? in.data() : h.data(), in.data()}; FAUSTFLOAT* op[] = {y.data()}; d.compute(b, ip, op); }
        else {
            std::vector<FAUSTFLOAT> w(z.size() + 1); FAUSTFLOAT* ip[] = {z.data()}; FAUSTFLOAT* op[] = {w.data()};
            if (!z.empty()) d.compute(int(z.size()), ip, op);
            size_t j = 0; for (int i = 0; i < b; i++) { j += runs[i]; if (runs[i]) held = w[j - 1]; y[i] = FAUSTFLOAT(held); }
        }
        for (int i = 0; i < b; i++) { double v = y[i]; fwrite(&v, 8, 1, stdout); }
        n += b;
    }
}
"""


TWO_RATES = "in regions of different sampling rates"
FFTFIR = {"options": ["-fftfir", "1"], "env": {"FAUST_OPT": "FAUST_FFTFIR_NOMODEL"}}


def constructions(code):
    """The number of FIRs that -fftfir computes by the construction"""
    return len(re.findall(r"fFFTFir\w+\.tick\(", code.read_text())) if code.exists() else 0


class Program(regions.Program):
    """A random program where some functions of one signal are convolutions"""

    def __init__(self, seed, kinds):
        super().__init__(seed, kinds)
        self.elements = 0

    def unary(self, e):
        r = self.r
        if r.random() < 0.5:
            return super().unary(e)
        # the number of the element gives its channels and its length ; one out of four is shared
        if self.elements == 0 or r.random() < 0.75:
            self.elements += 1
        i = self.elements if r.random() < 0.75 else r.randint(1, max(self.elements, 1))
        m = LENGTHS[(i * 5 + self.first) % len(LENGTHS)]
        s = i * 100
        if i % 4 == 3:
            self.used["2 channels"] += 1
            return f"(({e} <: (_,_') : CV2({s},{m})) :> _)"
        if r.random() < 0.3:
            self.used["loop"] += 1
            return f"({e} : (+ : CVL({s},{m})) ~ *(0.25))"
        self.used["convolve"] += 1
        return f"({e} : CV1({s},{m}))"

    def text(self):
        self.first = self.r.randrange(len(LENGTHS))
        return super().text()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=REPO / "build/bin/faust")
    parser.add_argument("--lang", default="ocpp", choices=("ocpp", "cpp"), help="cpp : without -cut and -fftfir, that are options of ocpp")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--first", type=int, default=0, help="the first seed")
    parser.add_argument("--count", type=int, default=40, help="the number of programs")
    parser.add_argument("--kinds", default=",".join(regions.KINDS), help="the regions, among " + ",".join(regions.KINDS))
    parser.add_argument("--single", action="store_true", help="in float instead of double")
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    faust = args.faust.resolve()
    real, precision = ("float", "-single") if args.single else ("double", "-double")
    version = subprocess.run([faust, "--version"], capture_output=True, text=True, check=True).stdout.splitlines()
    print(version[1] if len(version) > 1 else version[0], "; precision", real, flush=True)

    with tempfile.TemporaryDirectory(prefix="faust-convolve-regions-") as temp:

        def run(work, name, source, harness, options=(), sanitize=False, env=None, calls=((),)):
            """The outputs of a program, one for each list of arguments, or an error"""
            (work / f"{name}.dsp").write_text(source)
            (work / f"{name}-main.cpp").write_text(harness)
            checks = ["-fsanitize=address,undefined"] if sanitize else []
            outputs = []
            for command in ([faust, "-lang", args.lang, precision, *options, f"{name}.dsp", "-o", f"{name}.cpp"],
                            [args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", f"-DFAUSTFLOAT={real}", *checks,
                             "-I", REPO / "architecture", f"{name}-main.cpp", "-o", name],
                            *([f"./{name}", *c] for c in calls)):
                r = subprocess.run(command, cwd=work, capture_output=True, timeout=600, env={**os.environ, **(env or {})})
                if r.returncode or (command[0] == f"./{name}" and r.stderr):
                    return None, f"{Path(command[0]).name} ({r.returncode}) : {r.stderr.decode(errors='replace').strip()[:400]}"
                if command[0] == f"./{name}":
                    outputs.append(struct.unpack(f"{len(r.stdout) // 8}d", r.stdout))
            return outputs, ""

        def program(seed):
            work = Path(temp) / str(seed)
            work.mkdir()
            p = Program(seed, args.kinds.split(","))
            text = p.text()
            harness = MAIN % ("{}.cpp", 4000)
            sums = DIRECT.replace("M<=40", "M<=200")

            def source(convolution, witness=0):
                return regions.PRE + regions.PRIM + convolution.replace("WITNESS", str(witness)) + text

            def go(name, convolution, **more):
                return run(work, name, source(convolution), harness.replace("{}", name), **more)

            results = []
            try:
                u, e = go("p", ELEMENT, sanitize=seed % 5 == 0)
                if u is None:
                    # an element drawn in two regions of different rates : the refusal is expected
                    return (Counter({"refused, two rates": 1}), [], text) if TWO_RATES in e else (p.used, [("convolve", e)], text)
                for judge, name, convolution, more in (
                        ("definition", "d", DIRECT, {}), ("-cut", "c", ELEMENT, {"options": ["-cut"]}),
                        ("one block", "b", ELEMENT, {"env": {"FAUST_OPT": "FAUST_CONV_ONE_BLOCK"}}),
                        ("-fftfir", "f", sums, FFTFIR)):
                    if name == "f" and p.used["sp"]:
                        continue  # the FIRs in direct form would be written in each bin
                    if name in "cf" and args.lang != "ocpp":
                        continue
                    v, e = go(name, convolution, **more)
                    if name == "f":
                        p.used["FIR computed by -fftfir"] += constructions(work / "f.cpp")
                    if not e:
                        at = regions.gap(u[0], v[0], 3e-4 if args.single else 1e-7)
                        e = "ok" if at is None else f"other values from the sample {at} on"
                    results.append((judge, e))
            except subprocess.TimeoutExpired:
                results.append(("timeout", "a command takes too long"))
            return p.used, results, text

        def case(name):
            """A convolution in each region, at the instants of the region"""
            work = Path(temp) / f"case-{name}"
            work.mkdir()
            outs = []
            direct = DIRECT.replace("WITNESS", "0")
            for f, convolution, more in (("d", direct, {}), ("p", ELEMENT, {}), ("f", direct.replace("M<=40", "M<=300"), FFTFIR)):
                if f == "f" and args.lang != "ocpp":
                    outs.append(outs[0])
                    continue
                u, e = run(work, f, regions.PRE + regions.PRIM + convolution + CASES[name] + "\n",
                           (MAIN % ("{}.cpp", 4000)).replace("{}", f), sanitize=True, **more)
                if u is None:
                    return e
                outs.append(u[0])
            if args.lang == "ocpp" and constructions(work / "f.cpp") == 0 and "loop" not in name:
                return "-fftfir computes no FIR by the construction"
            tolerance = 3e-4 if args.single else 1e-7
            at = regions.gap(outs[1], outs[0], tolerance)
            if at is None and regions.gap(outs[2], outs[0], tolerance) is not None:
                return "other values under -fftfir"
            if len(set(outs[0])) < 100:
                return "the output does not move"
            return "ok" if at is None else "other values than the FIR"

        def ratios():
            """The clock_ratio declared for an element, and the refusal of one element at two rates"""
            for region, expected in (("CV1(1,40)", []), ("us(4,CV1(1,40))", [4]), ("ds(3,CV1(1,40))", [1 / 3]),
                                     ("us(4,ds(2,CV1(1,40)))", [2]), ("us(2,ds(2,CV1(1,40)))", []),
                                     ("us(3,\\(x).((h0,x):od(CV1(1,40))))", [3]), ("(\\(x).((h0,x):od(CV1(1,40))))", []),
                                     ("us(3,CV2(1,40) : +)", [3])):
                work = Path(temp) / f"ratio-{len(list(Path(temp).iterdir()))}"
                work.mkdir()
                source = regions.PRE + regions.PRIM + ELEMENT + f"process = {'x0,x1' if 'CV2' in region else 'x0'} : {region};\n"
                (work / "r.dsp").write_text(source.replace("us(3,CV2(1,40) : +)", "us(3,(CV2(1,40) : +))"))
                r = subprocess.run([faust, "-lang", args.lang, precision, "-json", "r.dsp", "-o", "r.cpp"], cwd=work, capture_output=True, text=True)
                if r.returncode:
                    return f"{region} : {r.stderr.strip()[:200]}"
                for file, pattern in (("r.cpp", r'declare\(\(FAUSTFLOAT\*\)&fConvolve0, "clock_ratio", "([^"]*)"\);\s*ui_interface->addConvolve'),
                                      ("r.dsp.json", r'"clock_ratio": "([^"]*)"')):
                    found = [float(v) for v in re.findall(pattern, (work / file).read_text())]
                    if found != expected:
                        return f"{region} : {file} declares {found}, not {expected}"
            (work / "t.dsp").write_text(regions.PRE + regions.PRIM + ELEMENT + "process = (x0 : us(2,CV1(1,40))), (x0 : CV1(1,40));\n")
            r = subprocess.run([faust, "-lang", args.lang, "t.dsp", "-o", "t.cpp"], cwd=work, capture_output=True, text=True)
            return "ok" if r.returncode and TWO_RATES in r.stderr else "one element at two rates is not refused"

        def switching(kind, m):
            work = Path(temp) / f"switch-{kind}-{m}"
            work.mkdir()
            conv = f'convolve("e100",1,{m})'
            region = f"process = >(0.5),_ : ondemand({conv});" if kind == "od" else f"process = (3,_) : upsampling({conv});"
            u, e = run(work, "r", region, SWITCH % "r.cpp", calls=[("region", kind)])
            if u is None:
                return e
            v, e = run(work, "a", f"process = {conv};", SWITCH % "a.cpp", calls=[("alone", kind)])
            if v is None:
                return e
            return "ok" if u == v and any(u[0]) else "other values than the convolution alone"

        used, counts, failures = Counter(), Counter(), 0

        def count(name, result, detail=""):
            nonlocal failures
            counts[name, "ok" if result == "ok" else "FAIL"] += 1
            if result != "ok":
                failures += 1
                print(f"FAIL {name} : {result}{detail}", flush=True)

        # the witness : the coefficients shifted by one in the definition
        work = Path(temp) / "witness"
        work.mkdir()
        text = "process = (h0, x0) : od(CV1(100,300));\n"
        outs = []
        for name, convolution in (("p", ELEMENT), ("d", DIRECT.replace("WITNESS", "0")), ("w", DIRECT.replace("WITNESS", "1")),
                                  ("s", DIRECT.replace("WITNESS", "0").replace("CV1(s,M)=FIR", "CV1(s,M)=SUM"))):
            u, e = run(work, name, regions.PRE + convolution + text, (MAIN % ("{}.cpp", 4000)).replace("{}", name))
            if u is None:
                sys.exit(f"witness : {e}")
            outs.append(u[0])
        tolerance = 3e-4 if args.single else 1e-7
        count("witness", "ok" if regions.gap(outs[0], outs[1], tolerance) is None and
              regions.gap(outs[0], outs[3], tolerance) is None and regions.gap(outs[0], outs[2], tolerance) is not None else "a wrong coefficient is not seen")
        with ThreadPoolExecutor(args.jobs) as pool:
            count("ratios", ratios())
            cases = [c for c in CASES if args.lang == "ocpp" or "SP(" not in CASES[c]]  # (spectral is still refused)
            for name, result in zip(cases, pool.map(case, cases)):
                count("cases", result, f" ({name})")
            cases = [(k, m) for k in ("od", "up") for m in (40, 129, 700, 3000)]
            for (k, m), result in zip(cases, pool.map(lambda c: switching(*c), cases)):
                count("switching", result, f" ({k}, {m} coefficients)")
            seeds = range(args.first, args.first + args.count)
            for seed, (kinds, results, text) in zip(seeds, pool.map(program, seeds)):
                used += kinds
                for name, result in results:
                    count(name, result, f" [{seed}]\n    {text.strip()}")

    print(f"{args.count} programs : " + ", ".join(f"{k} {n}" for k, n in sorted(used.items())))
    print(", ".join(f"{n} {e} {c}" for (n, e), c in sorted(counts.items())))
    print("OK" if not failures else f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
