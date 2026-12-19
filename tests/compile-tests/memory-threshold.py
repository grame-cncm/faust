#!/usr/bin/env python3
"""-mem-th <n> : under -mem, the arrays of at most n elements stay in the DSP object.

Without -mem-th, -mem turns every array of the DSP object into a pointer that memoryCreate()
gets from the memory manager, the states of a filter (2 elements) as well as a delay line.
With -mem-th n, only the arrays of more than n elements are pointers ; the others are declared
in the DSP object as without -mem. The program below has arrays of 2, 4, 128 and 4096
elements (the states of a low-pass, a short ring, two delay lines : each delays another
signal, FAUST would share one line among the delays of one signal) and a static table.

1. The code, in single and double precision, scalar and -vec (whose _perm arrays are small),
   for several thresholds : the arrays declared as pointers are exactly those of more than n
   elements, memoryInfo() lists them (with the DSP object and the static table),
   memoryCreate() allocates and memoryDestroy() destroys them, and the object size given to
   memoryInfo() grows with what stays in it. The memory layout of the JSON gives a pointer
   type to these arrays only, and the type of their elements to the arrays kept in the
   object. -mem-th 0 is -mem, and -mem-th without -mem changes nothing ; compile_options names
   -mem-th only under -mem.
2. The values : the program compiled with -mem and each threshold computes exactly the
   outputs of the program compiled without -mem (same loop mode), over 6 000 samples (longer
   than the delay lines), its memory taken from a manager that fills it with garbage first ;
   the manager is asked for the DSP object, the table and its generator, and the arrays left
   as pointers (the object sizes of memoryInfo() are estimates, the arrays are exact). The
   runner is compiled with -ffp-contract=off : the code with pointers and the code with
   arrays must not be contracted differently.
"""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DSP = """import("stdfaust.lib");
f = hslider("f", 1000, 100, 5000, 1);
tab = rdtable(256, os.sinwaveform(256));
process = _ <: fi.lowpass(3, f), (abs : @(3)), (max(0) : @(100)), (min(0) : @(3000)),
               (*(1000) : int : abs : %(256) : tab) :> _;
"""

RUNNER = r"""
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

struct InitUI : public UI {
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char*, FAUSTFLOAT* z) override { *z = 0; }
    void addCheckButton(const char*, FAUSTFLOAT* z) override { *z = 0; }
    void addVerticalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addHorizontalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addNumEntry(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
};

#ifdef WITH_MEM
// prints the sizes memoryInfo() gives and the sizes asked, as 'info <size>' and 'alloc <size>' ;
// the memory starts filled with garbage
struct Manager : public dsp_memory_manager {
    void begin(size_t) override {}
    void info(const char*, MemType, size_t, size_t size_bytes, size_t, size_t) override
    {
        fprintf(stderr, "info %zu\n", size_bytes);
    }
    void end() override {}
    void* allocate(size_t size) override
    {
        fprintf(stderr, "alloc %zu\n", size);
        void* p = malloc(size);
        memset(p, 0xbe, size);
        return p;
    }
    void destroy(void* ptr) override { free(ptr); }
};
#endif

#include "generated.cpp"

int main()
{
    const int n = 6000;
    static FAUSTFLOAT input[n], output[n];
    for (int i = 0; i < n; i++) input[i] = FAUSTFLOAT(std::sin(0.01 * i) + 0.3 * std::cos(0.37 * i));
    FAUSTFLOAT* inputs[1]  = {input};
    FAUSTFLOAT* outputs[1] = {output};
#ifdef WITH_MEM
    Manager manager;
    mydsp::fManager = &manager;
    mydsp::memoryInfo();
    mydsp::classInit(48000);
    mydsp* dsp = mydsp::create();
    dsp->instanceInit(48000);
#else
    mydsp* dsp = new mydsp();
    dsp->init(48000);
#endif
    InitUI ui;
    dsp->buildUserInterface(&ui);
    for (int i = 0; i < n; i += 64) {
        FAUSTFLOAT* in[1]  = {input + i};
        FAUSTFLOAT* out[1] = {output + i};
        dsp->compute(n - i < 64 ? n - i : 64, in, out);
    }
    for (int i = 0; i < n; i++) printf("%a\n", double(output[i]));
#ifdef WITH_MEM
    mydsp::destroy(dsp);
    mydsp::classDestroy();
#else
    delete dsp;
#endif
    return 0;
}
"""

THRESHOLDS = [0, 2, 4, 100, 128, 5000]
MODES = [[], ["-vec"]]


