#!/usr/bin/env python3
"""The code of a clock region, executed.

The scalar code of -lang ocpp compiles the region of an ondemand : the body of an
'if' guarded by the clock, an exit that keeps the last value computed, delay lines
and a count of instants that advance with the clock. This test compiles small
programs, runs them, and compares their samples with a model of each program,
written here as the loop that the calculus describes. The cadences are computed by
the programs themselves, so that a run needs no input ; the samples are computed
by blocks of several sizes, a state being kept from a call of compute to the next.

The corpus of tests/impulse-tests (Make.od) checks the regions on real programs,
wrapped in one region. The programs here are the cases it does not reach : a
region in a region, a path that leaves a region and comes back in the same instant,
an exit delayed outside, a signal of the outside delayed inside, a long delay ;
interleaved(n, m, C), that gives to C the samples of a frame and unrolls its results ;
upsampling(C)(N), a loop over the N instants of C in a sample, and downsampling(C)(N),
with the sampling rate that each one sees.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

N = 240  # samples of a run

HARNESS = r"""
#include <cstdio>
#include <map>
#include <string>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
struct RUI : public UI {
    std::map<std::string, FAUSTFLOAT*> z;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addCheckButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addVerticalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addNumEntry(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
int main() {
    mydsp d; RUI ui; d.init(44100); d.buildUserInterface(&ui);
    // blocks of several sizes : the state of a region is kept between two calls
    const int blocks[] = {7, 1, 64, 3, 165};
    FAUSTFLOAT out[256]; FAUSTFLOAT* op[1] = {out};
    int done = 0;
    for (int b : blocks) {
        // a button, when the program has one : pressed for the block that starts at the sample 72
        if (ui.z.count("go")) { *ui.z["go"] = (done == 72) ? 1 : 0; }
        d.compute(b, nullptr, op);
        for (int i = 0; i < b; i++) { printf("%.6f\n", (double)out[i]); }
        done += b;
    }
    return 0;
}
"""

PRELUDE = "ramp = +(1)~_; every(n) = (ramp % n) == 0;\n"


# -- the models : each one is the loop that the calculus describes ----------------------


def every(n, t):
    """every(n) at the sample t, counted from 0 : ramp is t + 1"""
    return (t + 1) % n == 0


def model_hold():
    # ondemand(ramp)(every(3))
    r, out = 0, []
    for t in range(N):
        if every(3, t):
            r += 1
        out.append(r)
    return out


def model_detour():
    # ondemand(ramp)(h) : (+ ~ *(0.5)) : ondemand(+ ~ _)(h), h = every(2)
    a = f = b = u = v = 0
    out = []
    for t in range(N):
        h = every(2, t)
        if h:
            a += 1
            u = a
        f = u + 0.5 * f  # the filter runs at each sample, between the two zones
        if h:
            b += f
            v = b
        out.append(v)
    return out


def model_nested():
    # ondemand(ondemand(ramp)(every(2)) : @(3))(every(3))
    # the cadence of the inner region is computed in the outer one : its own ramp
    # counts the instants of the outer region
    inner_ramp = a = u_inner = u = 0
    line = [0, 0, 0, 0]  # the exit of the inner region, delayed in the outer one
    out = []
    for t in range(N):
        if every(3, t):
            inner_ramp += 1
            if inner_ramp % 2 == 0:
                a += 1
                u_inner = a
            line = [u_inner] + line[:3]
            u = line[3]
        out.append(u)
    return out


def model_view():
    # ramp : ondemand(\(x).(x + x@2))(every(3)) : x@2 is x two instants of the region ago
    seen, u, out = [], 0, []
    for t in range(N):
        x = t + 1
        if every(3, t):
            seen.append(x)
            u = x + (seen[-3] if len(seen) >= 3 else 0)
        out.append(u)
    return out


def model_ring():
    # ramp : ondemand(@(100))(every(2)) : a delay line that is a ring, on the clock of the region
    seen, u, out = [], 0, []
    for t in range(N):
        x = t + 1
        if every(2, t):
            seen.append(x)
            u = seen[-101] if len(seen) >= 101 else 0
        out.append(u)
    return out


def model_through():
    # y letrec { 'y = ondemand(+(1))(every(3), y); } : a recursion through the boundary
    y1, u, out = 0, 0, []
    for t in range(N):
        if every(3, t):
            u = y1 + 1
        out.append(u)
        y1 = u  # the state of the recursion is outside the region
    return out


def model_nested_recursions(runs, inner=lambda s: s):
    # ramp : (+ : region(+ ~ *(0.5))) ~ *(0.1) : a recursion outside the region, another
    # inside it, that read each other ; runs(t) is the number of instants of the region in
    # the sample t (2 for an upsampling by 2, 0 or 1 for an ondemand or a downsampling)
    s = v = 0.0
    out = []
    for t in range(N):
        x = (t + 1) + 0.1 * v  # the outer recursion reads the exit at the previous sample
        for _ in range(runs(t)):
            s = x + 0.5 * inner(s)  # the inner recursion advances at each instant of the region
            v = s
        out.append(v)
    return out


def model_toggle():
    # ondemand(ramp)((1-_)~_) : the toggle is 1 at the even samples, the region counts them
    r, out = 0, []
    for t in range(N):
        if t % 2 == 0:
            r += 1
        out.append(r)
    return out


def model_two_clocks():
    # ondemand(ramp)(every(2)) + ondemand(ramp)(every(3)) : the same circuit under two clocks
    a = b = 0
    out = []
    for t in range(N):
        if every(2, t):
            a += 1
        if every(3, t):
            b += 1
        out.append(a + b)
    return out


def model_button():
    # ondemand(ramp)(button("go")) : a real demand, converted to an integer ; the button is
    # pressed for the block that starts at the sample 72, the samples 72 to 74 (see the harness)
    r, out, done = 0, [], 0
    for b in (7, 1, 64, 3, 165):
        pressed = done == 72
        for _ in range(b):
            if pressed:
                r += 1
            out.append(r)
        done += b
    return out


def frames(k, xs, body, n=N):
    """interleaved(len(xs), m, C) over n instants : C receives, once per frame of k instants, the k
    samples of each input, and gives k results per output ; the result j of the last frame
    is read at the instants t such that (t + 1) mod k = j. xs[i](t) is the input i at the
    instant t ; body(frame) gives the list of the k*m results, frame being the k samples of
    the first input, then those of the second."""
    held, outs = None, []
    for t in range(n):
        if t % k == k - 1:
            held = body([x(u) for x in xs for u in range(t - k + 1, t + 1)])
        m = (len(held) // k) if held else 1
        outs.append([held[b * k + (t + 1) % k] if held else 0 for b in range(m)])
    return outs


def ramp(t):
    return t + 1


def model_frame_identity():
    # ramp : interleaved(1, 1, par(i, 4, _)) : a latency of 3 instants
    return [o[0] for o in frames(4, [ramp], lambda f: f)]


def model_frame_reversed():
    # ramp : interleaved(1, 1, route(4, 4, (1,4), (2,3), (3,2), (4,1))) : each frame is reversed
    return [o[0] for o in frames(4, [ramp], lambda f: f[::-1])]


def model_frame_two_inputs():
    # (ramp, ramp*10) : interleaved(2, 1, (+, +)) : the two samples of the first input, then those of the second
    return [o[0] for o in frames(2, [ramp, lambda t: 10 * ramp(t)], lambda f: [f[0] + f[1], f[2] + f[3]])]


def model_frame_state():
    # ramp : interleaved(1, 1, (+ : + ~ _ <: _, _)) : the body runs once per frame, and keeps a state
    state = [0]

    def body(f):
        state[0] += f[0] + f[1]
        return [state[0], state[0]]

    return [o[0] for o in frames(2, [ramp], body)]


def model_frame_in_region():
    # ramp : ondemand(interleaved(1, 1, par(i, 2, _)))(every(2)) : the frames count the instants of the region
    seen, u, out = [], 0, []
    for t in range(N):
        if every(2, t):
            seen.append(t + 1)
            inner = frames(2, [lambda i: seen[i]], lambda f: f, n=len(seen))
            u = inner[-1][0]
        out.append(u)
    return out


def model_region_in_frame():
    # ramp : interleaved(1, 1, \(a0, a1).(ondemand(*(2))(a0 > 6, a1), a1)) : a region in the body of a
    # frame. The body receives the two samples a0, a1 of a frame ; its region runs when a0 > 6
    u = [0]

    def body(f):
        # the first result is the exit of the region : it is kept when a0 <= 6
        if f[0] > 6:
            u[0] = f[1] * 2
        return [u[0], f[1]]

    return [o[0] for o in frames(2, [ramp], body)]


def model_up_state():
    # ramp : upsampling(+ ~ *(0.5))(3) : the body runs three times per sample, on its input held
    state, out = 0.0, []
    for t in range(N):
        for _ in range(3):
            state = (t + 1) + 0.5 * state
        out.append(state)
    return out


def model_up_view():
    # ramp : upsampling(\(x).(x + x@2))(2) : x@2 is x two instants of the region ago, one sample
    seen, out = [], []
    for t in range(N):
        for _ in range(2):
            seen.append(t + 1)
            u = seen[-1] + (seen[-3] if len(seen) >= 3 else 0)
        out.append(u)
    return out


def model_down():
    # ramp : downsampling(_ <: _, mem : +)(3) : the body runs at the samples 0, 3, 6...
    seen, u, out = [], 0, []
    for t in range(N):
        if t % 3 == 0:
            seen.append(t + 1)
            u = seen[-1] + (seen[-2] if len(seen) >= 2 else 0)
        out.append(u)
    return out


def model_rate_seen():
    # upsampling(SR)(2) + downsampling(SR)(4) : twice the rate of the run, and a quarter of it
    return [44100 * 2 + 44100 / 4] * N


def model_region_in_up():
    # upsampling(ondemand(ramp)(every(3)))(2) : the demand counts the instants of the upsampling
    n, r, out = 0, 0, []
    for t in range(N):
        for _ in range(2):
            if every(3, n):
                r += 1
            n += 1
        out.append(r)
    return out


def model_up_in_region():
    # ondemand(upsampling(ramp)(3))(every(2)) : three instants each time the region runs
    r, out = 0, []
    for t in range(N):
        if every(2, t):
            r += 3
        out.append(r)
    return out


def model_down_in_up():
    # ramp : upsampling(downsampling(+ ~ _)(2))(2) : the body runs once per sample
    acc, out = 0, []
    for t in range(N):
        acc += t + 1
        out.append(acc)
    return out


def model_up_detour():
    # upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(+ ~ _)(2) : two loops for one clock, the
    # first one over before the filter of the parent, the second one after it
    a = f = b = 0
    out = []
    for t in range(N):
        for _ in range(2):
            a += 1
        f = a + 0.5 * f
        for _ in range(2):
            b += f
        out.append(b)
    return out


def model_up_carried():
    # upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(+(ramp) : + ~ _)(2) : the two regions have
    # the same clock, and their two ramps are one signal. The second loop reads it at each of
    # its sub-instants, when the first loop is over.
    a = f = acc = 0
    out = []
    for t in range(N):
        ramps = []
        for _ in range(2):
            a += 1
            ramps.append(a)
        f = a + 0.5 * f
        for r in ramps:
            acc += f + r
        out.append(acc)
    return out


def model_up_past():
    # upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(\\(f).(ramp@(1 + (f > 100))))(2) : each region
    # has its own ramp, on its own clock ; the second one reads the past of its ramp, one or two
    # of its instants ago, the delay being read on the filter of the parent
    a = f = 0
    out = []
    for t in range(N):
        a += 2
        f = a + 0.5 * f
        d = 1 + (1 if f > 100 else 0)
        n = 2 * t + 1  # the last instant of the second region in this sample
        out.append(n + 1 - d if n - d >= 0 else 0)
    return out


import math

TABULATED = """
coef(k) = exp(-2*3.141592653589793*100*(k+1)/fconstant(int fSamplingFreq, <math.h>));
coefTable(i) = rdtable(16, coef((+(1)~_) - 1), i);
lowpass(c) = *(1-c) : + ~ *(c);
impulse = 1 - 1';
"""


def model_costly_outside():
    # a costly value of the outside, read by an upsampling after its first computation : the
    # loop of the region stays in one piece
    r, line, out = 0, [0.0, 0.0, 0.0], []
    for t in range(N):
        s = math.sin(t + 1)
        for _ in range(2):
            r += 1
            line = [r + (s + s * s) * (r % 3)] + line[:2]
        out.append(line[2])
    return out


def model_smoothed_demand():
    # the demand reads a smoothed control : the gain of the smoother joins its input, in the
    # demand as elsewhere
    y, z, out = 0.0, 0.0, []
    for t in range(N):
        y = 0.5 + 0.9 * y
        if y > 3:
            z = (t + 1) + 0.5 * z
        out.append(z)
    return out


def model_region_in_table():
    # the generator of a table has a region : the content is computed on the clock of the samples,
    # from the instant 0, before the run
    acc, content = 0, []
    for t in range(64):
        if (t + 1) % 3 == 0:
            acc += t + 1
        content.append(acc)
    return [content[t % 64] for t in range(N)]


def model_view_in_sum():
    # the past of a filter of the outside, read by a sum of two taps whose gain is factored : the
    # line belongs to the clock of the region
    y, p, q, out = 0.0, [], [], []
    for t in range(N):
        y = 0.25 * (t + 1) + 0.5 * y
        if (t + 1) % 2 == 0:
            p.append(y)
            q.append((p[-6] if len(p) > 5 else 0.0) - (p[-3] if len(p) > 2 else 0.0))
        out.append(q[-7] if len(q) > 6 else 0.0)
    return out


def model_tabulated():
    # impulse : upsampling(lowpass(coefTable(9)))(2) : the coefficient of a lowpass of cutoff
    # 1000 Hz, read in a table filled by its generator. A table gives the first instants of
    # a signal ; its generator sees the sampling rate of the region where it is written, 88200
    # Hz here, as the filter does : the tabulation does not change the program.
    c = math.exp(-2 * math.pi * 1000 / 88200)
    y, out = 0.0, []
    for t in range(N):
        x = 1.0 if t == 0 else 0.0  # the input of the region is held over its two instants
        for _ in range(2):
            y = (1 - c) * x + c * y
        out.append(y)
    return out


def model_zero():
    return [0.0] * N


PROGRAMS = [
    ("the exit keeps the last value", "process = ondemand(ramp)(every(3));", model_hold),
    ("a path that leaves the region and comes back", "h = every(2); process = ondemand(ramp)(h) : (+ ~ *(0.5)) : ondemand(+ ~ _)(h);", model_detour),
    ("a region in a region, its exit delayed", "process = ondemand(ondemand(ramp)(every(2)) : @(3))(every(3));", model_nested),
    ("a signal of the outside delayed inside", "process = ramp : ondemand(\\(x).(x + x@2))(every(3));", model_view),
    ("a long delay in a region", "process = ramp : ondemand(@(100))(every(2));", model_ring),
    ("a recursion through the boundary", "process = y letrec { 'y = ondemand(+(1))(every(3), y); };", model_through),
    ("two recursions that read each other through an upsampling", "process = ramp : (+ : upsampling(+ ~ *(0.5))(2)) ~ *(0.1);",
     lambda: model_nested_recursions(lambda t: 2)),
    ("two recursions that read each other through an upsampling, the inner one not linear",
     "process = ramp : (+ : upsampling(+ ~ (sin : *(0.5)))(2)) ~ *(0.1);",
     lambda: model_nested_recursions(lambda t: 2, math.sin)),
    ("two recursions that read each other through an ondemand", "process = ramp : (+ : ondemand(+ ~ *(0.5))(every(2))) ~ *(0.1);",
     lambda: model_nested_recursions(lambda t: 1 if every(2, t) else 0)),
    ("two recursions that read each other through a downsampling", "process = ramp : (+ : downsampling(+ ~ *(0.5))(2)) ~ *(0.1);",
     lambda: model_nested_recursions(lambda t: 1 if t % 2 == 0 else 0)),
    ("the same circuit under two clocks", "process = ondemand(ramp)(every(2)) + ondemand(ramp)(every(3));", model_two_clocks),
    ("a toggle as a demand, proved in [0, 1]", "process = ondemand(ramp)((1-_)~_);", model_toggle),
    ("a button as a demand", 'process = ondemand(ramp)(button("go"));', model_button),
    ("frames, given back as they are", "process = ramp : interleaved(1, 1, par(i, 4, _));", model_frame_identity),
    ("frames reversed", "process = ramp : interleaved(1, 1, route(4, 4, (1,4), (2,3), (3,2), (4,1)));", model_frame_reversed),
    ("frames of two inputs", "process = ramp, ramp*10 : interleaved(2, 1, (+, +));", model_frame_two_inputs),
    ("a state in the body of a frame", "process = ramp : interleaved(1, 1, (+ : + ~ _ <: _, _));", model_frame_state),
    ("frames in a region", "process = ramp : ondemand(interleaved(1, 1, par(i, 2, _)))(every(2));", model_frame_in_region),
    ("an upsampling, a state in its body", "process = ramp : upsampling(+ ~ *(0.5))(3);", model_up_state),
    ("an upsampling, a signal of the outside delayed inside", "process = ramp : upsampling(\\(x).(x + x@2))(2);", model_up_view),
    ("a downsampling", "process = ramp : downsampling(_ <: _, mem : +)(3);", model_down),
    ("the sampling rate seen", "SR = fconstant(int fSamplingFreq, <math.h>); process = upsampling(SR)(2) + downsampling(SR)(4);", model_rate_seen),
    ("an ondemand in an upsampling", "process = upsampling(ondemand(ramp)(every(3)))(2);", model_region_in_up),
    ("an upsampling in an ondemand", "process = ondemand(upsampling(ramp)(3))(every(2));", model_up_in_region),
    ("a downsampling in an upsampling", "process = ramp : upsampling(downsampling(+ ~ _)(2))(2);", model_down_in_up),
    ("two loops for one upsampling", "process = upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(+ ~ _)(2);", model_up_detour),
    ("a signal read by two loops of an upsampling", "process = upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(+(ramp) : + ~ _)(2);", model_up_carried),
    ("the past of a signal of two upsamplings", "process = upsampling(ramp)(2) : (+ ~ *(0.5)) : upsampling(\\(f).(ramp@(1 + (f > 100))))(2);", model_up_past),
    ("a coefficient read in a table, in an upsampling", TABULATED + "process = impulse : upsampling(lowpass(coefTable(9)))(2);", model_tabulated),
    ("a coefficient tabulated or computed, the same filter", TABULATED + "process = impulse <: upsampling(lowpass(coefTable(9)))(2) - upsampling(lowpass(coef(9)))(2);", model_zero),
    ("a costly value read in the middle of an upsampling",
     "process = ramp : sin <: (_ + _*_) : upsampling(\\(u).(ramp : \\(n).(n + u*(n%3)) : @(2)))(2);", model_costly_outside),
    ("the demand reads a smoothed control",
     'process = ((nentry("c", 1, 0, 1, 0.01) * 0.5 : + ~ *(0.9)) > 3, ramp) : ondemand(+ ~ *(0.5));', model_smoothed_demand),
    ("a region in the generator of a table",
     "process = rdtable(64, ((every(3), ramp) : ondemand(+ ~ _)), (ramp-1) % 64);", model_region_in_table),
    ("the past of the outside in a sum",
     "process = (every(2), (0.25*ramp : + ~ *(0.5))) : ondemand(\\(p).((p@(5) - p@(2)) @ 6));", model_view_in_sum),
    ("a region in the body of a frame", "process = ramp : interleaved(1, 1, \\(a0, a1).(ondemand(*(2))(a0 > 6, a1), a1));", model_region_in_frame),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--lang", default="ocpp", choices=("ocpp", "cpp"), help="the code generator")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-clock-code-") as temp:
        # each program in the scalar mode, and in the vector mode, that compiles the regions
        # by the scalar emission for now (its loops are cut in chunks of 32 samples)
        runs = [(name, program, model, mode) for mode in ("", "-vec") for (name, program, model) in PROGRAMS]
        for k, (name, program, model, mode) in enumerate(runs):
            name = f"{name}{', ' + mode if mode else ''}"
            cwd = Path(temp) / f"t{k}"
            cwd.mkdir()
            (cwd / "t.dsp").write_text(PRELUDE + program)
            (cwd / "main.cpp").write_text(HARNESS)
            errors = []
            command = [str(faust), "-lang", args.lang, "-double", *([mode] if mode else []), "t.dsp", "-o", "generated.cpp"]
            try:
                r = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=60)
            except subprocess.TimeoutExpired:
                r = subprocess.CompletedProcess(command, 1, "", "faust does not end in 60 s")
            if r.returncode != 0:
                errors.append(f"not compiled : {r.stderr.strip()[:200]}")
            else:
                b = subprocess.run([args.cxx, "-std=c++17", "-O1", "-I", str(repo / "architecture"), "main.cpp", "-o", "main"],
                                   cwd=cwd, capture_output=True, text=True)
                if b.returncode != 0:
                    errors.append(f"the code does not build : {b.stderr.strip()[:300]}")
                else:
                    out = subprocess.run(["./main"], cwd=cwd, capture_output=True, text=True)
                    got = [float(v) for v in out.stdout.split()]
                    expected = [float(v) for v in model()]
                    if len(got) != N or any(abs(g - e) > 1e-6 * max(1.0, abs(e)) for g, e in zip(got, expected)):
                        first = next((i for i, (g, e) in enumerate(zip(got, expected)) if abs(g - e) > 1e-6 * max(1.0, abs(e))), len(got))
                        errors.append(f"{len(got)} samples, the first that differs is the sample {first} : "
                                      f"got {got[first:first + 6]}, expected {expected[first:first + 6]}")
            if errors:
                failures += 1
                print(f"FAIL [{name}] {program}")
                for e in errors:
                    print(f"    {e}")
            else:
                print(f"PASS [{name}]: {N} samples as the model gives them")

        # the models must fail : a region that would run at each sample is seen
        if [float(v) for v in model_hold()] == [float(t + 1) for t in range(N)]:
            failures += 1
            print("FAIL [self check]: the model of a region is the program without its region")
        else:
            print("PASS [self check]: the model of a region differs from the program without its region")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
