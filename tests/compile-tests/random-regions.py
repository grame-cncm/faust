#!/usr/bin/env python3
"""Random programs whose clock regions are nested in each other, against their definitions.

Each program nests ondemand, upsampling, downsampling, interleaved, oneof and spectral at random,
with delays, recursions, tables and controls. It is written twice : with the primitives, and with
definitions of interleaved, oneof and spectral by ondemand and delays (DEF) :
- interleaved : the samples of a frame are delays of the input, the circuit runs at the last
  instant of the frame, its results are held and heard one after the other ;
- oneof : an ondemand per circuit, and the selection of their outputs ;
- spectral : a frame every N/R instants, a direct Fourier sum in an ondemand that keeps the R last
  frames, the whole delayed by d.
The two programs are compiled with -lang ocpp and run by blocks of several sizes ; the values
must be the same but for the rounding. The primitives are also compiled with -vec and -cut, and
compared with the values shown by -sst, that computes the regions by itself. One program out of
five runs under the address and undefined behaviour sanitizers.

The comparisons and the conversions to integers have a threshold EPS that no exact value meets :
the rounding of a Fourier transform would change a decision otherwise.
"""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import random
import re
import struct
import subprocess
import sys
import tempfile

KINDS = ["od", "us", "ds", "one", "il", "sp"]
# programs that found a defect, (seed, in float), run with the first ones. Their definitions were
# refused : the terms of a sum that were on the clock of its region cancelled out, and a comparison
# of values whose bounds move was not known to be 0 or 1
FOUND = [(5342, True), (20107, False), (61343, True)]
# written programs of three outputs, run with the first ones. The loop on the bins of a spectral kept the past of an
# expression that reads the past of another : the second was shifted before the first was computed
WRITTEN = [
    "process = x2 : SP(8,1,0,par(ib,5,\\(a,b).(0, (0.5*a+0.25*a')'))) <: _, _, _;\n",
    "process = x2 : SP(8,2,3,par(ib,5,\\(a,b).(sin(a+b')', cos((b-a@2)')@2))) <: _, _, _;\n",
    "process = (h0, x2) : od(SP(8,2,0,par(ib,5,\\(a,b).((tb(a')*b)', (ma.tanh(a'+b)' : fi.pole(0.5))')))) <: _, _, _;\n",
]
PRE = r"""import("stdfaust.lib"); ramp=(+(1)~_)-1; x0=os.osc(441)*0.7+0.1; x1=os.osc(1234)*0.5; x2=((ramp*7919)%101)/101.0-0.5;
h0=((ramp*7919%13)<5); h1=((ramp>=9)&((ramp*31%7)<4)); h2=((ramp%5)==0); c0=hslider("c0",0.3,0,1,0.01); c1=nentry("c1",0.6,0,1,0.01);
od(C)=ondemand(C); us(n,C)=(n,si.bus(inputs(C))):upsampling(C); ds(n,C)=(n,si.bus(inputs(C))):downsampling(C);
tb(x)=rdtable(64,sin(0.1*((+(1)~_)-1)),int(abs(x)*63):min(63));
EPS=0.0012345;
"""
PRIM = """IL(n,m,C)=interleaved(n,m,C); ONE(p,q,C)=oneof(p,q,C); SP(N,R,d,P)=spectral(N,R,d,P);
"""
DEF = r"""IL(n,m,C)=si.bus(n):(par(i,n,_<:par(j,k,@(k-1-j))):((ph==0),si.bus(n*k):ondemand(C)):par(o,m,(si.bus(k):sel))) with { k=int(inputs(C)/n); ph=(+(1):%(k))~_; sel=par(j,k,*(ph==j)):>_; };
ONE(p,1,C)=sat,si.bus(p) <: par(i,n,(chosen(i),si.bus(p) : (_<:_,_),si.bus(p) : _,ondemand(ba.take(i+1,C)) : \(c,v).(select2(c,0,v)))) :> _ with { n=ba.count(C); sat=int:max(0):min(n-1); chosen(i)=_==i; };
SP(N,R,d,P)=(_<:par(i,N,@(N-1-i))):((ph==0),si.bus(N):ondemand(frame)):heard:@(d) with { h=int(N/R); ph=(+(1):%(h))~_; q=ph; M=int(N/2);
 w(i)=wr(R,i); wr(1,i)=1.0; wr(R,i)=sqrt((0.5-0.5*cos(2.0*ma.PI*i/N))*2.0/R);
 frame=par(i,N,*(w(i))):dft:P:idft:par(j,N,*(w(j))):par(j,N,_<:par(f,R,@(f)));
 dft=si.bus(N)<:par(k,M+1,(re(k),im(k))); re(k)=par(i,N,*(cos(2.0*ma.PI*((i*k)%N)/N))):>_; im(k)=(par(i,N,*(0.0-sin(2.0*ma.PI*((i*k)%N)/N))):>_):gate(k);
 gate(k)=*((k>0)&(k<M)); idft=par(k,M+1,(_,gate(k)))<:par(j,N,(par(k,M+1,(*(cr(k,j)),*(ci(k,j)))):>_));
 g(k)=(1.0+((k>0)&(k<M)))/N; cr(k,j)=g(k)*cos(2.0*ma.PI*((j*k)%N)/N); ci(k,j)=0.0-g(k)*sin(2.0*ma.PI*((j*k)%N)/N);
 heard=par(j,N,par(f,R,*(j==(f*h+q)))):>_; };
"""
MAIN = r"""#include <cstdio>
#include "faust/dsp/dsp.h"
#include "faust/gui/MapUI.h"
#include "faust/gui/meta.h"
#include "%s"
int main(){static mydsp d; d.init(44100); static FAUSTFLOAT o[8][512]; FAUSTFLOAT*op[8]; for(int c=0;c<8;c++)op[c]=o[c]; int sz[]={7,1,64,3,512,165},k=0,n=0;
while(n<%d){int b=sz[k++%%6]; d.compute(b,nullptr,op); for(int i=0;i<b;i++)for(int c=0;c<d.getNumOutputs();c++){double v=o[c][i]; fwrite(&v,8,1,stdout);} n+=b;}}
"""


