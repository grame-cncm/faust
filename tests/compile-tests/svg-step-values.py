#!/usr/bin/env python3
"""Regression test: the values of the wires of a steppable diagram (-svg -sst).

The step mode of the diagrams (-sst <n>) computes the values of the wires with the interpreter
of the signals, on their normal form. The interpreter knows the binary operations, not the
nodes of the normal form (sums, products, FIR and IIR filters, fractional parts...), which must
be lowered to them first. They were not, and nothing said so : `1 : + ~ _` showed 1, 1, 1, 1
instead of 1, 2, 3, 4, and the default test signal, the impulse 1-1', was itself drawn 0, 1, 1, 1.

The interpreter also computed the input of a delay when it read the delay : inside a recursion
being computed, this input could depend on a value not known yet, and a wrong value stayed in the
delay line (the program recursion-in-feedback). It is now computed at the end of the sample.

Each program is written here as a block diagram that this script both prints in Faust and
computes, sample by sample, in the arithmetic of the precision : 32-bit integers that wrap, and
reals rounded to float in -single. The computation is independent of the compiler. Compared in
the SVG file, in single and double precision :

  - each output of process with the output computed here ;
  - each wire with a name (the output of a block, an input, the delay of a recursion) with the
    values computed here for a block of the same name ;
  - each value computed here, inside the recursions too, with a wire of the drawing : none may
    be missing.
"""

import argparse
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

STEPS = 12
DELAY = "one-sample delay of the recursion: the fed-back value at n-1"


class Machine:
    """The arithmetic of a precision, and the values seen on each block."""

    def __init__(self, precision):
        self.single = precision == "-single"
        self.seen = {}  # (node, output) -> (name, values)

    def real(self, x):
        return struct.unpack("f", struct.pack("f", x))[0] if self.single else float(x)

    def binary(self, op, a, b):
        ints = isinstance(a, int) and isinstance(b, int)
        if op in ("<", ">"):
            return int(a < b if op == "<" else a > b)
        if op == "&":
            return a & b
        if op == "/":
            return self.real(self.real(a) / self.real(b))
        if not ints:
            a, b = self.real(a), self.real(b)
        r = {"+": a + b, "-": a - b, "*": a * b}[op]
        return (r + 2**31) % 2**32 - 2**31 if ints else self.real(r)

    def see(self, node, name, values):
        for k, v in enumerate(values):
            self.seen.setdefault((node, k), (name, []))[1].append(v)
        return values


# A block : ins and outs, text() its Faust expression, tick(m, x) its outputs for the inputs x
class Block:
    name = None

    def text(self):
        return self.source

    def tick(self, m, x):
        return m.see(self, self.name, self.compute(m, x)) if self.name else self.compute(m, x)


class Num(Block):
    ins, outs = 0, 1

    def __init__(self, value):
        self.value = value
        self.source = f"({value})" if value < 0 else str(value)

    def compute(self, m, x):
        return [self.value if isinstance(self.value, int) else m.real(self.value)]


class Op(Block):
    ins, outs = 2, 1

    def __init__(self, op):
        self.source = self.name = op

    def compute(self, m, x):
        return [m.binary(self.name, *x)]


class Call(Block):
    """A function of one real, computed in double then rounded."""
    ins, outs = 1, 1

    def __init__(self, name, function):
        self.source = self.name = name
        self.function = function

    def compute(self, m, x):
        return [m.real(self.function(m.real(x[0])))]


class Mem(Block):
    ins, outs = 1, 1
    source = name = "mem"

    def __init__(self):
        self.last = 0

    def compute(self, m, x):
        self.last, y = x[0], self.last
        return [y]


class Delay(Block):
    ins, outs = 2, 1
    source = name = "@"

    def __init__(self):
        self.line = []

    def compute(self, m, x):
        self.line.append(x[0])
        n = len(self.line) - 1 - x[1]
        return [self.line[n] if n >= 0 else 0]


class Select(Block):
    ins, outs = 3, 1
    source = name = "select2"

    def compute(self, m, x):
        return [x[2] if x[0] else x[1]]


class Wire(Block):
    ins, outs, source = 1, 1, "_"

    def compute(self, m, x):
        return x


