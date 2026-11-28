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
an exit delayed outside, a signal of the outside delayed inside, a long delay.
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


PROGRAMS = [
    ("the exit keeps the last value", "process = ondemand(ramp)(every(3));", model_hold),
    ("a path that leaves the region and comes back", "h = every(2); process = ondemand(ramp)(h) : (+ ~ *(0.5)) : ondemand(+ ~ _)(h);", model_detour),
    ("a region in a region, its exit delayed", "process = ondemand(ondemand(ramp)(every(2)) : @(3))(every(3));", model_nested),
    ("a signal of the outside delayed inside", "process = ramp : ondemand(\\(x).(x + x@2))(every(3));", model_view),
    ("a long delay in a region", "process = ramp : ondemand(@(100))(every(2));", model_ring),
    ("a recursion through the boundary", "process = y letrec { 'y = ondemand(+(1))(every(3), y); };", model_through),
    ("the same circuit under two clocks", "process = ondemand(ramp)(every(2)) + ondemand(ramp)(every(3));", model_two_clocks),
    ("a button as a demand", 'process = ondemand(ramp)(button("go"));', model_button),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-clock-code-") as temp:
        for k, (name, program, model) in enumerate(PROGRAMS):
            cwd = Path(temp) / f"t{k}"
            cwd.mkdir()
            (cwd / "t.dsp").write_text(PRELUDE + program)
            (cwd / "main.cpp").write_text(HARNESS)
            errors = []
            r = subprocess.run([str(faust), "-lang", "ocpp", "-double", "t.dsp", "-o", "generated.cpp"],
                               cwd=cwd, capture_output=True, text=True)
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