class Program:
    """A random program : expressions on the variables vs, of depth d, with reg levels of regions"""

    def __init__(self, seed, kinds):
        self.r = random.Random(seed)
        self.count = 0
        self.kinds = kinds
        self.used = Counter()

    def new(self, k):
        self.count += k
        return [f"p{self.count - i}" for i in range(k)]

    def expr(self, vs, d, reg):
        r = self.r
        if d <= 0 or r.random() < 0.14:
            return r.choice(vs + ["c0", "c1", "0.25"])
        k = r.random()

        def e():
            return self.expr(vs, d - 1, reg)

        if k < 0.18:
            return f"({e()} {r.choice('+-*')} {e()})"
        if k < 0.36:
            return self.unary(e())
        if k < 0.42:
            return f"select2({e()}>EPS+{e()}, {e()}, {e()})"
        if k < 0.49:
            return f"({e()})'"
        if k < 0.54:
            return f"({e()})@{r.randint(1, 9)}"
        if k < 0.57:
            return f"({e()})@int(3+EPS+3*sin({e()}))"
        if k < 0.65:
            return f"({e()} : fi.pole({r.choice(['0.5', '0.9', '-0.3'])}))"
        if k < 0.69:
            return f"({e()} : (+ : ma.tanh) ~ *(0.7))"
        if k < 0.76:
            v = self.new(1)[0]
            body = self.expr(vs + [v, v], d - 1, reg)
            return f"({e()} : \\({v}).({body}))"
        return self.region(vs, d, reg) if reg > 0 else self.unary(e())

    def unary(self, e):
        f = self.r.choice(["sin({})", "cos({})", "ma.tanh({})", "abs({})", "exp(0-abs({}))", "tb({})", "(2*{})",
                           "sqrt(abs({}))"])
        return f.format(e)

    def circuit(self, inputs, outputs, d, reg, extra=()):
        ps = self.new(inputs)
        body = ", ".join(self.expr(ps + list(extra), d, reg - 1) for _ in range(outputs))
        return f"\\({','.join(ps)}).({body})"

    def region(self, vs, d, reg):
        r = self.r
        t = r.choice(self.kinds)
        self.used[t] += 1

        def args(n):
            return ", ".join(self.expr(vs, d - 2, reg - 1) for _ in range(n))

        extra = ["x0"] if t != "sp" and r.random() < 0.15 else []
        if t in ("od", "us", "ds"):
            n = r.randint(1, 2)
            c = self.circuit(n, 1, d - 1, reg, extra)
            if t == "od":
                demand = r.choice(["h0", "h1", "h2", f"({self.expr(vs, 1, 0)}>EPS)"])
                return f"(({demand}, {args(n)}) : od({c}))"
            return f"({args(n)} : {t}({r.randint(2, 4)},{c}))"
        if t == "one":
            p, n = r.randint(1, 2), r.randint(2, 4)
            cs = ", ".join(self.circuit(p, 1, d - 1, reg, extra) for _ in range(n))
            sel = r.choice([f"ramp%{n + 1}", f"(ramp/7+EPS)%{n}", f"ramp*7919%{n}", "(ramp%9)-2",
                            f"{n}*({self.expr(vs, 1, 0)})+EPS"])
            return f"(({sel}, {args(p)}) : ONE({p},1,({cs})))"
        if t == "il":
            n, m, k = r.randint(1, 2), r.randint(1, 2), r.randint(2, 4)
            c = self.circuit(n * k, m * k, r.randint(0, d - 1), reg, extra)
            v = self.new(m)
            return f"(({args(n)} : IL({n},{m},{c})) : \\({','.join(v)}).({r.choice('+-*').join(v)}))"
        n = r.choice([8, 8, 16])
        over = r.choice([1, 2, 4])
        late = r.choice([0, 0, 1, 2, 3, 4, 7, 9, 13])
        c = self.circuit(2, 2, min(d - 1, 2), reg)
        return f"({args(1)} : SP({n},{over},{late},par(ib,{n // 2 + 1},{c})))"

    def text(self):
        vs = ["x0", "x1", "x2"]
        s1 = self.region(vs, 4, 3)
        s2 = self.region(vs + ["r1", "r1"], 4, 2)
        s3 = self.expr(vs + ["r1", "r2"], 3, 1)
        return f"process = ({s1} : \\(r1).(({s2} : \\(r2).(r1, r2, {s3}))));\n"


