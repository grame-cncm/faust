#!/usr/bin/env python3
"""Decomposition of the cost of spectral(N, R, d, P) : the spread form, the one-block form and the
FFTW reference of spectral-instances.py, compiled into one binary and measured in alternation.

Each form is measured whole, and with parts of its work switched off at run time (global flags
read by patched copies of the generated code) : the units of one stage of the schedule, the loop
of P, the windowed copies into the frames, the overlap-add. The cost of a part is the difference
with the whole, in the same binary and the same session. The values of the frames change when a
part is off, but no branch depends on them, and the flush to zero keeps the arithmetic at the
same speed.

A run : 2^17 samples in blocks of B (64), the clock read around the run ; rounds of every
variant in turn, the best of the rounds for each one, in ns per sample.

Then the kernel alone, hot in the cache : each stage of the one-block table run in a loop on one
frame, and FFTW r2c and c2r of N, in ns per call.
"""
import argparse, os, subprocess, sys, platform, importlib.util, math
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument("--repo", type=Path, required=True)
ap.add_argument("--faust", type=Path, required=True)
ap.add_argument("--process", default="cross synthesis")
ap.add_argument("--N", type=int, default=4096)
ap.add_argument("--R", type=int, default=4)
ap.add_argument("--d", default="H/2")
ap.add_argument("--cxx", default="c++")
ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
ap.add_argument("--work", type=Path, required=True)
ap.add_argument("--rounds", type=int, default=7)
ap.add_argument("--block", type=int, default=64)
ap.add_argument("--cpu", default="")
ap.add_argument("--build-only", action="store_true")
ap.add_argument("--paced", type=int, default=0, help="paced runs of this many blocks, the thread asleep between blocks")
ap.add_argument("--spread-cpp", type=Path, default=None, help="use this generated code for the spread form")
ap.add_argument("--oneblock-cpp", type=Path, default=None)
args = ap.parse_args()

T = args.repo / "tests/spectral-tests"
spec = importlib.util.spec_from_file_location("sp", T / "spectral-processes.py"); sp = importlib.util.module_from_spec(spec); spec.loader.exec_module(sp)
body, nin, pbody, state = sp.PROCESSES[args.process]
N, R = args.N, args.R
H = N // R
d = sp.delay_of(args.d, N, R)
cs = sp.constants(N, R)
w = args.work; w.mkdir(parents=True, exist_ok=True)
env = dict(os.environ); env.setdefault("FAUST_LIB_PATH", str(args.repo / "libraries"))
(w / "p.dsp").write_text(sp.faust_text(N, R, d, body, cs, 1))
ver = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout
commit = next((l for l in ver.splitlines() if l.startswith("Source commit")), "?")

def gen(out, extra):
    e = dict(env); e.update(extra)
    r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", "p.dsp", "-o", out], cwd=w, env=e, capture_output=True, text=True, timeout=600)
    if r.returncode: sys.exit(r.stderr)

if args.spread_cpp: (w / "spread-gen.cpp").write_text(args.spread_cpp.read_text())
else: gen("spread-gen.cpp", {})
if args.oneblock_cpp: (w / "oneblock-gen.cpp").write_text(args.oneblock_cpp.read_text())
else: gen("oneblock-gen.cpp", {"FAUST_OPT": "FAUST_SPECTRAL_ONE_BLOCK"})

def patch(src):
    reps = [
        ("for (int e = e0; e < e1; e++) unit(", "for (int e = e0; e < e1; e++) if (!((gSkipStage >> eStage[e]) & 1)) unit("),
        ("void fSpec0Loop0(int slot, int iSpecI, int iSpecO) {", "void fSpec0Loop0(int slot, int iSpecI, int iSpecO) { if (gSkipLoop) return;"),
        ("            if (r < N) {\n                const int q0", "            if (r < N && !gSkipCopy) {\n                const int q0"),
        ("                if (slot < nPost) run(postStart[slot], postStart[slot + 1], fr, fi);",
         "                if (slot < nPost) run(postStart[slot], postStart[slot + 1], fr, fi);\n                if (gSkipOla) continue;"),
        ("class mydsp : public dsp {\n  private:", "class mydsp : public dsp {\n  public:"),
    ]
    for a, b in reps:
        if src.count(a) != 1: sys.exit(f"patch point not found once : {a[:60]!r} ({src.count(a)})")
        src = src.replace(a, b)
    return src

