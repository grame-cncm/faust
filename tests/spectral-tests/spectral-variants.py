#!/usr/bin/env python3
"""Co-measure of several generated codes of the same spectral(N, R, d, P) program, and of the FFTW
reference of spectral-processes.py, in one binary, in alternation.

Each variant is a generated .cpp (name=path). The check : every variant runs 8 N + 13 B samples
from the start ; the outputs of all the variants are compared bit for bit with the first one,
and the first one with FFTW (d - 1 instants later). A difference, or the first variant farther
than -240 dB from FFTW, stops the run before the measure, with the exit code 1. The measure :
runs of 2^17 samples in blocks of B, every variant in turn, --rounds rounds, the best of each,
in ns per sample ; with --cold, the caches are swept (a buffer of 64 MiB written) before each
block, as after a sleep of the core.
"""
import argparse, os, subprocess, sys, platform, importlib.util
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument("--repo", type=Path, required=True)
ap.add_argument("--process", default="cross synthesis")
ap.add_argument("--N", type=int, default=4096)
ap.add_argument("--R", type=int, default=4)
ap.add_argument("--d", default="H/2")
ap.add_argument("--cxx", default="c++")
ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
ap.add_argument("--work", type=Path, required=True)
ap.add_argument("--rounds", type=int, default=7)
ap.add_argument("--block", type=int, default=64)
ap.add_argument("--samples", type=int, default=1 << 17)
ap.add_argument("--cpu", default="")
ap.add_argument("--cold", type=int, default=0, help="KiB written before each block (0 : none)")
ap.add_argument("variants", nargs="+", help="name=generated.cpp")
args = ap.parse_args()

T = args.repo / "tests/spectral-tests"
spec = importlib.util.spec_from_file_location("sp", T / "spectral-processes.py"); sp = importlib.util.module_from_spec(spec); spec.loader.exec_module(sp)
body, nin, pbody, state = sp.PROCESSES[args.process]
N, R = args.N, args.R
H = N // R
d = sp.delay_of(args.d, N, R)
cs = sp.constants(N, R)
w = args.work; w.mkdir(parents=True, exist_ok=True)
vs = [v.split("=", 1) for v in args.variants]
for i, (name, path) in enumerate(vs):
    src = Path(path).read_text()
    (w / f"v{i}.cpp").write_text(src)
    (w / f"tu-v{i}.cpp").write_text(f"""
#define FAUSTFLOAT double
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#define mydsp mydsp_v{i}
#define FaustSpectral FaustSpectral_v{i}
#include "v{i}.cpp"
#undef mydsp
dsp* make_v{i}() {{ auto* d = new mydsp_v{i}(); d->init(48000); return d; }}
""")
block = ("struct Reference {" + sp.REF_FFTW.split("struct Reference {", 1)[1])
block = (block.replace("NIN1", str(nin)).replace("NIN", str(nin)).replace("NOUT", "1").replace("STATE", state).replace("PBODY", pbody)
         .replace("SIZE", str(N)).replace("HOP", str(H)).replace("DELAY", str(d)))
