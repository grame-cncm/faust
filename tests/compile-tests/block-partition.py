#!/usr/bin/env python3
"""The output of a program does not depend on how the host cuts the time into blocks.

A host calls compute with blocks of any length. The controls are read once per block, so the
dates at which they change are part of what the program computes ; between two changes, the
cut of the time into blocks is a choice of the host alone, and every sample must be the same.

Each program is computed five times on the same inputs (a noise), with the same changes of
its controls at the same frames : the buttons pressed at frame 0 and released at frame 960,
every slider moved at frame 5000. Every cut has a boundary at these frames, and otherwise :

- blocks of 64 frames, the reference ;
- blocks of 1 frame ;
- blocks of 127 frames ;
- a single block between two changes ;
- blocks of random length, from 0 to 300 frames.

The samples are compared bit for bit (two NaN are equal), the C++ compiler keeping every
rounding (-ffp-contract=off). The program is its own reference : no file is read. A program
that reads the length of the block (ma.BS, the foreign variable count), or that calls a
foreign function with a state (rand), depends on the cut by definition : it is left out, and
named. No other exception : a program that differs forgets where it is between two calls of
compute, or adds in an order that depends on its place in the block.

By default : the programs of the impulse suite, the examples of the clock regions, of spectral
and of convolve, and 20 random programs that nest them.

--plant clears the state of the program at each block, as if it forgot where it is : every
program with a memory must then differ, and the run fails when none does.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ARCH = r"""
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "faust/gui/Soundfile.h"

// The sound of every soundfile element : eight channels, every part a noise of its own length
static Soundfile* testSound()
{
    static Soundfile* sound = nullptr;
    if (!sound) {
        int length = 0;
        for (int p = 0; p < MAX_SOUNDFILE_PARTS; p++) length += 500 + p;
        sound = new Soundfile(8, length, MAX_SOUNDFILE_PARTS, sizeof(FAUSTFLOAT) == sizeof(double));
        for (int p = 0, at = 0; p < MAX_SOUNDFILE_PARTS; at += 500 + p, p++) {
            sound->fLength[p] = 500 + p;
            sound->fSR[p]     = 48000;
            sound->fOffset[p] = at;
        }
        std::minstd_rand noise(5);
        for (int c = 0; c < 8; c++) {
            FAUSTFLOAT* b = static_cast<FAUSTFLOAT**>(sound->fBuffers)[c];
            for (int i = 0; i < length; i++) b[i] = FAUSTFLOAT(double(noise()) / 1073741824.0 - 1.0);
        }
    }
    return sound;
}

static Soundfile* defaultsound = testSound();

<<includeIntrinsic>>
<<includeclass>>

struct Controls : public UI {
    struct Slider { FAUSTFLOAT* zone; FAUSTFLOAT init, lo, hi, step; };
    std::vector<FAUSTFLOAT*> buttons;
    std::vector<Slider>      sliders;
    void openTabBox(const char*) {}
    void openHorizontalBox(const char*) {}
    void openVerticalBox(const char*) {}
    void closeBox() {}
    void addButton(const char*, FAUSTFLOAT* z) { buttons.push_back(z); }
    void addCheckButton(const char*, FAUSTFLOAT* z) { buttons.push_back(z); }
    void slider(FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT a, FAUSTFLOAT b, FAUSTFLOAT s) { sliders.push_back({z, i, a, b, s}); }
    void addVerticalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT a, FAUSTFLOAT b, FAUSTFLOAT s) { slider(z, i, a, b, s); }
    void addHorizontalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT a, FAUSTFLOAT b, FAUSTFLOAT s) { slider(z, i, a, b, s); }
    void addNumEntry(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT a, FAUSTFLOAT b, FAUSTFLOAT s) { slider(z, i, a, b, s); }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) {}
    void addSoundfile(const char*, const char*, Soundfile** z) { *z = testSound(); }
#ifdef FAUST_CONVOLVE_STRUCT
    // two decaying noises for each convolve element
    struct Response { Convolve* zone; int channels, length; size_t bytes; };
    std::vector<Response> responses;
    void addConvolve(const char*, const char*, int channels, int length, size_t bytes, Convolve* z)
    {
        responses.push_back({z, channels, length, bytes});
    }
#endif
};

static const int                kFrames = 12000;
static const std::vector<int>   kChanges = {0, 960, 5000, kFrames};
typedef std::vector<std::vector<FAUSTFLOAT>> Channels;