def faust(args, dsp, extra, out):
    cmd = [str(args.faust), "-lang", "cpp"] + extra + [str(dsp), "-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"faust {' '.join(cmd[1:])} : {r.stderr.strip()}")
    return out.read_text()


def body(text):
    """the generated code without the lines that spell the options"""
    return "\n".join(l for l in text.splitlines()
                     if "Code generated with Faust" not in l and "ompil" not in l)


def klass(text):
    """the declarations of the DSP class (not those of the table generator)"""
    start = text.index("class mydsp : public dsp")
    return text[start:text.index("\n};", start)]


def arrays(text):
    """the array fields of the DSP object : {name: size}, and the pointer fields : {name}"""
    k = klass(text)
    fields = {m.group(1): int(m.group(2)) for m in re.finditer(r"^\t(?:float|double|int) (\w+)\[(\d+)\];", k, re.M)}
    pointers = set(re.findall(r"^\t(?:float|double|int)\* (\w+);", k, re.M))
    return fields, pointers


def layout(args, dsp, extra, work):
    """the memory layout of the JSON : {name: type}"""
    out = work / "layout.cpp"
    faust(args, dsp, extra + ["-json"], out)
    description = json.loads((dsp.parent / (dsp.name + ".json")).read_text())
    return {item["name"]: item["type"] for item in description["memory_layout"]}


def method(text, name):
    start = text.index(name)
    return text[start:text.index("\n\t}", start)]


def run(args, work, cpp, prec, mem):
    d = work / "run"
    d.mkdir(exist_ok=True)
    (d / "generated.cpp").write_text(cpp)
    (d / "runner.cpp").write_text(RUNNER)
    fl = "float" if prec == "single" else "double"
    cmd = [args.cxx, "-O1", "-ffp-contract=off", "-std=c++17", f"-DFAUSTFLOAT={fl}", "-I", str(args.arch)]
    cmd += ["-DWITH_MEM"] if mem else []
    c = subprocess.run(cmd + [str(d / "runner.cpp"), "-o", str(d / "runner")], capture_output=True, text=True)
    if c.returncode != 0:
        raise RuntimeError(f"the runner does not compile : {c.stderr[:2000]}")
    r = subprocess.run([str(d / "runner")], capture_output=True, text=True, check=True)
    info = [int(l.split()[1]) for l in r.stderr.splitlines() if l.startswith("info ")]
    alloc = [int(l.split()[1]) for l in r.stderr.splitlines() if l.startswith("alloc ")]
    return r.stdout.split(), info, alloc


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    fails = []

    def check(ok, what):
        print(f"{'ok  ' if ok else 'FAIL'} {what}")
        if not ok:
            fails.append(what)

    with tempfile.TemporaryDirectory(prefix="faust-memory-threshold-") as temp:
        work = Path(temp)
        dsp = work / "prog.dsp"
        dsp.write_text(DSP)
        for prec, mode in [(p, m) for p in ("single", "double") for m in MODES]:
            opts = ["-" + prec] + mode
            what = " ".join([prec] + mode)
            plain = faust(args, dsp, opts, work / "plain.cpp")
            fields, _ = arrays(plain)
            sizes = sorted(set(fields.values()))
            check(sizes[0] <= 4 and sizes[-1] >= 4096,
                  f"{what} : arrays of {sizes} elements without -mem (small ones and a delay line)")
            check(body(faust(args, dsp, opts + ["-mem-th", "100"], work / "th.cpp")) == body(plain),
                  f"{what} : -mem-th without -mem changes nothing")
            mem = faust(args, dsp, opts + ["-mem"], work / "mem.cpp")
            check(body(faust(args, dsp, opts + ["-mem", "-mem-th", "0"], work / "th0.cpp")) == body(mem),
                  f"{what} : -mem-th 0 is -mem")
            reference, _, _ = run(args, work, plain, prec, False)
            sizes_of_obj = []
            for n in THRESHOLDS:
                case = f"{what} -mem -mem-th {n}"
                code = faust(args, dsp, opts + ["-mem", "-mem-th", str(n)], work / f"th{n}.cpp")
                named = re.search(r"Compilation options: [^\n]*", code).group(0)
                check(("-mem-th" in named) == (n > 0), f"{case} : compile_options names -mem-th exactly when n > 0")
                kept, pointers = arrays(code)
                want_kept = {k for k, s in fields.items() if n > 0 and s <= n}
                want_pointers = set(fields) - want_kept
                check(set(kept) == want_kept and pointers == want_pointers,
                      f"{case} : in the object {sorted(kept)}, pointers {sorted(pointers)}")
                info, create, destroy = (method(code, "static void memoryInfo"), method(code, "void memoryCreate"),
                                         method(code, "void memoryDestroy"))
                listed = set(re.findall(r'info\("(\w+)"', info))
                created = set(re.findall(r"(\w+) = static_cast<\w+\*>\(fManager->allocate", create))
                destroyed = set(re.findall(r"fManager->destroy\((\w+)\)", destroy))
                check(want_pointers <= listed and not (want_kept & listed) and created == want_pointers
                      and destroyed == want_pointers,
                      f"{case} : memoryInfo, memoryCreate and memoryDestroy handle the pointers only")
                types = layout(args, dsp, opts + ["-mem", "-mem-th", str(n)], work)
                check(all(types.get(k, "").endswith("_ptr") == (k in want_pointers) for k in fields),
                      f"{case} : the JSON memory layout types the pointers only as pointers "
                      f"{ {k: types.get(k) for k in sorted(fields)} }")
                obj = int(re.search(r'info\("mydsp", dsp_memory_manager::kObj_ptr, 0, (\d+)', info).group(1))
                sizes_of_obj.append(obj)
                values, infos, allocs = run(args, work, code, prec, True)
                check(values == reference, f"{case} : the outputs of the program without -mem ({len(values)} samples)")
                array_sizes = [int(m) for m in re.findall(r"fManager->allocate\((\d+)\)", create)]
                rest = list(allocs)
                for a in array_sizes:
                    if a in rest:
                        rest.remove(a)
                check(len(array_sizes) == len(want_pointers) and len(rest) == 3
                      and len(allocs) == len(array_sizes) + 3,
                      f"{case} : the manager is asked for the object, the table, its generator and "
                      f"{len(array_sizes)} arrays")
            check(sizes_of_obj == sorted(sizes_of_obj) and sizes_of_obj[-1] > sizes_of_obj[0],
                  f"{what} : the object size grows with the threshold {sizes_of_obj}")
    if fails:
        print(f"{len(fails)} failures")
        sys.exit(1)
    print("-mem-th keeps the small arrays in the DSP object and computes the same values.")


if __name__ == "__main__":
    main()
