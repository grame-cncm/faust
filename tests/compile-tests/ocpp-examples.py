#!/usr/bin/env python3
"""The examples of the clock regions, spectral and convolve are compiled and run.

The programs are those of examples/ whose header says "Needs '-lang ocpp'" ; -lang cpp compiles those
of the clock regions and of convolve too, and c and cpp refuse the others, of the folders ONLY_OCPP. Each one is run three
seconds on a noise, in float and in double, its buttons and boxes pressed after one second: the
samples must be finite, not all zero, and below 10. The code is compiled in C++14, as by the
faust2 scripts, and the DSP must not need more than the usual alignment. A convolve receives a response of one impulse
for each file of its label, and these files must exist. --plant checks that a silent output, an
infinite sample and a missing file are seen.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

MARK = "Needs '-lang ocpp'"
PROGRAMS = 15  # at least : an empty corpus must not pass
REFUSED_BY = ("cpp", "c")
ONLY_OCPP = ("spectral",)

MAIN = r"""
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/DecoratorUI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
// what 'new' gives before C++17, and malloc : a stricter alignment would not be respected
static_assert(alignof(mydsp) <= alignof(std::max_align_t), "the DSP needs more than the usual alignment");
struct Keys : public GenericUI {
    dsp* fDSP;
    std::vector<FAUSTFLOAT*> fKeys;
    std::vector<void*>       fBlocks;
    void addButton(const char*, FAUSTFLOAT* z) { fKeys.push_back(z); }
    void addCheckButton(const char*, FAUSTFLOAT* z) { fKeys.push_back(z); }
    void addConvolve(const char*, const char*, int channels, int length, size_t bytes, Convolve* zone)
    {
        std::vector<double> h(size_t(channels) * length, 0.0);
        for (int c = 0; c < channels; c++) h[size_t(c) * length] = 1.0;
        void* block = nullptr;
        if (posix_memalign(&block, 64, bytes) || !fDSP->prepare(zone, h.data(), block)) exit(3);
        zone->fData = block; zone->fCount = 1; zone->fCurrent = 0;
        fBlocks.push_back(block);
    }
    ~Keys() { for (void* b : fBlocks) free(b); }
};
int main()
{
    const int B = 64, SR = 48000;
    mydsp* d = new mydsp();
    d->init(SR);
    {
        Keys ui;
        ui.fDSP = d;
        d->buildUserInterface(&ui);
        std::vector<std::vector<FAUSTFLOAT>> in(d->getNumInputs(), std::vector<FAUSTFLOAT>(B)), out(d->getNumOutputs(), std::vector<FAUSTFLOAT>(B));
        std::vector<FAUSTFLOAT*> ins, outs;
        for (auto& x : in) ins.push_back(x.data());
        for (auto& x : out) outs.push_back(x.data());
        unsigned s = 1;
        double peak = 0;
        for (int t = 0; t < 3 * SR; t += B) {
            if (t >= SR) for (FAUSTFLOAT* z : ui.fKeys) *z = 1;
            for (auto& x : in) for (int i = 0; i < B; i++) { s = s * 1103515245u + 12345u; x[i] = FAUSTFLOAT(0.5 * int(s) / 2147483648.0); }
            d->compute(B, ins.data(), outs.data());
            for (auto& x : out) for (int i = 0; i < B; i++) {
                PLANT
                if (!std::isfinite(double(x[i]))) { printf("a sample is not finite at %d\n", t + i); return 1; }
                peak = std::max(peak, std::fabs(double(x[i])));
            }
        }
        delete d;
        printf("peak %.3g\n", peak);
        return (peak > 1e-4 && peak < 10) ? 0 : 1;
    }
}
"""


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--plant", action="store_true")
    args = parser.parse_args()
    faust = str(args.faust.resolve())
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    programs = sorted(p for p in (repo / "examples").rglob("*.dsp") if MARK in p.read_text(errors="replace"))
    failures = 0

    def verdict(name, problem, detail=""):
        nonlocal failures
        failures += bool(problem)
        print(f"FAIL [{name}] {problem}" if problem else f"PASS [{name}] {detail}")

    def run(work, source, precision, plant="", lang="ocpp"):
        r = subprocess.run([faust, "-lang", lang, precision, str(source), "-o", "generated.cpp"], cwd=work, env=env,
                           capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            return "faust : " + r.stderr.strip()[:300], ""
        (work / "main.cpp").write_text(MAIN.replace("PLANT", plant))
        real = "float" if precision == "-single" else "double"
        r = subprocess.run([args.cxx, "-std=c++14", "-O1", "-ffp-contract=off", f"-DFAUSTFLOAT={real}", "-I", str(repo / "architecture"),
                            "-I", ".", "main.cpp", "-o", "main"], cwd=work, capture_output=True, text=True, timeout=600)
        if r.returncode != 0:
            return "C++ : " + r.stderr.strip()[:300], ""
        r = subprocess.run(["./main"], cwd=work, capture_output=True, text=True, timeout=120)
        return ("" if r.returncode == 0 else f"code {r.returncode}, {r.stdout.strip()}"), r.stdout.strip()

    def absent(source, text):
        text = re.sub(r"//.*", "", text)
        files = [f for url in re.findall(r"\[url:\{([^}]*)\}\]", text) for f in re.findall(r"'([^']*)'", url)]
        return [f for f in files if not (source.parent / f).is_file()], len(files)

    with tempfile.TemporaryDirectory(prefix="faust-ocpp-examples-") as temp:
        work = Path(temp)
        for p in programs:
            name, text = str(p.relative_to(repo / "examples")), p.read_text()
            details = []
            only_ocpp = p.parent.name in ONLY_OCPP
            for lang, precision in [(l, r) for l in (("ocpp",) if only_ocpp else ("ocpp", "cpp")) for r in ("-single", "-double")]:
                problem, detail = run(work, p, precision, lang=lang)
                if problem:
                    problem = f"-lang {lang} : {problem}"
                    break
                details.append(f"{lang} {precision} {detail}")
            if not problem:
                gone, _ = absent(p, text)
                problem = f"missing files : {gone}" if gone else ""
            for lang in (REFUSED_BY if only_ocpp else ()):
                r = subprocess.run([faust, "-lang", lang, str(p), "-o", "other.txt"], cwd=work, env=env, capture_output=True,
                                   text=True, timeout=300)
                if not problem and (r.returncode != 1 or "ERROR" not in r.stderr):
                    problem = f"-lang {lang} : code {r.returncode}, {r.stderr.strip()[:200]} : is the header still true?"
            verdict(name, problem, ", ".join(details))
        if args.plant:
            source = repo / "examples/ondemand/euclideanRhythms.dsp"
            for what, plant in (("silence", "x[i] = 0;"), ("infinite", "if (t == 6400) x[i] = INFINITY;")):
                problem, _ = run(work, source, "-single", plant)
                verdict(f"plant {what}", "" if problem.startswith("code 1") else "not seen", problem)
            reverb = repo / "examples/convolve/convolutionReverb.dsp"
            gone, count = absent(reverb, reverb.read_text().replace("hall.wav", "hull.wav"))
            verdict("plant file", "" if gone == ["hull.wav"] and count == 3 else f"not seen : {gone}")
    if len(programs) < PROGRAMS:
        verdict("corpus", f"{len(programs)} programs, at least {PROGRAMS} expected")
    print(f"{len(programs)} programs, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