static Channels render(int cut, bool plant)
{
    std::unique_ptr<mydsp> d(new mydsp());
    Controls               ui;
    d->init(48000);
    d->buildUserInterface(&ui);
#ifdef FAUST_CONVOLVE_STRUCT
    std::vector<std::vector<char>> prepared;
    for (auto& r : ui.responses) {
        prepared.emplace_back(2 * r.bytes + 64);
        char* data = prepared.back().data();
        data += (64 - reinterpret_cast<uintptr_t>(data) % 64) % 64;
        std::minstd_rand noise(11);
        for (int k = 0; k < 2; k++) {
            std::vector<double> h(size_t(r.channels) * r.length);
            for (size_t i = 0; i < h.size(); i++) {
                h[i] = (double(noise()) / 1073741824.0 - 1.0) * std::exp(-4.0 * double(i % r.length) / r.length) / std::sqrt(double(r.length));
            }
            if (!d->prepare(r.zone, h.data(), data + k * r.bytes)) { printf("a response is not prepared\n"); std::exit(3); }
        }
        r.zone->fData    = data;
        r.zone->fCount   = 2;
        r.zone->fCurrent = 0;
    }
#endif
    const int nins = d->getNumInputs(), nouts = d->getNumOutputs();
    Channels  in(nins, std::vector<FAUSTFLOAT>(kFrames)), out(nouts, std::vector<FAUSTFLOAT>(kFrames));
    std::minstd_rand noise(1), lengths(7);
    for (auto& c : in) for (auto& x : c) x = FAUSTFLOAT(double(noise()) / 1073741824.0 - 1.0);
    std::vector<FAUSTFLOAT*> ins(nins + 1), outs(nouts + 1);
    for (size_t k = 0; k + 1 < kChanges.size(); k++) {
        for (auto b : ui.buttons) *b = FAUSTFLOAT(k == 0);
        if (k == 2) {
#ifdef FAUST_CONVOLVE_STRUCT
            for (auto& r : ui.responses) r.zone->fCurrent = 1;
#endif
            std::minstd_rand moves(3);
            for (auto& s : ui.sliders) {
                const double n = s.step > 0 ? std::floor((s.hi - s.lo) / s.step + 0.5) : 0;
                const double v = s.lo + s.step * std::floor(n * (double(moves()) / 2147483647.0));
                *s.zone        = std::min(s.hi, std::max(s.lo, FAUSTFLOAT(v)));
            }
        }
        for (int at = kChanges[k]; at < kChanges[k + 1];) {
            const int left = kChanges[k + 1] - at;
            int       n    = cut > 0 ? cut : cut == 0 ? left : int(lengths() % 301);
            n              = std::min(n, left);
            for (int c = 0; c < nins; c++) ins[c] = in[c].data() + at;
            for (int c = 0; c < nouts; c++) outs[c] = out[c].data() + at;
            if (plant) d->instanceClear();
            d->compute(n, ins.data(), outs.data());
            at += n;
        }
    }
    return out;
}