for f in ("spread", "oneblock"):
    src = patch((w / f"{f}-gen.cpp").read_text())
    (w / f"{f}-p.cpp").write_text(src)
    (w / f"tu-{f}.cpp").write_text(f"""
#define FAUSTFLOAT double
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include <chrono>
extern int gSkipStage, gSkipLoop, gSkipCopy, gSkipOla;
#define mydsp mydsp_{f}
#include "{f}-p.cpp"
#undef mydsp
dsp* make_{f}() {{ auto* d = new mydsp_{f}(); d->init(48000); return d; }}
// the stages of the one-block table, hot : each stage s run in a loop on the first input frame
static double nowk() {{ return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }}
int nstages_{f}(dsp* p) {{ return ((mydsp_{f}*)p)->fSpec0Table()[0]; }}
int stagekind_{f}(dsp* p, int s) {{ return ((mydsp_{f}*)p)->fSpec0.sKind[s]; }}
int stageq_{f}(dsp* p, int s) {{ return ((mydsp_{f}*)p)->fSpec0.sQ[s]; }}
double kernel_{f}(dsp* p, int s, int reps) {{
    mydsp_{f}* m = (mydsp_{f}*)p; auto& F = m->fSpec0;
    const int ne = F.preStart[F.nPre] > F.postStart[F.nPost] ? F.preStart[F.nPre] : F.postStart[F.nPost];
    double best = 1e30;
    for (int round = 0; round < 5; round++) {{
        const double a = nowk();
        for (int r = 0; r < reps; r++)
            for (int e = 0; e < ne; e++) if (F.eStage[e] == s) F.unit(s, F.eB0[e], F.eB1[e], F.eK0[e], F.eK1[e], m->fSpecIn0R, m->fSpecIn0I);
        best = std::min(best, (nowk() - a) / reps);
    }}
    return best;
}}
""")

block = ("struct Reference {" + sp.REF_FFTW.split("struct Reference {", 1)[1])
reps = [("fftw_execute(pf[c]);", "if (!gSkipFFT) fftw_execute(pf[c]);"), ("fftw_execute(pb);", "if (!gSkipFFT) fftw_execute(pb);"),
        ("P(zr, zi, 2);", "if (!gSkipLoop) P(zr, zi, 2);"),
        ("for (int k = 0; k < N; k++) x[c][k] = hist", "if (!gSkipCopy) for (int k = 0; k < N; k++) x[c][k] = hist"),
        ("for (int j = 0; j < N; j++) acc[", "if (!gSkipOla) for (int j = 0; j < N; j++) acc[")]
for a, b in reps:
    if block.count(a) != 1: sys.exit(f"patch point not found : {a}")
    block = block.replace(a, b)
block = (block.replace("NIN1", str(nin)).replace("NIN", str(nin)).replace("NOUT", "1").replace("STATE", state).replace("PBODY", pbody)
         .replace("SIZE", str(N)).replace("HOP", str(H)).replace("DELAY", str(d)))