def gap(u, v, tolerance):
    """The first sample where the outputs differ by more than the tolerance, None otherwise"""
    if len(u) != len(v):
        return 0
    for i, (a, b) in enumerate(zip(u, v)):
        if a != b and not (a != a and b != b) and not abs(a - b) <= tolerance * max(1, abs(b)):
            return i // 3
    return None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--first", type=int, default=0, help="the first seed")
    parser.add_argument("--count", type=int, default=40, help="the number of programs")
    parser.add_argument("--kinds", default=",".join(KINDS), help="the regions, among " + ",".join(KINDS))
    parser.add_argument("--single", action="store_true", help="in float instead of double")
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    faust = args.faust.resolve()
    runs = [(seed, args.single) for seed in range(args.first, args.first + args.count)]
    if args.first == 0:
        runs += FOUND + [(text, args.single) for text in WRITTEN]

    with tempfile.TemporaryDirectory(prefix="faust-random-regions-") as temp:

        def run(work, name, program, single, options=(), sanitize=False):
            """The samples of a program, or an error"""
            real, precision = ("float", "-single") if single else ("double", "-double")
            (work / f"{name}.dsp").write_text(PRE + program)
            (work / f"{name}-main.cpp").write_text(MAIN % (f"{name}.cpp", 1500))
            checks = ["-fsanitize=address,undefined"] if sanitize else []
            for command in ([faust, "-lang", "ocpp", precision, *options, f"{name}.dsp", "-o", f"{name}.cpp"],
                            [args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", f"-DFAUSTFLOAT={real}", *checks,
                             "-I", repo / "architecture", f"{name}-main.cpp", "-o", name], [f"./{name}"]):
                r = subprocess.run(command, cwd=work, capture_output=True, timeout=300)
                if r.returncode or (command[0] == f"./{name}" and r.stderr):
                    return None, f"{Path(command[0]).name} : {r.stderr.decode(errors='replace').strip()[:250]}"
            return struct.unpack(f"{len(r.stdout) // 8}d", r.stdout), ""

        def shown(work, program, single, count):
            """The outputs shown by -sst"""
            precision = "-single" if single else "-double"
            (work / "s.dsp").write_text(PRE + program)
            r = subprocess.run([faust, "-lang", "ocpp", precision, "-sst", str(count), "s.dsp", "-o", "s.cpp"],
                               cwd=work, capture_output=True, text=True, timeout=300)
            if r.returncode:
                return None, f"-sst : {r.stderr.strip()[:250]}"
            svg = (work / "s-svg" / "process.svg").read_text()
            data = json.loads(re.search(r'step-data">(.*?)</script>', svg, re.S).group(1))["ctx"][0]
            outs = [[float(v) for v in data["s"][k]["v"]] for k in data["out"]]
            return [o[i] for i in range(count) for o in outs], ""

        def judge(job):
            seed, single = job
            if isinstance(seed, str):
                used, text, seed = Counter(), seed, WRITTEN.index(seed) * 5
                work = Path(temp) / f"written{seed}"
            else:
                p = Program(seed, args.kinds.split(","))
                used, text = p.used, p.text()
                work = Path(temp) / f"{seed}{'s' if single else 'd'}"
            work.mkdir()
            verdicts = []
            try:
                u, e = run(work, "p", PRIM + text, single, sanitize=seed % 5 == 0)
                if u is None:
                    return used, [("primitives", e)], text
                v, e = run(work, "d", DEF + text, single)
                verdicts.append(("definition", e, v, u))
                s, e = shown(work, PRIM + text, single, 300)
                verdicts.append(("-sst", e, s, u[:900]))
                for o in ("-vec", "-cut"):
                    w, e = run(work, "o" + o[1:], PRIM + text, single, [o])
                    verdicts.append((o, e, w, u))
            except subprocess.TimeoutExpired:
                return used, [("timeout", "a command takes too long")], text
            results = []
            for name, error, w, reference in verdicts:
                if not error:
                    at = gap(w, reference, 3e-4 if single else 1e-7)
                    error = "ok" if at is None else f"other values from the sample {at} on"
                results.append((name, error))
            return used, results, text

        total, counts, failures = Counter(), Counter(), 0
        with ThreadPoolExecutor(args.jobs) as pool:
            for (seed, single), (kinds, results, text) in zip(runs, pool.map(judge, runs)):
                total += kinds
                bad = [(n, e) for n, e in results if e != "ok"]
                for n, e in results:
                    counts[n, e if e == "ok" else "FAIL"] += 1
                if bad:
                    failures += 1
                    print(f"FAIL [{'written' if isinstance(seed, str) else seed}{' single' if single else ''}]: " + " ; ".join(f"{n} : {e}" for n, e in bad) + "\n    " + text.strip())

    print(f"{len(runs)} programs, regions : " + ", ".join(f"{k} {n}" for k, n in sorted(total.items())))
    print(", ".join(f"{n} {e} {c}" for (n, e), c in sorted(counts.items())))
    print("OK" if not failures else f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
