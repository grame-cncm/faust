#!/usr/bin/env python3
"""The clock regions in every backend, against -lang ocpp.

The random programs of random-regions.py nest ondemand, upsampling, downsampling, interleaved,
oneof and spectral, with delays, recursions, tables and controls. Each one is compiled with
-lang ocpp, the reference, that random-regions.py compares with the definitions of the regions, and
with the other backends, and run by blocks of several sizes : the values must be the same but for the
rounding. The files given with --files are compared too, on a noise at their inputs. With --convolve,
some functions of the random programs are convolutions (tests/convolve-tests/convolve-regions.py).

Each element of convolve has two responses, prepared by the backend, and the current one changes
every three blocks.

 - cpp, c : the code, compiled with the C++ compiler ;
 - wasm : the module, run by Node.js ;
 - interp, llvm : by libfaust (--libfaust), when it is given.
"""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import importlib.util
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
spec = importlib.util.spec_from_file_location("random_regions", HERE / "random-regions.py")
regions = importlib.util.module_from_spec(spec)
spec.loader.exec_module(regions)

COUNT = 1500
# always run, whatever the seeds : an integer kept with real numbers, in a frame and in a selection, and
# the loops over the bins of a spectral processing
CASES = {"integers in a frame": "process = x1 : IL(1,2,\\(a,b).(a, 3, b, 7));",
         "integers in a selection": "process = (ramp%3, x1) : ONE(1,1,(\\(a).(a), \\(a).(5), \\(a).(ramp)));",
         "the bins of the previous frame": "process = x1 : SP(16,2,8,par(i,18,(_ <: _',*(0.5) :> _)));",
         "bins read twice": "process = x1 <: SP(32,4,8,par(i,34,(_ <: _,(_@2 : *(0.25)) :> _))), SP(32,4,8,(par(i,34,_') <: par(i,34,_), !, par(i,33,!)));",
         "a region in the bins": "process = x1 : SP(16,2,8,par(i,18,\\(x).((h0,x) : od(+(1)))));",
         "a control as a part of the bins": "process = x1 : SP(16,1,9,par(ib,9,\\(a,b).(a, c1)));",
         # frames whose hop holds several grains : the loops over the bins are spread after P
         "the numbers of the bins": "process = x1 : SP(256,2,64,par(ib,129,\\(a,b).(a*(ib*ib+2.5)*0.001, b*(((c*(13*ib+7))%1024)/1024.0)))) with { c = +(12345)~*(1103515245); };",
         "integers and past values of the bins": "process = x1 : SP(256,2,64,par(ib,129,\\(a,b).(a*((r(ib,a)>>(ib%5+1))/1073741824.0), b*0.5+b'*(0.001*(ib+3)))))"
         " with { r(k,a) = (_*(2*k+1)+12345+(a>1000))~_; };",
         "smoothers and ranks of the bins": "process = x1 : SP(256,1,128,par(ib,129,\\(a,b).(a*ib*c1, b*(abs(a) : *(0.3) : +~*(0.7)))));"}
