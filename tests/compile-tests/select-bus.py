#!/usr/bin/env python3
"""Check the C++ two-bus loop, including tails and different internal and I/O precisions."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

PRELUDE = """
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
struct dsp {};
struct Meta { void declare(const char*, const char*) {} };
struct UI { void openVerticalBox(const char*) {} void closeBox() {} };
"""

DRIVER = r"""
template<class DSP, class Real, int N, int S>
bool check()
{
    using T = FAUSTFLOAT;
    const int frames = 258;
    T data[2*N+1][frames], result[N][frames];
    T* inputs[2*N+1];
    T* outputs[N];
    const T inf = std::numeric_limits<T>::infinity();
    const T nan = std::numeric_limits<T>::quiet_NaN();
    const T control[] = {0, 1, -inf, inf, nan, std::nextafter(T(1), T(0)), 2, -1};
    for (int c = 0; c <= 2*N; ++c) {
        inputs[c] = data[c];
        for (int i = 0; i < frames; ++i) {
            T value = T(c * frames + i) / 7;
            if (i % 13 == 0) value = c % 2 ? T(-0.0) : T(0);
            if (i % 17 == 1) value = c % 2 ? nan : inf;
            data[c][i] = c == S ? control[i % 8] : value;
        }
    }
    DSP dsp;
    dsp.init(48000);
    for (int count : {0, 1, 3, 15, 16, 31, 32, 33, 63, 64, 257}) {
        for (int c = 0; c < N; ++c) {
            outputs[c] = result[c];
            std::fill_n(outputs[c], frames, T(-99));
        }
        dsp.compute(count, inputs, outputs);
        for (int c = 0; c < N; ++c) {
            for (int i = 0; i < frames; ++i) {
                int src = (S == 0 ? 1 : 0) + c + (Real(data[S][i]) >= 1 ? N : 0);
                T expected = i < count ? T(Real(data[src][i])) : T(-99);
                if (std::memcmp(&result[c][i], &expected, sizeof(T))) {
                    std::fprintf(stderr, "width %d, count %d, channel %d, frame %d\n", N, count, c, i);
                    return false;
                }
            }
        }
    }
    return true;
}
"""


def bus(width, buses=2):
    return ('ba = library("basics.lib"); si = library("signals.lib");\n'
            f'process = si.bus({width*buses + 1}) : \\(id).(ba.selectbus({width}, {buses}, id));')


def run(root, faust):
    source = root / "bus.dsp"

    def generate(program, options="", name="mydsp"):
        source.write_text(program)
        cmd = [faust, "-lang", "cpp", "-cn", name, *options.split(), str(source)]
        return subprocess.check_output(cmd, text=True)

    inputs = ",".join(f"in{i}" for i in range(66))
    last = ('ba = library("basics.lib");\n'
            f'process({inputs},s) = {inputs} : ba.selectbus(33,2,s);')
    code = [PRELUDE]
    checks = []
    for program, n, selector in [(bus(32), 32, 0), (last, 33, 66), (bus(64), 64, 0)]:
        for option, real in [("-single", "float"), ("-double", "double")]:
            for mode in ["", "-vec -vs 32 -lv 1"]:
                name = "Bus" + str(len(checks))
                body = generate(program, option + " " + mode, name)
                if "const bool takeB" not in body:
                    raise RuntimeError(f"missing bus loop for {n} {option} {mode}")
                code.append(body)
                checks.append(f"if (!check<{name}, {real}, {n}, {selector}>()) return 1;")

    # Keep ordinary lowering for other schedules, stateful expressions, and
    # banks with a different selector or a non-contiguous input on the last lane.
    cases = [(bus(32), opt) for opt in ["-inpl", "-cm", "-os", "-vec -fun", "-quad"]]
    cases += [(bus(31), ""), (bus(32, 3), "")]
    names = ",".join(f"a{i}" for i in range(64))
    bank = ",".join(f"select2(s>=1,a{i},a{i+32})" for i in range(31))
    for final in ["s>=2,a31,a63", "s>=1,a31,a62", "s>=1,a31,a63'", "s>=1,a31,a63+1"]:
        cases.append((f"process(s,{names}) = {bank},select2({final});", ""))
    for program, options in cases:
        if "const bool takeB" in generate(program, options):
            raise RuntimeError(f"unexpected bus loop for {options} {program}")

    cpp = root / "test.cpp"
    cpp.write_text("\n".join(code + [DRIVER, "int main() {", *checks, "}"]))
    exe = root / "test"
    for io in ["float", "double"]:
        subprocess.run([*shlex.split(os.getenv("CXX", "c++")), "-std=c++11", "-O3",
                        "-ffp-contract=off", "-DFAUSTFLOAT=" + io, str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print(f"{2*len(checks)} C++ routing checks and {len(cases)} fallback checks passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        run(Path(temp), args.faust)