(w / "tu-block.cpp").write_text(f"""
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstddef>
extern "C" {{
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
fftw_plan fftw_plan_dft_r2c_1d(int n, double* in, fftw_complex* out, unsigned flags);
fftw_plan fftw_plan_dft_c2r_1d(int n, fftw_complex* in, double* out, unsigned flags);
}}
{sp.cpp_constants(cs)}
{block}
void* make_block() {{ return new Channels(); }}
void compute_block(void* p, int n, const double* const* in, double* const* out) {{ ((Channels*)p)->compute(n, in, out); }}
""")
nv = len(vs)
decls = "".join(f"dsp* make_v{i}();\n" for i in range(nv))
makes = ", ".join(f"(void*)make_v{i}()" for i in range(nv))
names = ", ".join(f'"{n}"' for n, _ in vs)
(w / "main.cpp").write_text(f"""
#define FAUSTFLOAT double
#include "faust/dsp/dsp.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
{decls}
void* make_block();
void compute_block(void*, int, const double* const*, double* const*);
static double now_ns() {{ return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }}
static double input_sample(long n) {{
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}}
static const int NIN = {nin}, B = {args.block}, NV = {nv};
static const long L = 1 << 16;
std::vector<std::vector<double>> in(NIN, std::vector<double>(L));
std::vector<double> outb(B);
std::vector<char> sweep(({args.cold} > 0 ? {args.cold} : 1) * 1024);
long pos = 0;
double run(int f, void* p, long n, bool cold) {{
    double t = 0;
    for (long done = 0; done < n; done += B) {{
        const double* ins[NIN]; double* outs[1] = {{outb.data()}};
        for (int c = 0; c < NIN; c++) ins[c] = &in[c][pos];
        if (cold) {{ for (size_t i = 0; i < sweep.size(); i += 64) sweep[i]++; }}
        const double a = now_ns();
        if (f < NV) ((dsp*)p)->compute(B, (double**)ins, outs); else compute_block(p, B, ins, outs);
        t += now_ns() - a;
        pos = (pos + B) % (L - B);
    }}
    return t;
}}
int main(int argc, char** argv) {{
    for (int c = 0; c < NIN; c++) for (long n = 0; n < L; n++) in[c][n] = input_sample(n + 1000003L * c);
    const char* names[NV + 1] = {{{names}, "fftw"}};
    void* procs[NV + 1] = {{{makes}, make_block()}};
    {{
        void* fresh[NV + 1] = {{{makes}, make_block()}};
        const long n = 8L * {N} + 13 * B;
        std::vector<std::vector<double>> y(NV + 1);
        for (int f = 0; f <= NV; f++) {{ pos = 0; for (long i = 0; i < n; i += B) {{ run(f, fresh[f], B, false); y[f].insert(y[f].end(), outb.begin(), outb.end()); }} }}
        int bad = 0;
        for (int f = 1; f < NV; f++) {{
            long diffs = 0;
            for (size_t i = 0; i < y[0].size(); i++) diffs += memcmp(&y[0][i], &y[f][i], 8) != 0;
            printf("check : %s against %s : %zu samples, %ld differ\\n", names[f], names[0], y[0].size(), diffs);
            bad += diffs != 0;
        }}
        const long sh = {d} - 1; double emax = 0, ymax = 0;
        for (size_t i = sh; i < y[0].size(); i++) {{ emax = std::max(emax, std::fabs(y[0][i] - y[NV][i - sh])); ymax = std::max(ymax, std::fabs(y[NV][i - sh])); }}
        printf("check : %s against FFTW : %.1f dB\\n", names[0], 20 * std::log10(emax / ymax + 1e-300));
        if (bad || !(emax / ymax < 1e-12)) {{ printf("check failed : no measure\\n"); return 1; }}
        if (argc > 1 && !strcmp(argv[1], "check")) return 0;
    }}
    const int rounds = atoi(argv[1]);
    const bool cold = argc > 2 && atoi(argv[2]);
    const long n = {args.samples};
    std::vector<double> best(NV + 1, 1e30);
    pos = 0;
    for (int r = 0; r < rounds; r++)
        for (int f = 0; f <= NV; f++) {{
            run(f, procs[f], 4L * {N}, cold);
            best[f] = std::min(best[f], run(f, procs[f], n, cold) / n);
        }}
    for (int f = 0; f <= NV; f++) printf("%s\\t%.3f ns/sample\\t%.3f x FFTW\\t%.3f x %s\\n", names[f], best[f], best[f] / best[NV], best[f] / best[0], names[0]);
    return 0;
}}
""")
flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(T / "ftz.h"), "-I", str(args.repo / "architecture")]
fftw = "/usr/lib/x86_64-linux-gnu/libfftw3.so.3" if platform.system() == "Linux" else "/opt/local/lib/libfftw3.dylib"
objs = []
for tu in [f"tu-v{i}" for i in range(nv)] + ["tu-block", "main"]:
    r = subprocess.run([args.cxx, *flags, "-c", f"{tu}.cpp", "-o", f"{tu}.o"], cwd=w, capture_output=True, text=True, timeout=900)
    if r.returncode: sys.exit(f"{tu} : {r.stderr[:3000]}")
    objs.append(f"{tu}.o")
r = subprocess.run([args.cxx, *objs, fftw, "-o", "ab"], cwd=w, capture_output=True, text=True)
if r.returncode: sys.exit(r.stderr[:2000])
cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
print(f"# {cxxv} ; {' '.join(flags)} ; {platform.platform()} ; {args.process} N={N} R={R} d={d} B={args.block} ; {f'{args.cold} KiB swept before each block' if args.cold else 'warm'}", flush=True)
pre = ["taskset", "-c", args.cpu] if args.cpu else []
r = subprocess.run(pre + ["./ab", str(args.rounds), str(int(args.cold))], cwd=w, capture_output=True, text=True, timeout=1800)
print(r.stdout, r.stderr, flush=True)
sys.exit(r.returncode)