(w / "tu-block.cpp").write_text(f"""
#include <cmath>
#include <cstdlib>
#include <cstddef>
#include <chrono>
#include <algorithm>
extern int gSkipFFT, gSkipLoop, gSkipCopy, gSkipOla;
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
static double nowk() {{ return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }}
double kernel_fftw(void* p, int which, int reps) {{
    Reference& r = ((Channels*)p)->r[0];
    double best = 1e30;
    for (int round = 0; round < 5; round++) {{
        const double a = nowk();
        for (int i = 0; i < reps; i++) fftw_execute(which == 0 ? r.pf[0] : r.pb);
        best = std::min(best, (nowk() - a) / reps);
    }}
    return best;
}}
""")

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
#include <string>
#include <thread>
int gSkipStage = 0, gSkipLoop = 0, gSkipCopy = 0, gSkipOla = 0, gSkipFFT = 0;
dsp* make_spread(); dsp* make_oneblock(); void* make_block();
void compute_block(void*, int, const double* const*, double* const*);
double kernel_spread(dsp*, int, int); double kernel_oneblock(dsp*, int, int); double kernel_fftw(void*, int, int);
int nstages_oneblock(dsp*); int stagekind_oneblock(dsp*, int); int stageq_oneblock(dsp*, int);
static double now_ns() {{ return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }}
static double input_sample(long n) {{
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}}
static const int NIN = {nin}, B = {args.block};
static const long L = 1 << 16;
std::vector<std::vector<double>> in(NIN, std::vector<double>(L));
std::vector<double> outb(B);
long pos = 0;
// a run of n samples of the form f : 0 spread, 1 oneblock, 2 block
void run(int f, void* p, long n) {{
    for (long done = 0; done < n; done += B) {{
        const double* ins[NIN]; double* outs[1] = {{outb.data()}};
        for (int c = 0; c < NIN; c++) ins[c] = &in[c][pos];
        if (f < 2) ((dsp*)p)->compute(B, (double**)ins, outs); else compute_block(p, B, ins, outs);
        pos = (pos + B) % (L - B);
    }}
}}
struct Var {{ std::string name; int form; int stage, loop, copy, ola, fft; double best; }};
int main(int argc, char** argv) {{
    for (int c = 0; c < NIN; c++) for (long n = 0; n < L; n++) in[c][n] = input_sample(n + 1000003L * c);
    if (argc > 1 && !strcmp(argv[1], "check")) {{
        // the outputs of the three forms over 8 N samples, from the start
        dsp* s = make_spread(); dsp* o = make_oneblock(); void* b = make_block();
        const long n = 8L * {N} + 13 * B;
        std::vector<double> ys, yo, yb;
        pos = 0; for (long i = 0; i < n; i += B) {{ run(0, s, B); ys.insert(ys.end(), outb.begin(), outb.end()); }}
        pos = 0; for (long i = 0; i < n; i += B) {{ run(1, o, B); yo.insert(yo.end(), outb.begin(), outb.end()); }}
        pos = 0; for (long i = 0; i < n; i += B) {{ run(2, b, B); yb.insert(yb.end(), outb.begin(), outb.end()); }}
        long same = 0, diffs = 0; double emax = 0, ymax = 0;
        const long sh = {d} - 1;
        for (size_t i = 0; i < ys.size(); i++) {{ if (memcmp(&ys[i], &yo[i], 8) == 0) same++; else diffs++; }}
        for (size_t i = sh; i < ys.size(); i++) {{ emax = std::max(emax, std::fabs(ys[i] - yb[i - sh])); ymax = std::max(ymax, std::fabs(yb[i - sh])); }}
        printf("check : spread vs oneblock %ld samples identical, %ld differ ; spread vs FFTW %.1f dB (max %.3g)\\n", same, diffs, 20 * std::log10(emax / ymax + 1e-300), ymax);
        return diffs != 0 || !(emax / ymax < 1e-12);
    }}
    const int rounds = argc > 1 ? atoi(argv[1]) : 7;
    const long paced = argc > 2 ? atol(argv[2]) : 0;  // the number of paced blocks per run, 0 : unpaced
    const long n = 1L << 17;
    dsp* sf = make_spread(); dsp* of = make_oneblock(); void* bf = make_block();
    void* procs[3] = {{sf, of, bf}};
    const int ns = nstages_oneblock(of);
    std::vector<Var> vs;
    const char* fn[3] = {{"spread", "oneblock", "fftw"}};
    for (int f = 0; f < 3; f++) {{
        vs.push_back({{std::string(fn[f]) + " whole", f, 0, 0, 0, 0, 0, 1e30}});
        vs.push_back({{std::string(fn[f]) + " -P loop", f, 0, 1, 0, 0, 0, 1e30}});
        vs.push_back({{std::string(fn[f]) + " -copy", f, 0, 0, 1, 0, 0, 1e30}});
        vs.push_back({{std::string(fn[f]) + " -ola", f, 0, 0, 0, 1, 0, 1e30}});
        if (f < 2) {{
            vs.push_back({{std::string(fn[f]) + " -all transforms", f, (1 << ns) - 1, 0, 0, 0, 0, 1e30}});
            vs.push_back({{std::string(fn[f]) + " -everything", f, (1 << ns) - 1, 1, 1, 1, 0, 1e30}});
            for (int s = 0; s < ns; s++) {{
                char b[64]; snprintf(b, 64, " -stage %d (kind %d, Q %d)", s, stagekind_oneblock(of, s), stageq_oneblock(of, s));
                vs.push_back({{std::string(fn[f]) + b, f, 1 << s, 0, 0, 0, 0, 1e30}});
            }}
        }} else {{
            vs.push_back({{"fftw -fft", 2, 0, 0, 0, 0, 1, 1e30}});
            vs.push_back({{"fftw -everything", 2, 0, 1, 1, 1, 1, 1e30}});
        }}
    }}
    for (int r = 0; r < rounds; r++) {{
        for (auto& v : vs) {{
            gSkipStage = v.stage; gSkipLoop = v.loop; gSkipCopy = v.copy; gSkipOla = v.ola; gSkipFFT = v.fft;
            run(v.form, procs[v.form], 4L * {N});  // settle
            if (paced) {{
                // a block every B / 48000 s, the thread asleep until its date : the time of compute
                // only, summed over the blocks, the best mean of the rounds
                double t = 0;
                auto next = std::chrono::steady_clock::now();
                const long nb = paced;
                for (long b = 0; b < nb; b++) {{
                    next += std::chrono::nanoseconds((long)(B * 1e9 / 48000));
                    std::this_thread::sleep_until(next);
                    const double a = now_ns();
                    run(v.form, procs[v.form], B);
                    t += now_ns() - a;
                }}
                v.best = std::min(v.best, t / (nb * B));
            }} else {{
                const double a = now_ns();
                run(v.form, procs[v.form], n);
                v.best = std::min(v.best, (now_ns() - a) / n);
            }}
        }}
    }}
    gSkipStage = gSkipLoop = gSkipCopy = gSkipOla = gSkipFFT = 0;
    for (auto& v : vs) printf("%s\\t%.3f\\n", v.name.c_str(), v.best);
    // the kernel, hot : ns per call of each stage of the one-block table, FFTW r2c and c2r
    const int reps = std::max(20, (int)(4000000 / {N}));
    for (int s = 0; s < ns; s++) printf("kernel stage %d kind %d Q %d\\t%.1f ns\\n", s, stagekind_oneblock(of, s), stageq_oneblock(of, s), kernel_oneblock(of, s, reps));
    printf("kernel fftw r2c\\t%.1f ns\\nkernel fftw c2r\\t%.1f ns\\n", kernel_fftw(bf, 0, reps), kernel_fftw(bf, 1, reps));
    return 0;
}}
""")

flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(T / "ftz.h"), "-I", str(args.repo / "architecture")]
fftw = "/usr/lib/x86_64-linux-gnu/libfftw3.so.3" if platform.system() == "Linux" else "/opt/local/lib/libfftw3.dylib"
objs = []
for tu in ("tu-spread", "tu-oneblock", "tu-block", "main"):
    r = subprocess.run([args.cxx, *flags, "-c", f"{tu}.cpp", "-o", f"{tu}.o"], cwd=w, capture_output=True, text=True, timeout=900)
    if r.returncode: sys.exit(f"{tu} : {r.stderr[:2000]}")
    objs.append(f"{tu}.o")
r = subprocess.run([args.cxx, *objs, fftw, "-o", "decomp"], cwd=w, capture_output=True, text=True)
if r.returncode: sys.exit(r.stderr[:2000])
cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
print(f"# faust {args.faust} : {commit} ; {cxxv} ; {' '.join(flags)} ; {platform.platform()} ; {args.process} N={N} R={R} d={d} B={args.block} ; {'paced, ' + str(args.paced) + ' blocks per run' if args.paced else 'unpaced'}", flush=True)
if args.build_only: sys.exit(0)
pre = ["taskset", "-c", args.cpu] if args.cpu else []
r = subprocess.run(pre + ["./decomp", "check"], cwd=w, capture_output=True, text=True, timeout=600)
print(r.stdout.strip(), r.stderr.strip(), flush=True)
if r.returncode: sys.exit("check failed")
r = subprocess.run(pre + ["./decomp", str(args.rounds), str(args.paced)], cwd=w, capture_output=True, text=True, timeout=1800)
print(r.stdout, r.stderr)