int main(int argc, char*[])
{
    const bool     plant = argc > 1;
    const Channels ref   = render(64, plant);
    double         peak  = 0;
    for (auto& c : ref) for (auto x : c) if (std::isfinite(x)) peak = std::max(peak, std::fabs(double(x)));
    printf("outputs %d peak %g\n", int(ref.size()), peak);
    const char* names[] = {"1", "127", "the longest", "random"};
    const int   cuts[]  = {1, 127, 0, -1};
    for (int k = 0; k < 4; k++) {
        const Channels got = render(cuts[k], plant);
        double         worst = 0;
        int            first = kFrames, channel = 0, count = 0;
        for (size_t c = 0; c < ref.size(); c++) {
            for (int i = 0; i < kFrames; i++) {
                const FAUSTFLOAT a = ref[c][i], b = got[c][i];
                if (std::memcmp(&a, &b, sizeof(a)) == 0 || (std::isnan(a) && std::isnan(b))) continue;
                count++;
                worst = std::max(worst, std::isfinite(double(a) - double(b)) ? std::fabs(double(a) - double(b)) : HUGE_VAL);
                if (i < first) { first = i; channel = int(c); }
            }
        }
        if (count) printf("DIFF blocks of %s : %d samples, first at frame %d of output %d : %.9g instead of %.9g, worst %g\n", names[k],
                          count, first, channel, double(got[channel][first]), double(ref[channel][first]), worst);
    }
    return 0;
}
"""

ROOT    = Path(__file__).resolve().parents[2]
REGIONS = ["spectral", "convolve", "interleaved", "ondemand", "oneof", "resampling"]


def load(name):
    """the script name.py of this directory, as a module"""
    spec   = importlib.util.spec_from_file_location(name.replace("-", "_"), Path(__file__).with_name(name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", required=True)
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--dsp", nargs="*", help="programs or directories only")
    ap.add_argument("--options", action="append", help="an option set, may be repeated")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--random", type=int, metavar="N",
                    help="N programs drawn at random only : clock regions, spectral and convolve, nested")
    ap.add_argument("--first", type=int, default=0, help="the first seed of --random")
    ap.add_argument("--plant", action="store_true")
    args = ap.parse_args()
    option_sets = args.options or ["-lang cpp", "-lang cpp -double", "-lang ocpp", "-lang ocpp -double"]
    files, everything = [], not args.dsp and args.random is None
    if everything:
        args.dsp    = [ROOT / "tests/impulse-tests/dsp"] + [ROOT / "examples" / d for d in REGIONS]
        args.random = 20
    for d in args.dsp or []:
        d = Path(d)
        files += sorted(d.rglob("*.dsp")) if d.is_dir() else [d]
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "arch.cpp").write_text(ARCH)
        if args.random:
            backends = load("backend-regions")
            for seed in range(args.first, args.first + args.random):
                program = backends.convolutions.Program(seed, ["od", "us", "ds", "one", "il", "sp"])
                f       = Path(tmp) / f"seed{seed}.dsp"
                f.write_text(backends.regions.PRE + backends.regions.PRIM + backends.convolutions.ELEMENT + program.text())
                files.append(f)

        def one(job):
            k, f, options = job
            cpp, exe = Path(tmp) / f"p{k}.cpp", Path(tmp) / f"p{k}"
            try:
                r = subprocess.run([args.faust, *options.split(), "-I", str(f.parent), "-a", str(Path(tmp) / "arch.cpp"), str(f), "-o", str(cpp)],
                                   capture_output=True, text=True, timeout=300)
                if r.returncode:
                    return f, "refused", (r.stderr.splitlines() or [""])[0][:120]
                code = cpp.read_text()
                body = code[code.index("class mydsp"):] if "class mydsp" in code else code
                if re.search(r"\brand\(\)|(static_cast<\w+>|\bfloat|\bdouble|\((float|double)\)) *\(?\+?count\)", body):
                    return f, "left out", "reads the length of the block, or a foreign state"
                real = "double" if "-double" in options else "float"
                r = subprocess.run([args.cxx, "-std=c++14", "-O1", "-w", "-ffp-contract=off", f"-DFAUSTFLOAT={real}",
                                    f"-I{ROOT}/architecture", str(cpp), "-o", str(exe)], capture_output=True, text=True, timeout=600)
                if r.returncode and re.search(r"undeclared identifier '(isnanf|isinff)'", r.stderr):
                    return f, "left out", "isnanf or isinff is not declared on this platform"
                if r.returncode:
                    return f, "no C++", next((l for l in r.stderr.splitlines() if "error" in l), "")[-160:]
                r = subprocess.run([str(exe)] + (["plant"] if args.plant else []), capture_output=True, text=True, timeout=300)
                exe.unlink()
            except subprocess.TimeoutExpired:
                return f, "too long", ""
            lines = r.stdout.splitlines()
            if r.returncode or not lines:
                return f, "crash", f"exit {r.returncode}"
            silent = lines[0].endswith("peak 0")
            return f, "differs" if len(lines) > 1 else "silent" if silent else "same", " | ".join(lines[1:])

        print(subprocess.run([args.faust, "--version"], capture_output=True, text=True).stdout.splitlines()[1])
        for options in option_sets:
            with ThreadPoolExecutor(args.jobs) as pool:
                results = list(pool.map(one, [(f"{option_sets.index(options)}_{k}", f, options) for k, f in enumerate(files)]))
            count = {}
            for f, status, _ in results:
                count[status] = count.get(status, 0) + 1
            print(f"[{options}] {len(results)} programs : " + ", ".join(f"{n} {s}" for s, n in sorted(count.items())), flush=True)
            for f, status, text in results:
                if status == "refused" and "two convolve elements have the same label" in text and f.stem.startswith("seed"):
                    continue  # the random programs may use one response at two rates, which is refused
                if status not in ("same", "silent"):
                    print(f"    {status:9} {f.stem} : {text[:260]}")
            if args.plant:
                failed += count.get("differs", 0) == 0
            else:
                failed += sum(count.get(s, 0) for s in ("differs", "crash", "too long", "no C++"))
                failed += count.get("same", 0) + count.get("differs", 0) == 0
    print(f"{failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