class Pair(Block):
    def __init__(self, a, b):
        self.a, self.b = a, b

    def text(self):
        return f"({self.a.text()} {self.sign} {self.b.text()})"


class Seq(Pair):
    sign = ":"

    def __init__(self, a, b):
        super().__init__(a, b)
        assert a.outs == b.ins
        self.ins, self.outs = a.ins, b.outs

    def compute(self, m, x):
        return self.b.tick(m, self.a.tick(m, x))


class Par(Pair):
    sign = ","

    def __init__(self, a, b):
        super().__init__(a, b)
        self.ins, self.outs = a.ins + b.ins, a.outs + b.outs

    def compute(self, m, x):
        return self.a.tick(m, x[:self.a.ins]) + self.b.tick(m, x[self.a.ins:])


class Split(Seq):
    sign = "<:"

    def __init__(self, a, b):
        Pair.__init__(self, a, b)
        assert b.ins % a.outs == 0
        self.ins, self.outs = a.ins, b.outs

    def compute(self, m, x):
        return self.b.tick(m, self.a.tick(m, x) * (self.b.ins // self.a.outs))


class Rec(Pair):
    sign = "~"

    def __init__(self, a, b):
        super().__init__(a, b)
        self.ins, self.outs = a.ins - b.outs, a.outs
        self.last = [0] * b.ins

    def compute(self, m, x):
        m.see((self, "delay"), DELAY, self.last)
        y = self.a.tick(m, self.b.tick(m, self.last) + x)
        self.last = y[:self.b.ins]
        return y


def seq(*blocks):
    r = blocks[0]
    for b in blocks[1:]:
        r = Seq(r, b)
    return r


def par(*blocks):
    r = blocks[0]
    for b in blocks[1:]:
        r = Par(r, b)
    return r


def by(op, value):
    """x op value"""
    return Seq(Par(Wire(), Num(value)), Op(op))


def counter():
    return Seq(Num(1), Rec(Op("+"), Wire()))


# Each case is a function : the blocks keep a state, and are built again for each precision
CASES = {
    # 1, 2, 3, 4...
    "counter": counter,
    # the test signal itself, 1, 0, 0, 0...
    "input": lambda: Wire(),
    "sums": lambda: Seq(par(Wire(), counter(), Num(5), Seq(counter(), by("*", 3))),
                        seq(par(Op("+"), Op("-")), Op("-"))),
    "negations": lambda: Seq(counter(), Split(by("*", -1), Seq(par(by("-", 7), by("*", -2)), Op("+")))),
    "products": lambda: Seq(counter(), Split(Wire(), Seq(par(by("*", 0.5), by("+", 0.25)), Op("*")))),
    "fir": lambda: Seq(counter(), Split(Wire(), seq(
        par(by("*", 0.5), Seq(Mem(), by("*", -0.25)), seq(Mem(), Mem(), by("*", 0.125))),
        par(Op("+"), Wire()), Op("+")))),
    "one-pole": lambda: Rec(Op("+"), by("*", 0.5)),
    # x + p * (y' - x), an interpolation between the input and the last output
    "smoothing": lambda: Rec(Seq(par(Wire(), by("*", 0.25)), Op("+")), by("*", 0.75)),
    "two-poles": lambda: Rec(Op("+"), Split(Wire(), Seq(par(by("*", 1.5), Seq(Mem(), by("*", -0.75))), Op("+")))),
    "nested-recursions": lambda: Seq(counter(), Rec(Seq(Op("+"), Rec(Op("+"), by("*", 0.5))), by("*", -0.25))),
    # a recursion of two signals, each fed back
    "two-signals": lambda: seq(Rec(seq(par(Wire(), Seq(Par(Wire(), Wire()), Op("+"))),
                                       par(by("*", -0.25), Split(Wire(), par(Wire(), Wire()))),
                                       par(Op("+"), Wire())),
                                   Seq(par(by("*", 0.5), by("*", 0.25)), par(Wire(), Wire())))),
    # a recursion of two signals, one fed back through another recursion : the inner one is
    # computed while the outer one is, and delays a sum of its signals
    "recursion-in-feedback": lambda: Rec(Split(Par(Op("+"), Wire()), par(Op("*"), Op("+"))),
                                         par(by("*", 0.25), Rec(Op("+"), by("*", 0.25)))),
    # the noise of the libraries : the product and the sum wrap on 32 bits
    "wrapping": lambda: Seq(Num(12345), Rec(Op("+"), by("*", 1103515245))),
    "phasor": lambda: Seq(Num(0.3), Rec(Seq(Op("+"), Split(Wire(), Seq(par(Wire(), Call("floor", math.floor)), Op("-")))), Wire())),
    "saturation": lambda: seq(counter(), by("*", 0.5), Split(Wire(), Seq(par(Wire(), by("+", 1.0)), Op("/")))),
    "delays": lambda: Seq(counter(), Split(Wire(), Seq(par(Seq(par(Wire(), Num(3)), Delay()),
                                                           Seq(par(Wire(), Seq(counter(), by("&", 3))), Delay())), Op("-")))),
    "choice": lambda: Seq(counter(), Split(Wire(), Seq(par(by(">", 4), by("*", 0.5), by("-", 3)), Select()))),
}


def close(a, b, tolerance):
    """The values a of a wire against the values b computed here, the integers exactly."""
    return len(a) == len(b) and all(
        abs(x - y) <= (0 if isinstance(y, int) else tolerance * max(1.0, abs(y))) for x, y in zip(a, b))


def check(faust, name, precision, work):
    """(what is wrong or None, number of wires compared)"""
    block = CASES[name]()
    (work / f"{name}.dsp").write_text(f"process = {block.text()};\n")
    # -f 1000 : no block folded in a file of its own
    r = subprocess.run([faust, "-svg", "-f", "1000", "-sst", str(STEPS), precision, "-O", work,
                        "-o", "x.cpp", f"{name}.dsp"], cwd=work, capture_output=True, text=True)
    if r.returncode != 0:
        return "faust failed : " + (r.stderr.strip().splitlines() or ["no message"])[0][:200], 0

    m = Machine(precision)
    outs = [[] for _ in range(block.outs)]
    for n in range(STEPS):
        x = m.see("process", "input 0", [m.real(n == 0)] * block.ins)
        for k, v in enumerate(block.tick(m, x)):
            outs[k].append(v)

    svg = (work / f"{name}-svg" / "process.svg").read_text()
    use = json.loads(re.search(r'class="faust-svg-step-data">(.*?)</script>', svg, re.S).group(1))["ctx"][0]
    wires = [(s["d"], s.get("v")) for s in use["s"]]
    # the compiler may group the operations in another order : the last digits may differ
    tolerance = 1e-5 if precision == "-single" else 1e-8

    def show(v):
        return "no values" if v is None else ", ".join(f"{x:.6g}" for x in v[:6]) + "..."

    for d, v in wires:
        if v is None:
            return f"the wire '{d}' has no values", len(wires)
    for k, (slot, want) in enumerate(zip(use["out"], outs)):
        if not close(wires[slot][1], want, tolerance):
            return f"output {k} is {show(wires[slot][1])} expected {show(want)}", len(wires)
    if len(use["out"]) != block.outs:
        return f"{len(use['out'])} outputs, expected {block.outs}", len(wires)
    names = {}
    for d, v in m.seen.values():
        names.setdefault(d, []).append(v)
    for d, v in wires:
        if d in names and not any(close(v, w, tolerance) for w in names[d]):
            return f"a wire '{d}' is {show(v)}, no block '{d}' gives it (first one : {show(names[d][0])})", len(wires)
    for d, v in m.seen.values():
        if not any(close(w, v, tolerance) for _, w in wires):
            return f"no wire has the values of a block '{d}' : {show(v)}", len(wires)
    return None, len(wires)


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = total = 0
    for precision in ("-single", "-double"):
        for name in CASES:
            with tempfile.TemporaryDirectory(prefix="faust-svg-values-") as temp:
                problem, count = check(faust, name, precision, Path(temp))
            print(f"{name} {precision} : {problem or f'ok, {count} wires'}")
            failures += problem is not None
            total += count
    print(f"all programs passed, {total} wires compared" if failures == 0 else f"{failures} leg(s) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
