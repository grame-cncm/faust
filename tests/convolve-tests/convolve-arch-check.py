#!/usr/bin/env python3
"""
The checks of the test architecture of convolve("label", N, M) : ConvolveUI and convolve_dsp
(architecture/faust/gui/ConvolveUI.h), which read the responses from files with the soundfile reader of
the configuration (libsndfile here), resample them to the rate of the host, correct their amplitude,
bring them to M coefficients and N channels, prepare them and present one menu per element.

The judges :
  file       at the rate of the file, the output is the convolution by the samples of the file,
             read here from the file : below -280 dB in double ;
  channels   a mono file gives its channel to the N channels of the element, a stereo file its own two ;
  menu       the menu of the element lists its files, and the number chosen gives the response of
             that file ;
  fade       a response longer than M is cut to M coefficients, the last 1 ms under a raised cosine ;
  missing    a file that cannot be read gives a silent response ;
  level      one file, played at 48 and at 96 kHz, gives the same level, within 0.05 dB, for the same
             signal, 64 tones from 100 Hz to 10 kHz (a single tone would judge the response at one
             frequency, in dB, where it may have a notch) : a file at 48 kHz and a file at 96 kHz, so
             that both the upsampling and the downsampling are judged ;
  duration   the duration covered is M / f_host ;
  region     in upsampling(2) at 24 kHz and in downsampling(2) at 96 kHz, a file at 48 kHz gives its own
             samples as coefficients : the output is the convolution at the rate of the region, below
             -280 dB, and the duration covered is M / 48000 ;
  interface  convolve_dsp around a polyphony : each menu is in the group of its element, with the
             metadata of the label, no convolve element reaches the user interface, and an interface
             that brings the MIDI events is still recognized by the polyphony, with the menus ;
  ratio      the rate of a region reaches ConvolveUI through a DSP, a polyphony (grouped voices or one UI
             per voice), two instances side by side and the description JSON, for its element only.

Each planted fault (a mutation of ConvolveUI.h on a copy of the architecture) must make one of the
judges fail.

  python3 convolve-arch-check.py [--faust build/bin/faust] [--cxx c++] [--plant]
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

import numpy as np

HARNESS = r"""
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
#include "faust/gui/ConvolveUI.h"
// the menus as published : the style declared, then the entry
struct MenuUI : public GenericUI {
    std::string style;
    std::vector<std::string> menus;
    void declare(FAUSTFLOAT*, const char* key, const char* val) override { if (!strcmp(key, "style")) style = val; }
    void addNumEntry(const char* label, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT max, FAUSTFLOAT) override
    {
        char b[64]; snprintf(b, sizeof b, " max %g", double(max));
        menus.push_back(std::string(label) + " " + style + b);
    }
};
// argv : directory, rate, number, input (noise, or a frequency in Hz), total, file
int main(int argc, char** argv) {
    const int sr = atoi(argv[2]); const int number = atoi(argv[3]); const std::string input = argv[4];
    const long total = atol(argv[5]);
    convolve_dsp* d = new convolve_dsp(new mydsp(), std::string(argv[1]));
    d->init(sr);
    MenuUI menus; d->buildUserInterface(&menus);
    ConvolveUI* cui = d->getConvolveUI();
    for (size_t e = 0; e < cui->getElements().size(); e++) {
        cui->setChoice(e, number);
        printf("menu %s\nduration %.9f\n", menus.menus[e].c_str(), cui->getDuration(e));
    }
    const int N = d->getNumInputs();
    std::vector<std::vector<FAUSTFLOAT>> in(N, std::vector<FAUSTFLOAT>(total)), out(N, std::vector<FAUSTFLOAT>(total));
    for (int c = 0; c < N; c++) for (long n = 0; n < total; n++) {
        if (input == "noise") {
            unsigned long s = (unsigned long)(n + 1000003L * c) * 2654435761UL + 12345UL;
            s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
            in[c][n] = FAUSTFLOAT(double((long)(s & 0xFFFFFFUL) - 0x800000L) / 8388608.0);
        } else {
            // 64 tones from 100 Hz to 10 kHz, the same signal at every rate
            double v = 0;
            for (int i = 0; i < 64; i++) {
                const double f = 100.0 * std::pow(100.0, i / 63.0);
                v += std::sin(2.0 * M_PI * f * double(n) / double(sr) + 2.4 * i);
            }
            in[c][n] = FAUSTFLOAT(v / 8.0);
        }
    }
    std::vector<FAUSTFLOAT*> ip(N), op(N);
    for (long n = 0; n < total; n += 256) {
        const int b = (int)std::min<long>(256, total - n);
        for (int c = 0; c < N; c++) { ip[c] = &in[c][n]; op[c] = &out[c][n]; }
        d->compute(b, ip.data(), op.data());
    }
    FILE* f = fopen(argv[6], "wb");
    for (int c = 0; c < N; c++) for (long i = 0; i < total; i++) { double v = (double)out[c][i]; fwrite(&v, sizeof v, 1, f); }
    fclose(f);
    delete d;
    return 0;
}
"""

RATIOS = r"""
#include <cstdio>
#include <cstring>
#include <list>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
#include "faust/gui/ConvolveUI.h"
#include "faust/gui/JSONUI.h"
#include "faust/gui/JSONUIDecoder.h"
#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/dsp-combiner.h"
std::list<GUI*> GUI::fGuiList;
ztimedmap GUI::gTimedZoneMap;
// the ratios seen by ConvolveUI, and by a user interface that gives the metadata to the next widget
static void show(const char* name, ::dsp* d)
{
    ConvolveUI c; JSONUI j; d->init(48000); d->buildUserInterface(&c); d->buildUserInterface(&j);
    printf("%s", name);
    for (const auto& e : c.getElements()) printf(" %.4f", e.fRatio);
    const std::string t = j.JSON(); int n = 0;
    for (size_t p = 0; (p = t.find("clock_ratio", p)) != std::string::npos; p++) n++;
    printf(" ; %d\n", n);
}
// the interface that brings the MIDI events : the instrument it is given, the controllers of its entries
struct MidiProbe : public GenericUI, public midi_interface {
    int fInstruments = 0, fControllers = 0;
    FAUSTFLOAT* fZone = nullptr;
    void addMidiIn(midi*) override { fInstruments++; }
    void removeMidiIn(midi*) override {}
    void declare(FAUSTFLOAT* zone, const char* key, const char*) override { if (!strcmp(key, "midi")) fZone = zone; }
    void addNumEntry(const char*, FAUSTFLOAT* zone, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { fControllers += (zone == fZone); }
};
static int count(const std::string& t, const char* what)
{
    int n = 0;
    for (size_t p = 0; (p = t.find(what, p)) != std::string::npos; p++) n++;
    return n;
}
static void interface()
{
    convolve_dsp* d = new convolve_dsp(new mydsp_poly(new mydsp(), 2, false, true));
    JSONUI j; d->buildUserInterface(&j);
    MidiProbe m; d->buildUserInterface(&m);
    const std::string t = j.JSON();
    printf("interface %d %d %d %d %d %d\n", count(t, "\"type\": \"convolve\""), count(t, "menu{"), count(t, "/Polyphonic/Voices/t/rooms/a\""),
           count(t, "ctrl 7"), m.fInstruments, m.fControllers);
    delete d;
}
int main()
{
    interface();
    show("dsp", new mydsp());
    show("poly", new mydsp_poly(new mydsp(), 2, false, true));
    show("polyvoices", new mydsp_poly(new mydsp(), 2, false, false));
    show("par", new dsp_parallelizer(new mydsp(), new mydsp()));
    // the description, whose convolve items are given an index in a memory block
    JSONUI j; mydsp m; m.buildUserInterface(&j);
    std::string t = j.JSON(); int index = 0;
    for (size_t p = 0; (p = t.find("\"data_bytes\"", p)) != std::string::npos; p += 40) t.insert(p, "\"index\": " + std::to_string(64 * index++) + ", ");
    JSONUIDecoderReal<FAUSTFLOAT, FAUSTFLOAT> decoder(t);
    std::vector<char> memory(65536);
    ConvolveUI c; decoder.buildUserInterface(&c, memory.data());
    printf("json"); for (const auto& e : c.getElements()) printf(" %.4f", e.fRatio);
    JSONUI k; decoder.buildUserInterface(&k);
    printf(" ; %d\n", int(k.JSON().find("clock_ratio") != std::string::npos));
}
"""

# (name, text of ConvolveUI.h, mutation)
PLANTS = [
    ("no amplitude correction", "const double scale = double(file_sr) / sample_rate;", "const double scale = 1.0;"),
    ("no resampling", "std::vector<double> r = convolveResample(x, file_sr, sample_rate);", "std::vector<double> r = x;"),
    ("channel 0 for every channel", "buffers[c % file_channels]", "buffers[0]"),
    ("no fade", "if (longer && k >= e.fLength - fade) {", "if (false) {"),
    ("rate of the region ignored", "e.fRatio = (r != fRatios.end()) ? r->second : 1.0;", "e.fRatio = 1.0;"),
    ("menus for every interface", "if (midi || sound) {", "if (false) {"),
    ("metadata of the label lost", "for (const auto& m : e.fMetadata) {", "for (const auto& m : decltype(e.fMetadata)()) {"),
    ("choice not written", "e.fZone->fCurrent = int(e.fChoice);", "(void)e;"),
]

RATE = 48000


def write_wav(path, rate, channels):
    """32-bit PCM : the samples of channel c are channels[c], integers"""
    data = np.stack(channels, axis=1).astype("<i4")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(len(channels))
        w.setsampwidth(4)
        w.setframerate(rate)
        w.writeframes(data.tobytes())


def response(seed, length):
    """a decaying noise, integers of 31 bits"""
    rng = np.random.default_rng(seed)
    env = np.exp(-np.arange(length) / (length / 6.0))
    return np.rint(rng.uniform(-1, 1, length) * env * (2**31 - 1) * 0.5).astype(np.int64)


def level(y, start):
    return 10 * np.log10(np.mean(y[start:] ** 2))


class Build:
    def __init__(self, args, work, name, program, arch, harness=HARNESS):
        self.dir = work / name
        self.dir.mkdir(parents=True, exist_ok=True)
        (self.dir / "t.dsp").write_text(program)
        (self.dir / "main.cpp").write_text(harness)
        r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", "t.dsp", "-o", "generated.cpp"],
                           cwd=self.dir, capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            raise RuntimeError(f"faust fails : {r.stderr.strip()[:400]}")
        b = subprocess.run([args.cxx, "-std=c++17", *args.cxxflags.split(), "-DFAUSTFLOAT=double", "-I", str(arch),
                            *args.sndfile_cflags.split(), "main.cpp", *args.sndfile_libs.split(), "-o", "main"],
                           cwd=self.dir, capture_output=True, text=True, timeout=600)
        if b.returncode != 0:
            raise RuntimeError(f"the harness does not build : {b.stderr.strip()[:800]}")

    def run(self, files, rate, number, input, total, N):
        f = self.dir / f"out-{rate}-{number}-{input}.bin"
        r = subprocess.run(["./main", str(files), str(rate), str(number), str(input), str(total), str(f)],
                           cwd=self.dir, capture_output=True, text=True, timeout=600)
        if r.returncode != 0:
            raise RuntimeError(f"the run fails ({r.returncode}) : {r.stderr.strip()[:300]}")
        lines = r.stdout.splitlines()
        return np.fromfile(f, dtype=np.float64).reshape(N, total), lines, r.stderr


def noise(total, c):
    n = np.arange(total, dtype=np.uint64) + np.uint64(1000003 * c)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    return ((s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000) / 8388608.0


def conv(x, h, total):
    n = 1 << (total + len(h)).bit_length()
    return np.fft.irfft(np.fft.rfft(x, n) * np.fft.rfft(h, n), n)[:total]


def db(err, ref):
    e = float(np.max(np.abs(err)))
    return -np.inf if e == 0 else 20 * np.log10(e / float(np.max(np.abs(ref))))


def judges(args, work, arch):
    out = []
    files = work / "files"
    files.mkdir(parents=True, exist_ok=True)
    a, b0, b1 = response(1, 20000), response(2, 15000), response(3, 15000)
    write_wav(files / "a.wav", RATE, [a])
    write_wav(files / "b.wav", RATE, [b0, b1])
    write_wav(files / "a96.wav", 2 * RATE, [response(4, 40000)])
    M, total = 48000, 60000
    p = Build(args, work, "two", f"process = convolve(\"ir[url:{{'a.wav';'b.wav';'missing.wav'}}]\", 2, {M});\n", arch)
    xs = [noise(total, c) for c in range(2)]
    # file and channels : a mono file serves both channels, a stereo file its own two
    ya, lines, _ = p.run(files, RATE, 0, "noise", total, 2)
    ea = max(db(ya[c] - conv(xs[c], a / 2.0**31, total), ya[c]) for c in range(2))
    out.append(("file", ea <= -280, f"{ea:.1f} dB"))
    yb, _, _ = p.run(files, RATE, 1, "noise", total, 2)
    eb = max(db(yb[c] - conv(xs[c], h / 2.0**31, total), yb[c]) for c, h in enumerate((b0, b1)))
    out.append(("channels", eb <= -280, f"{eb:.1f} dB"))
    menu = next((l for l in lines if l.startswith("menu ")), "")
    want = "menu ir menu{'a.wav':0;'b.wav':1;'missing.wav':2} max 2"
    out.append(("menu", menu == want and eb <= -280, menu))
    ym, _, err = p.run(files, RATE, 2, "noise", total, 2)
    out.append(("missing", bool(np.all(ym == 0)) and "missing.wav" in err, "silent" if np.all(ym == 0) else "not silent"))
    dur = next((l for l in lines if l.startswith("duration ")), "")
    out.append(("duration", abs(float(dur.split()[1]) - M / RATE) < 1e-9 if dur else False, dur))
    # fade : a response of 20000 samples cut to 1000 coefficients
    q = Build(args, work, "short", "process = convolve(\"ir[url:{'a.wav'}]\", 1, 1000);\n", arch)
    yf, _, _ = q.run(files, RATE, 0, "noise", 8000, 1)
    hf = a[:1000] / 2.0**31
    fade = RATE // 1000
    k = np.arange(1000 - fade, 1000)
    hf[1000 - fade:] *= 0.5 * (1 + np.cos(np.pi * (k - (1000 - fade) + 1) / fade))
    ef = db(yf[0] - conv(noise(8000, 0), hf, 8000), yf[0])
    out.append(("fade", ef <= -280, f"{ef:.1f} dB"))
    # level : one file at 48 and 96 kHz, a file at 48 kHz and a file at 96 kHz
    r = Build(args, work, "level", "process = convolve(\"ir[url:{'a.wav';'a96.wav'}]\", 1, 48000);\n", arch)
    worst = 0.0
    for number in (0, 1):
        l = []
        for rate in (RATE, 2 * RATE):
            y, _, _ = r.run(files, rate, number, "tones", 2 * rate, 1)
            l.append(level(y[0], rate))
        worst = max(worst, abs(l[0] - l[1]))
    out.append(("level", worst <= 0.05, f"{worst:.4f} dB"))
    # region : at the rate of the file, its samples are the coefficients
    n, h, worst, good = 20000, a / 2.0**31, -np.inf, True
    for name, box, rate in (("up", "(2, _) : upsampling", RATE // 2), ("down", "(2, _) : downsampling", 2 * RATE)):
        q = Build(args, work, name, f"process = {box}(convolve(\"ir[url:{{'a.wav'}}]\", 1, {M}));\n", arch)
        y, lines, _ = q.run(files, rate, 0, "noise", n, 1)
        x = noise(n, 0)
        if name == "up":  # the input held twice, the last output of each pair
            e = conv(np.repeat(x, 2), h, 2 * n)[1::2]
        else:  # one sample out of two, its output held
            e = np.repeat(conv(x[::2], h, n // 2), 2)
        worst = max(worst, db(y[0] - e, e))
        dur = next((l for l in lines if l.startswith("duration ")), "duration 0")
        good = good and abs(float(dur.split()[1]) - M / RATE) < 1e-9
    out.append(("region", bool(worst <= -280) and good, f"{worst:.1f} dB, duration {'ok' if good else 'wrong'}"))
    q = Build(args, work, "ratio", "process = _ <: ((2,_) : upsampling(convolve(\"v:rooms/a[midi:ctrl 7]\", 1, 200))), convolve(\"b\", 1, 100), "
              "((3,_) : downsampling(convolve(\"c\", 1, 150))) :> _*hslider(\"gain\", 0, 0, 1, 0.1);\n", arch, RATIOS)
    t = subprocess.run(["./main"], cwd=q.dir, capture_output=True, text=True, timeout=600).stdout.splitlines()
    seen = [l for l in t if l.startswith("interface")]
    t = [l for l in t if not l.startswith("interface")]
    out.append(("interface", seen == ["interface 0 3 1 1 1 1"], "ok" if seen == ["interface 0 3 1 1 1 1"] else " | ".join(seen)))
    one = "1.0000 0.3333 2.0000"
    expected = [f"dsp {one} ; 2", f"poly {one} ; 2", f"polyvoices {one} ; 2", f"par {one} {one} ; 4", f"json {one} ; 0"]
    out.append(("ratio", sorted(t) == sorted(expected), "ok" if sorted(t) == sorted(expected) else " | ".join(t)))
    return out


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O2 -ffp-contract=off")
    parser.add_argument("--sndfile-cflags", default="-I/opt/local/include")
    parser.add_argument("--sndfile-libs", default="-L/opt/local/lib -lsndfile")
    parser.add_argument("--plant", action="store_true")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    args.faust = args.faust.resolve()
    v = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    cv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()
    print(f"# {args.faust}\n# {v[1] if len(v) > 1 else v}\n# {cv[0] if cv else args.cxx} ; {args.cxxflags}")
    work = Path(tempfile.mkdtemp(prefix="convolve-arch-check-"))
    status = 0
    try:
        try:
            verdicts = judges(args, work / "main", repo / "architecture")
        except RuntimeError as err:
            verdicts = [("run", False, str(err))]
        ok = all(g for j, g, d in verdicts)
        status |= not ok
        print(f"{'PASS' if ok else 'FAIL'}  " + " ; ".join(f"{j} {'ok' if g else 'FAILS'} ({d})" for j, g, d in verdicts), flush=True)
        if args.plant and ok:
            caught = 0
            for name, old, new in PLANTS:
                arch = work / "arch"
                shutil.rmtree(arch, ignore_errors=True)
                shutil.copytree(repo / "architecture", arch)
                f = arch / "faust/gui/ConvolveUI.h"
                text = f.read_text()
                if text.count(old) != 1:
                    print(f"    plant '{name}' : its text is {text.count(old)} times, NOT PLANTED")
                    continue
                f.write_text(text.replace(old, new))
                try:
                    pv = judges(args, work / name.replace(" ", "-"), arch)
                except RuntimeError as err:
                    pv = [("run", False, str(err))]
                failed = [j for j, g, d in pv if not g]
                caught += bool(failed)
                print(f"    plant '{name}' : " + (f"caught by {', '.join(failed)}" if failed else "NOT CAUGHT"), flush=True)
            print(f"# {caught} of {len(PLANTS)} planted faults caught")
            status |= caught != len(PLANTS)
    finally:
        if args.keep:
            print(f"# kept : {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)
    sys.exit(status)


if __name__ == "__main__":
    main()
