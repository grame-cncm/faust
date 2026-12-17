#!/usr/bin/env python3
"""A prototype of the distribution of a frame over the instants of the next frame, written as
a rewriting of the C++ code that faust -lang ocpp produces for interleaved(1, 1, C) : it is a
measurement, not the implementation.

The code of the frame is the body of `if (iGuard0) { ... }` : a sequence of assignments, in an
order of their dependencies, run at the last instant of the frame. The prototype cuts this
sequence into N slices of about the same number of operations, and runs the slice p at the
instant p of the next frame, on a copy of the samples of the frame (the frame that is being
filled overwrites the buffer of the inputs). The results are given at the end of the next
frame, and the results of the first frame are 0, the initial value of mem : the output is the output of interleaved(1, 1, C : par(i, N, mem)), the code of one
frame delayed by N instants, sample for sample.

A temporary used in one slice only stays a local variable of its slice ; a temporary used by a
later slice becomes a field of the object.

A control read by the frame is read when its slice runs, not at the end of the frame : the
two programs give the same samples while the controls do not move.
"""

import re
import sys

ASSIGN = re.compile(r"^\t\t\t\t((?:f|i)Temp\d+|fFrame0\[\d+\]) = (.*);\s*$")
TEMP = re.compile(r"\b((?:f|i)Temp\d+)\b")


def spread(code):
    m = re.search(r"(\t\t\tif \(iGuard0\) \{\n)(.*?)(\n\t\t\t\}\n)", code, re.S)
    if not m:
        raise SystemExit("no block of a frame (if (iGuard0)) in the code")
    lines = m.group(2).split("\n")
    stmts = []
    for line in lines:
        a = ASSIGN.match(line)
        if not a:
            raise SystemExit(f"a line of the frame is not an assignment : {line!r}")
        stmts.append((a.group(1), a.group(2)))
    size = int(re.search(r"double \tfInFrame0\[(\d+)\];", code).group(1))
    # the slices : contiguous, of about the same number of operations (an operation at
    # least per assignment)
    cost = [1 + len(re.findall(r" [-+*/] |\?", e)) for _, e in stmts]
    total = sum(cost)
    slice_of, acc = [], 0
    for c in cost:
        slice_of.append(min(size - 1, acc * size // total))
        acc += c
    # where each temporary is defined, and the slices that use it
    defined, used = {}, {}
    for k, (lhs, e) in enumerate(stmts):
        for t in TEMP.findall(e):
            used.setdefault(t, set()).add(slice_of[k])
        if TEMP.fullmatch(lhs):
            defined[lhs] = slice_of[k]
    fields = sorted(t for t, s in defined.items() if used.get(t, set()) - {s})
    kind = {t: ("int" if t.startswith("i") else "double") for t in defined}
    # the cases of the switch : the slice p runs at the instant p of the next frame ; the
    # phase is 1 at the first instant of a frame and 0 at its last one
    cases = []
    for p in range(size):
        body = []
        for k, (lhs, e) in enumerate(stmts):
            if slice_of[k] != p:
                continue
            e = e.replace("fInFrame0[", "fWork0[")
            lhs = lhs.replace("fFrame0[", "fNext0[")
            if lhs in kind and lhs not in fields:
                body.append(f"\t\t\t\t\t{kind[lhs]} {lhs} = {e};")
            else:
                body.append(f"\t\t\t\t\t{lhs} = {e};")
        phase = (p + 1) % size
        cases.append(f"\t\t\t\tcase {phase}: {{\n" + "\n".join(body) + "\n\t\t\t\t\tbreak;\n\t\t\t\t}")
    block = ("\t\t\tswitch (iTemp0) {\n" + "\n".join(cases) + "\n\t\t\t}\n"
             f"\t\t\tif (iGuard0) {{\n"
             f"\t\t\t\tif (iStarted0) {{ for (int j = 0; j < {size}; j++) {{ fFrame0[j] = fNext0[j]; }} }}\n"
             f"\t\t\t\tiStarted0 = 1;\n"
             f"\t\t\t\tfor (int j = 0; j < {size}; j++) {{ fWork0[j] = fInFrame0[j]; }}\n"
             "\t\t\t}\n")
    code = code[:m.start()] + block + code[m.end():]
    # the locals of the temporaries are removed : each one is a field, or a local of its slice
    code = re.sub(r"\t\t(?:double|int) \t(?:f|i)Temp\d+ = 0; // step: \d+\n",
                  lambda d: d.group(0) if re.search(r"(?:f|i)Temp\d+", d.group(0)).group(0) not in defined else "", code)
    decl = "".join(f"\t{kind[t]} \t{t};\n" for t in fields)
    decl += f"\tdouble \tfWork0[{size}];\n\tdouble \tfNext0[{size}];\n\tint \tiStarted0;\n"
    code = code.replace(f"\tdouble \tfFrame0[{size}];\n", f"\tdouble \tfFrame0[{size}];\n" + decl, 1)
    clear = (f"\t\tfor (int j = 0; j < {size}; j++) {{ fWork0[j] = 0; fNext0[j] = 0; }}\n\t\tiStarted0 = 0;\n"
             + "".join(f"\t\t{t} = 0;\n" for t in fields))
    code = code.replace(f"\t\tfor (int j = 0; j < {size}; j++) {{ fFrame0[j] = 0; }}\n",
                        f"\t\tfor (int j = 0; j < {size}; j++) {{ fFrame0[j] = 0; }}\n" + clear, 1)
    return code, len(fields), len(stmts)


if __name__ == "__main__":
    src, dst = sys.argv[1], sys.argv[2]
    out, nfields, nstmts = spread(open(src).read())
    open(dst, "w").write(out)
    print(f"{nstmts} assignments, {nfields} temporaries carried between slices", file=sys.stderr)