spec = importlib.util.spec_from_file_location("convolve_regions", REPO / "tests/convolve-tests/convolve-regions.py")
convolutions = importlib.util.module_from_spec(spec)
spec.loader.exec_module(convolutions)
# the blocks, the input (a noise that any language computes the same way), the outputs written in double
LOOP = r"""
#include <vector>
struct Zones { std::vector<Convolve*> z; void current(int k) { for (Convolve* c : z) c->fCurrent = k; } };
// two responses for the element number e of N channels of M coefficients
template <class P> void responses(Zones& all, P prepare, Convolve* z, int n, int m, size_t bytes) {
char* data; if (posix_memalign((void**)&data, 64, 2 * bytes)) exit(3); const int e = int(all.z.size());
for (int q = 0; q < 2; q++) { std::vector<double> h(size_t(n) * m); for (int c = 0; c < n; c++) for (int k = 0; k < m; k++)
h[size_t(c) * m + k] = ((k * 7919L + (e * 100 + c + 10 * q) * 4243L) % 257 - 128) / 8192.0; if (!prepare(z, h.data(), data + q * bytes)) exit(4); }
z->fData = data; z->fCount = 2; z->fCurrent = 0; all.z.push_back(z); }
static double noise(){static unsigned s=1; s=s*1103515245u+12345u; return int(s)*0.25/2147483648.0;}
template <class D> void run(D& d, Zones& zones, int ins, int outs, int count){ static FAUSTFLOAT i[64][512], o[64][512]; FAUSTFLOAT *ip[64], *op[64];
for(int c=0;c<64;c++){ip[c]=i[c];op[c]=o[c];} int sz[]={7,1,64,3,512,165},k=0,n=0;
while(n<count){zones.current(k/3%2); int b=sz[k++%6]; for(int j=0;j<b;j++)for(int c=0;c<ins;c++)i[c][j]=FAUSTFLOAT(noise()); d.compute(b,ip,op);
for(int j=0;j<b;j++)for(int c=0;c<outs;c++){double v=o[c][j]; fwrite(&v,8,1,stdout);} n+=b;}}
"""
RESPONSES = r"""
struct Responses : public MapUI { dsp& d; Zones all; Responses(dsp& dd) : d(dd) { d.buildUserInterface(this); }
void addConvolve(const char*, const char*, int n, int m, size_t bytes, Convolve* z) override {
responses(all, [this](Convolve* zone, const double* h, void* data) { return d.prepare(zone, h, data); }, z, n, m, bytes); } };
"""
MAIN_CPP = r"""#include <cstdio>
#include "faust/dsp/dsp.h"
#include "faust/gui/MapUI.h"
#include "faust/gui/meta.h"
#include "@FILE@"
""" + LOOP + RESPONSES + "int main(){static mydsp d; d.init(44100); Responses r(d); run(d,r.all,d.getNumInputs(),d.getNumOutputs(),@COUNT@);}\n"
MAIN_C = r"""#include <cstdio>
#include <cstdlib>
#include <cmath>
#include "faust/gui/CGlue.h"
#include "faust/gui/MapUI.h"
#include "@FILE@"
""" + LOOP + """struct D{mydsp* p; void compute(int n,FAUSTFLOAT** i,FAUSTFLOAT** o){computemydsp(p,n,i,o);}};
struct Responses : public MapUI { mydsp* p; Zones all; Responses(mydsp* pp) : p(pp) { UIGlue glue; buildUIGlue(&glue, this, sizeof(FAUSTFLOAT) == 8); buildUserInterfacemydsp(p, &glue); }
#ifdef CONVOLVE
void addConvolve(const char*, const char*, int n, int m, size_t bytes, Convolve* z) override {
responses(all, [this](Convolve* zone, const double* h, void* data) { return preparemydsp(p, zone, h, data) != 0; }, z, n, m, bytes); }
#endif
};
int main(){D d{newmydsp()}; initmydsp(d.p,44100); Responses r(d.p); run(d,r.all,getNumInputsmydsp(d.p),getNumOutputsmydsp(d.p),@COUNT@);}
"""
MAIN_LIB = r"""#include <cstdio>
#include <iostream>
#include "faust/dsp/interpreter-dsp.h"
#include "faust/dsp/llvm-dsp.h"
#include "faust/gui/MapUI.h"
""" + LOOP + RESPONSES + r"""int main(int argc, char** argv){ std::string e; const char* a[]={argv[3]}; dsp* d=nullptr;
if(argv[1][0]=='i'){ auto* f=createInterpreterDSPFactoryFromFile(argv[2],1,a,e); if(f) d=f->createDSPInstance(); }
else { auto* f=createDSPFactoryFromFile(argv[2],1,a,"",e,-1); if(f) d=f->createDSPInstance(); }
if(!d){std::cerr<<e; return 1;} d->init(44100); Responses r(*d); run(*d,r.all,d->getNumInputs(),d->getNumOutputs(),atoi(argv[4])); delete d; deleteAllDSPFactories(); }
"""
WASM = r"""
const fs = require("fs"), [file, count] = [process.argv[2], +process.argv[3]], json = JSON.parse(fs.readFileSync(file + ".json"));
const module_ = new WebAssembly.Module(fs.readFileSync(file + ".wasm")), double = / -double /.test(json.compile_options), env = {};
const special = { fmod: (a, b) => a % b, remainder: (a, b) => { let q = a / b, r = Math.round(q); if (Math.abs(q % 1) == 0.5 && r % 2) r--; return a - r * b; },
  exp10: (a) => 10 ** a, exp2: (a) => 2 ** a, rint: (a) => { const r = Math.round(a); return Math.abs(a % 1) == 0.5 && r % 2 ? r - 1 : r; }, isnan: (a) => +Number.isNaN(a), isinf: (a) => +(Math.abs(a) == Infinity), copysign: (a, b) => (Object.is(b, -0) || b < 0 ? -Math.abs(a) : Math.abs(a)) };
for (const i of WebAssembly.Module.imports(module_)) { const n = i.name.replace(/^_/, "").replace(/f$/, ""), f = special[n] ?? Math[n]; if (!f) { console.error("no function " + i.name); process.exit(1); } env[i.name] = f; }
const x = new WebAssembly.Instance(module_, { env }).exports, S = double ? 8 : 4, A = double ? Float64Array : Float32Array, size = json.size;
const zones = [], find = (items) => { for (const i of items) { if (i.items) find(i.items); if (i.type == "convolve") zones.push(i); } }; find(json.ui);
const ins = +json.inputs, outs = +json.outputs, base = (size + 15) & ~15, room = zones.reduce((s, z) => s + 128 + 8 * z.channels * z.length + 2 * z.data_bytes, 0);
const need = base + 4 * (ins + outs) + 16 + (ins + outs) * 512 * S + room;
if (x.memory.buffer.byteLength < need) x.memory.grow(Math.ceil((need - x.memory.buffer.byteLength) / 65536));
const P = new Int32Array(x.memory.buffer), data = (base + 4 * (ins + outs) + 15) & ~15, at = (c) => data + c * 512 * S;
for (let c = 0; c < ins + outs; c++) P[base / 4 + c] = at(c);
x.init(0, 44100);
let free = data + (ins + outs) * 512 * S;
zones.forEach((z, e) => {
  const n = z.channels, m = z.length, coefs = (free + 63) & ~63, block = (coefs + 8 * n * m + 63) & ~63, h = new Float64Array(x.memory.buffer, coefs, n * m);
  for (let q = 0; q < 2; q++) { for (let c = 0; c < n; c++) for (let k = 0; k < m; k++) h[c * m + k] = ((k * 7919 + (e * 100 + c + 10 * q) * 4243) % 257 - 128) / 8192;
    if (!x.prepare(0, z.index, coefs, block + q * z.data_bytes)) process.exit(4); }
  P.set([0, 2, block], z.index / 4); free = block + 2 * z.data_bytes;
});
let s = 1; const noise = () => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return (s | 0) * 0.25 / 2147483648; };
const chunks = [], sizes = [7, 1, 64, 3, 512, 165];
for (let n = 0, k = 0; n < count;) { for (const z of zones) P[z.index / 4] = Math.floor(k / 3) % 2; const b = sizes[k++ % 6]; for (let j = 0; j < b; j++) for (let c = 0; c < ins; c++) new A(x.memory.buffer, at(c), 512)[j] = noise();
  x.compute(0, b, base, base + 4 * ins); const out = new Float64Array(b * outs); for (let c = 0; c < outs; c++) { const o = new A(x.memory.buffer, at(ins + c), 512); for (let j = 0; j < b; j++) out[j * outs + c] = o[j]; } chunks.push(Buffer.from(out.buffer)); n += b; }
fs.writeSync(1, Buffer.concat(chunks));
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=REPO / "build/bin/faust")
    parser.add_argument("--libfaust", type=Path, help="libfaust.a, for interp and llvm")
    parser.add_argument("--libs", default="", help="what libfaust.a is linked with")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--langs", default="cpp,c,wasm")
    parser.add_argument("--kinds", default="od,us,ds,one,il")
    parser.add_argument("--first", type=int, default=0, help="the first seed")
    parser.add_argument("--count", type=int, default=40, help="the number of random programs")
    parser.add_argument("--files", nargs="*", type=Path, default=[])
    parser.add_argument("--convolve", action="store_true", help="some functions of the random programs are convolutions")
    parser.add_argument("--single", action="store_true", help="in float instead of double")
    parser.add_argument("--options", default="", help="more options of the compiler, for the other backends")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--timeout", type=int, default=300)
    args = parser.parse_args()
    faust = args.faust.resolve()
    real, precision = ("float", "-single") if args.single else ("double", "-double")
    version = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    print(version[0], "|", version[1])
    jobs = [(f"seed {s}", s) for s in range(args.first, args.first + args.count)] + [(str(f), f) for f in args.files] + list(CASES.items())
    langs = args.langs.split(",")
    if "wasm" in langs and not shutil.which("node"):
        print("wasm is left out : no Node.js")
        langs.remove("wasm")

    with tempfile.TemporaryDirectory(prefix="faust-backend-regions-") as temp:
        temp = Path(temp)
        (temp / "run.js").write_text(WASM)
        driver = temp / "driver"
        if {"interp", "llvm"} & set(langs):
            (temp / "driver.cpp").write_text(MAIN_LIB)
            subprocess.run([args.cxx, "-std=c++17", "-O1", f"-DFAUSTFLOAT={real}", "-I", REPO / "architecture", temp / "driver.cpp",
                            args.libfaust.resolve(), *args.libs.split(), "-o", driver], check=True)

        def command(c, cwd):
            r = subprocess.run([str(x) for x in c], cwd=cwd, capture_output=True, timeout=args.timeout)
            if r.returncode:
                raise RuntimeError(f"{Path(str(c[0])).name} : {(r.stderr or r.stdout).decode(errors='replace').strip()[:300]}")
            return r.stdout

        def samples(lang, dsp, work, count):
            more = [] if lang == "ocpp" else args.options.split()
            if lang in ("interp", "llvm"):
                data = command([driver, lang, dsp, precision, count], work)
            elif lang == "wasm":
                command([faust, "-lang", "wasm", precision, *more, dsp, "-o", "w.wasm"], work)
                data = command(["node", "--stack-size=8000", temp / "run.js", "w", count], work)
            else:
                code, head = (f"{lang}.c", MAIN_C) if lang == "c" else (f"{lang}.h", MAIN_CPP)
                command([faust, "-lang", lang, precision, *more, dsp, "-o", code], work)
                (work / f"{lang}-main.cpp").write_text(head.replace("@FILE@", code).replace("@COUNT@", str(count)))
                convolve = ["-DCONVOLVE"] if "addConvolve" in (work / code).read_text() else []
                command([args.cxx, "-std=c++17", *convolve, "-O1", "-w", "-ffp-contract=off", f"-DFAUSTFLOAT={real}", "-I", REPO / "architecture",
                         "-I", work, f"{lang}-main.cpp", "-o", lang], work)
                data = command([f"./{lang}"], work)
            return struct.unpack(f"{len(data) // 8}d", data)

        def judge(job):
            name, what = job
            work = temp / name.replace("/", "_").replace(" ", "")
            work.mkdir()
            if isinstance(what, int):
                p = (convolutions if args.convolve else regions).Program(what, args.kinds.split(","))
                text, used, dsp, count = p.text(), p.used, work / "p.dsp", COUNT
                dsp.write_text(regions.PRE + regions.PRIM + (convolutions.ELEMENT if args.convolve else "") + text)
            elif isinstance(what, str):
                text, used, dsp, count = what, Counter(), work / "p.dsp", COUNT
                dsp.write_text(regions.PRE + regions.PRIM + text + "\n")
            else:
                text, used, dsp, count = "", Counter(), what.resolve(), 20 * COUNT
            results = []
            try:
                reference = samples("ocpp", dsp, work, count)
            except (RuntimeError, subprocess.TimeoutExpired) as e:
                if convolutions.TWO_RATES in str(e):
                    # an element drawn in two regions of different rates : the refusal is expected
                    return Counter({"refused, two rates": 1}), [], text
                return used, [("ocpp", f"no reference : {str(e)[:300]}")], text
            for lang in langs:
                try:
                    v = samples(lang, dsp, work, count)
                    at = regions.gap(v, reference, 3e-4 if args.single else 1e-7)
                    results.append((lang, "ok" if at is None else f"other values from the value {3 * at} on, {len(v)} values, {len(reference)} in ocpp"))
                except (RuntimeError, subprocess.TimeoutExpired) as e:
                    results.append((lang, str(e)[:400]))
            return used, results, text

        used, good, bad = Counter(), Counter(), Counter()
        with ThreadPoolExecutor(args.jobs) as pool:
            for (name, _), (kinds, results, text) in zip(jobs, pool.map(judge, jobs)):
                used += kinds
                for lang, verdict in results:
                    (good if verdict == "ok" else bad)[lang] += 1
                    if verdict != "ok":
                        print(f"FAIL {name}, {lang} : {verdict}\n     {text.strip()[:600]}")
        print(f"{len(jobs)} programs, regions " + ", ".join(f"{k} {n}" for k, n in sorted(used.items())))
        for lang in langs:
            print(f"{'PASS' if not bad[lang] else 'FAIL'} {lang} {precision} : {good[lang]} programs with the values of ocpp, {bad[lang]} without")
        return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
