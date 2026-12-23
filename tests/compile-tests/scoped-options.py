#!/usr/bin/env python3
"""compile_options names a scoped option exactly when the option shapes the code.

Some options apply only in some backends, or only under some other options : -mc, -im, -st
and -gt in C, C++ and ocpp, the families and the experimental options of ocpp in ocpp only,
-st without -vec, -sch, -omp or -os, -im in single precision... The matrix kScopedOptions
(compiler/global.cpp) gives these scopes. The generators apply such an option only when the
matrix says so, and compile_options names it only then.

For every backend the compiler embeds, in several contexts (other options : -double, -quad,
-vec, -os, -sch, -omp, -sts, -fm, -ls...), every scoped option is turned on and off on its
programs, whose code it changes where it applies (several programs where one is not enough :
a smoother of a constant pole, for instance, is not an IRM in quad). Apart from the lines that
spell the options :

1. the code of one of the programs changes exactly when compile_options names the option in
   the codes compiled with it on, and it names it for all of them or for none ;
2. compile_options never names it in the code compiled with it off ;
3. every spelling of the options in one code (the header comment, the metadata, the JSON,
   the name of an LLVM module) gives the same options ;
4. -fam-split is named exactly when -fam is ;
5. each option applies, named and changing the code, where it must (APPLIES_AT) : without
   this check, an option neither applied nor named anywhere would pass.

An option without a known witness (a program whose code it changes) is checked by 1 in one
direction only : naming it without a change of the code is reported, not refused.

Before the verdict, every program must compile in C++ and ocpp, and the comparison is made
to fail once : a code altered on purpose must be seen as different, and compile_options
without the option must be read as not naming it.
"""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HEAD = 'import("stdfaust.lib");\n'

# the programs : each one changed by the options that use it, where they apply
PROGRAMS = {
    # a costly call of a smoothed control, and sin and tanh of bounded arguments (-mc, -im, -stage)
    "settle": HEAD + 'f = hslider("f", 440, 20, 2000, 1) : si.smoo;\n'
                     'process = _ * ma.tanh(f / 1000) + sin(f * 0.001);\n',
    # a costly call at the sample rate (-mc, in every precision)
    "pow": 'in = waveform{0.1, 0.56, 1.3, 8.9} : !,_;\nprocess = pow(in * 7, 2.0001);\n',
    # what depends only on a smoothed control (-st, -ls)
    "smooth": HEAD + 'f = hslider("f", 1, 0, 2, 0.01) : si.smoo;\nprocess = _ * (f * f + 1);\n',
    # smoothers that are IRM in quad as well, whose pole is a control (-st in quad : a smoother
    # of a constant pole is not revealed as an IRM in quad)
    "spectral_tilt": Path("tests/impulse-tests/dsp/spectral_tilt.dsp"),
    # a temporary read only in one branch of a select2 with a slow selector (-gt)
    "guard": HEAD + 'c = checkbox("c");\nprocess = _ <: select2(c, _, (sin(_ * 3.1) <: *, _ :> +));\n',
    # a sum of 64 members of one shape (-fam)
    "family": HEAD + 'f = hslider("f", 110, 20, 200, 0.01);\n'
                     'ph(k) = (+(f / ma.SR * (k + 1)) : \\(x).(x - floor(x))) ~ _;\n'
                     'process = sum(k, 64, ph(k) / (k + 1));\n',
    # a chain of select2 on one index (-lazyselect, -selectn)
    "selectn": HEAD + 'process = _ <: (sin, cos, exp, ma.tanh) : ba.selectn(4, nentry("n", 0, 0, 3, 1));\n',
    # the same, with a waveform, on which -ls falls back to the classic emission (-gt under -ls)
    "guard_fallback": HEAD + 'w = waveform{0.1, 0.5, 0.9} : !, _;\nc = checkbox("c");\n'
                             'process = _ <: select2(c, _, (sin(_ * 3.1) <: *, _ :> +)) + w;\n',
    # a chain of select2 on one index, with a waveform (-selectn under -ls)
    "selectn_fallback": HEAD + 'w = waveform{0.1, 0.5, 0.9} : !, _;\n'
                               'process = _ <: (sin, cos, exp, ma.tanh) : ba.selectn(4, nentry("n", 0, 0, 3, 1)) : +(w);\n',
    # a select2 of a selector computed at each sample (-lazyselect, under -ls as well)
    "lazy": 'n = (+(1) ~ _) - 1;\nd = n % 9 - 4;\nprocess = select2(d == 0, sin(float(d)), cos(float(n)));\n',
    # an all-pole IIR of order 2 (-iirt)
    "iir2": 'process = + ~ (_ <: *(1.2), (mem : *(-0.5)) :> _);\n',
    # a low-pass of order 3 (-temp)
    "lowpass3": HEAD + 'process = fi.lowpass(3, hslider("f", 1000, 100, 5000, 1));\n',
    # two reads of a ring (-rp)
    "ring": 'process = _ <: @(100) + @(37) * 0.5;\n',
    # a FIR of 100 distinct coefficients (-fircol)
    "long_fir": "process = _ <: par(i, 100, @(i) : *(0.01 * (i + 1.5))) :> _;\n",
    # the rings of a reverb (-rp, under -ls as well)
    "reverb": HEAD + 'process = re.zita_rev1_stereo(0, 200, 6000, 3, 2, 48000) : +;\n',
    # a gated signal (-gatequiv)
    "bypass": HEAD + 'process = _ <: ba.bypass1(checkbox("b"), fi.lowpass(2, 1000));\n',
    # an 8 x 8 matrix of constant weights : large sums (-lsum)
    "matrix": HEAD + 'N = 8;\nprocess = si.bus(N) <: par(i, N, (par(j, N, *((i * N + j) % 7 + 1)) :> _));\n',
    # a variable delay that may be 0 (-mindelay)
    "vdelay": 'process = _ <: _, @(int(nentry("d", 0, 0, 100, 1))) :> _;\n',
}

# flag as compile_options spells it, options that turn it on, options that turn it off, the
# programs (the option shapes the code when it changes the code of one of them), the options that
# already turn it on or force it (a context holding one of them is skipped), a witness known
ROWS = [
    ("-mc", [], ["-nomc"], ("settle", "pow"), set(), True),
    ("-im", [], ["-noim"], ("settle",), set(), True),
    ("-st", [], ["-nost"], ("smooth", "spectral_tilt"), set(), True),
    ("-gt", [], ["-nogt"], ("guard", "guard_fallback"), set(), True),
    ("-fam", [], ["-nofam"], ("family",), set(), True),
    ("-lazyselect", ["-lazyselect"], [], ("selectn", "lazy"), {"-lazyselect"}, True),
    ("-selectn", ["-selectn"], ["-lazyselect"], ("selectn", "selectn_fallback"), set(), True),
    ("-iirt", ["-iirt"], [], ("iir2",), set(), True),
    ("-ls", ["-ls"], [], ("smooth",), {"-ls", "-vec"}, True),
    ("-stage", ["-stage", "2"], [], ("settle",), set(), True),
    ("-temp", ["-temp", "1"], [], ("lowpass3",), set(), True),
    # no program is known whose code -reassoc changes (not one of tests/impulse-tests/dsp)
    ("-reassoc", ["-reassoc"], [], ("iir2",), set(), False),
    ("-rp", ["-rp"], [], ("ring", "reverb"), set(), True),
    ("-gatequiv", ["-gatequiv"], [], ("bypass",), set(), True),
    ("-mindelay", ["-mindelay", "1"], [], ("vdelay",), set(), True),
    ("-lsum", ["-lsum"], [], ("matrix",), set(), True),
    # no program is known whose code -mxr changes
    ("-mxr", ["-mxr"], [], ("matrix",), set(), False),
    # on by default (4) : turned off by 0 ; it applies under -mem1 to -mem3 only
    ("-fpga-mem-th", ["-fpga-mem-th", "8"], ["-fpga-mem-th", "0"], ("lowpass3", "ring"), set(), False),
    # the classic scalar loop cut in two (or a comment that says why not) ; not under -ls or -vec
    ("-cut", ["-cut"], [], ("reverb", "matrix"), set(), True),
    # the longest FIR computed by columns
    ("-fircol", [], ["-nofircol"], ("long_fir",), set(), True),
]

# where each option with a witness must apply, named and changing the code (backend, context)
APPLIES_AT = {flag: [("cpp", ""), ("c", ""), ("ocpp", "")] for flag in ("-mc", "-im", "-st", "-gt")}
APPLIES_AT.update({row[0]: [("ocpp", "")] for row in ROWS if row[5] and row[0] not in APPLIES_AT})
APPLIES_AT["-mc"] += [("cpp", "-quad"), ("c", "-quad"), ("ocpp", "-quad")]
APPLIES_AT["-st"] += [("cpp", "-quad"), ("c", "-quad"), ("ocpp", "-quad")]
APPLIES_AT["-lazyselect"] += [("ocpp", "-ls")]
APPLIES_AT["-rp"] += [("ocpp", "-ls")]
# where -ls falls back to the classic emission, which guards and rebuilds the dispatches
APPLIES_AT["-gt"] += [("ocpp", "-ls"), ("ocpp", "-vec")]
APPLIES_AT["-selectn"] += [("ocpp", "-ls"), ("ocpp", "-vec")]

# the backends of 'faust --version', by the name it gives them ; SDF3 and VHDL do not compile
# these programs and write no options ; -lang fir writes no options
LANGS = {
    "C++": "cpp", "C": "c", "old C++": "ocpp", "Rust": "rust", "Julia": "julia", "Java": "java",
    "CSharp": "csharp", "DLang": "dlang", "JSFX": "jsfx", "Cmajor": "cmajor", "Codebox": "codebox",
    "WebAssembly (wast/wasm)": "wast", "Interpreter": "interp", "NNX": "nnx", "Linen": "linen",
    "AssemblyScript": "asc", "LLVM IR": "llvm",
}

CONTEXTS = {
    "cpp": [[], ["-double"], ["-quad"], ["-vec"], ["-os"], ["-sch"], ["-omp"], ["-sts"], ["-fm", "def"], ["-ec"],
            ["-it"], ["-fp"], ["-mem"], ["-mem1"], ["-double", "-vec"]],
    "c": [[], ["-double"], ["-quad"], ["-vec"], ["-os"], ["-sch"], ["-omp"], ["-sts"], ["-fm", "def"], ["-ec"],
          ["-it"], ["-fp"], ["-mem"], ["-mem1"], ["-double", "-vec"]],
    "ocpp": [[], ["-double"], ["-quad"], ["-ls"], ["-vec"], ["-sts"], ["-lazyselect"], ["-fm", "def"], ["-ec"],
             ["-it"], ["-double", "-ls"], ["-inpl"]],
}
OTHER_CONTEXTS = [[], ["-double"], ["-vec"]]

# the lines that spell the options, or that change from one run to the next
SIGNED = re.compile(r"Compilation options|Code generated with|compile_options|Generated by|^// name:|^// version:|"
                    r"ModuleID|source_filename|time \(ms\)")
# an options line : from -lang to the end of the string or of the comment
OPTIONS = re.compile(r"-lang [^\"\\'\n]*")


# The flags of the scoped options, which the compiler reads through global::optionApplies only
# (kScopedOptions, global.cpp) : a direct read elsewhere could apply an option where the matrix,
# and thus compile_options, says it does not. The flags that hold a value (a threshold) may be
# read for it, not tested for the option itself (> 0).
SCOPED_FLAGS = ["gCallMemo", "gInlineMath", "gSettledRegime", "gGuardedTemps", "gFamilies", "gLazySelect",
                "gSelectN", "gIIRTransposed", "gLoopSplit", "gReassoc", "gRingPreload", "gGateEquiv", "gLowerSums",
                "gMatrixRows", "gCut", "gColumnFir"]
VALUE_FLAGS = ["gStagingOps", "gTempOps", "gMinDelay", "gFPGAMemoryThreshold"]
# the reads that do not decide an option : the markings of the shared compute form only set
# properties (the emission asks the matrix), compileOCPP routes -vec to -ls
ALLOWED_READS = {("compiler/generator/computeForm.cpp", "gCallMemo"), ("compiler/generator/computeForm.cpp", "gInlineMath"),
                 ("compiler/libcode.cpp", "gLoopSplit")}


def direct_reads(files):
    """the reads of a scoped flag that bypass optionApplies : (file, line number, line)"""
    flag = re.compile(r"\b(" + "|".join(SCOPED_FLAGS) + r")\b")
    value_test = re.compile(r"\b(" + "|".join(VALUE_FLAGS) + r")\s*(>|>=|!=|==)\s*0\b|if\s*\(\s*(gGlobal->)?("
                            + "|".join(VALUE_FLAGS) + r")\s*\)")
    found = []
    for name, text in files:
        for k, line in enumerate(text.splitlines(), 1):
            code = line.split("//")[0]
            for m in flag.finditer(code):
                if (name, m.group(1)) not in ALLOWED_READS:
                    found.append((name, k, line.strip()))
            if value_test.search(code):
                found.append((name, k, line.strip()))
    return found


def compiler_sources(repo):
    for path in sorted((repo / "compiler").rglob("*")):
        if path.suffix in (".cpp", ".hh", ".h") and path.name not in ("global.cpp", "global.hh") and path.is_file():
            yield str(path.relative_to(repo)), path.read_text(errors="replace")


def options_of(text):
    """the options of a code, the same in every spelling, or a refusal (str)"""
    # the name of an LLVM module is the options followed by ', v<version>'
    found = {tuple(re.sub(r",\s*v[0-9][\w.\-]*\s*$", "", m.group(0)).split()) for m in OPTIONS.finditer(text)}
    if not found:
        return "no options line"
    if len(found) > 1:
        return f"{len(found)} different options lines : " + " | ".join(" ".join(f) for f in sorted(found))
    return set(found.pop())


def strip(text):
    return "\n".join(l for l in text.splitlines() if not SIGNED.search(l))


class Faust:
    def __init__(self, faust, llvm_dis, env):
        self.faust, self.llvm_dis, self.env = faust, llvm_dis, env

    def compile(self, lang, options, dsp, out):
        cmd = [str(self.faust), "-lang", lang] + options + [str(dsp), "-o", str(out)]
        r = subprocess.run(cmd, capture_output=True, text=True, env=self.env, timeout=600)
        if r.returncode != 0:
            return None, (r.stderr.strip().splitlines() or ["?"])[0]
        if lang == "llvm":
            r = subprocess.run([self.llvm_dis, str(out), "-o", "-"], capture_output=True, text=True)
            if r.returncode != 0:
                return None, "llvm-dis : " + r.stderr.strip()
            return r.stdout, None
        return out.read_text(errors="replace"), None


def check(faust, lang, context, row, temp):
    """a refusal (str), a skip ('SKIP ...'), a note ('NOTE ...') or '' when it holds, and whether
    the option applies (named, the code changed)"""
    flag, on, off, programs, conflicts, witness = row
    differs, named, compiled = False, set(), 0
    for program in programs:
        dsp = Path(temp) / f"{program}.dsp"
        stem = Path(temp) / f"{lang}-{flag}-{program}-{'_'.join(context)}"
        a, why_a = faust.compile(lang, context + on, dsp, stem.with_suffix(".on"))
        b, why_b = faust.compile(lang, context + off, dsp, stem.with_suffix(".off"))
        if a is None and b is None:
            continue
        if a is None or b is None:
            return f"{program} refused with the option {'on' if a is None else 'off'} only : {why_a or why_b}", False
        compiled += 1
        oa, ob = options_of(a), options_of(b)
        for o in (oa, ob):
            if isinstance(o, str):
                return f"{program} : {o}", False
        if flag in ob:
            return f"{program} : named with the option off", False
        for o in (oa, ob):
            if ("-fam" in o) != ("-fam-split" in o):
                return f"{program} : -fam and -fam-split not named together", False
        differs = differs or strip(a) != strip(b)
        named.add(flag in oa)
    if compiled == 0:
        return f"SKIP refused : {why_a}", False
    if len(named) > 1:
        return "named for one program and not for another", False
    named = named.pop()
    if differs and not named:
        return "changes the code, not named", False
    if named and not differs:
        return ("named, the code does not change" if witness else "NOTE named, no witness of a change"), False
    return "", named


def self_test(faust, temp):
    """the comparison fails on a code altered on purpose"""
    dsp = Path(temp) / "smooth.dsp"
    a, why = faust.compile("cpp", [], dsp, Path(temp) / "self-test")
    if a is None:
        return f"the program of the self-test is refused : {why}"
    # one digit of the first real constant of the code changed
    lines = a.splitlines()
    k = next((i for i, l in enumerate(lines) if re.search(r"\d\.\d", l) and not SIGNED.search(l)), None)
    if k is None:
        return "the program of the self-test has no real constant"
    m = re.search(r"\d\.(\d)", lines[k])
    digit = "1" if m.group(1) != "1" else "2"
    changed = lines[k][:m.start(1)] + digit + lines[k][m.end(1):]
    altered = "\n".join(lines[:k] + [changed] + lines[k + 1:])
    if strip(a) == strip(altered):
        return "an altered code is not seen as different"
    o = options_of(a)
    if isinstance(o, str) or "-st" not in o:
        return "the options of the default C++ code do not name -st"
    unnamed = a.replace(" -st ", " ")
    o = options_of(unnamed)
    if isinstance(o, str) or "-st" in o:
        return "compile_options without -st is read as naming it"
    return ""


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--llvm-dis", default=shutil.which("llvm-dis"), help="disassembler of the llvm backend")
    parser.add_argument("-j", type=int, default=os.cpu_count() or 4)
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    env = dict(os.environ)
    if "FAUST_LIB_PATH" not in env and (repo / "libraries/stdfaust.lib").exists():
        env["FAUST_LIB_PATH"] = str(repo / "libraries")

    version = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout
    commit = next((l for l in version.splitlines() if l.startswith("Source commit")), "Source commit: ?")
    print(f"{args.faust} : {commit}")
    embedded = [l.strip()[len("DSP to "):] for l in version.splitlines() if l.strip().startswith("DSP to ")]
    langs = [LANGS[n] for n in embedded if n in LANGS]
    if "llvm" in langs and not args.llvm_dis:
        print("llvm : not checked, no llvm-dis (--llvm-dis)")
        langs.remove("llvm")
    if "cpp" not in langs:
        print("NOT A VERDICT : the compiler has no C++ backend")
        sys.exit(2)

    # no scoped flag read but through the matrix ; the check must first see a planted read
    planted = [("compiler/generator/x.cpp", "if (gGlobal->gGuardedTemps) {\n    if (gGlobal->gTempOps > 0) {")]
    if len(direct_reads(planted)) != 2:
        print("FAIL self-test : a direct read of a scoped flag is not seen")
        sys.exit(1)
    reads = direct_reads(compiler_sources(repo))
    for name, k, line in reads:
        print(f"FAIL {name}:{k} reads a scoped flag without optionApplies : {line}")
    if reads:
        sys.exit(1)
    print("ok   sources : every scoped option is decided through optionApplies")

    faust = Faust(args.faust, args.llvm_dis, env)
    with tempfile.TemporaryDirectory(prefix="faust-scoped-options-") as temp:
        for name, source in PROGRAMS.items():
            if isinstance(source, Path):
                source = (repo / source).read_text()
            (Path(temp) / f"{name}.dsp").write_text(source)
        for name in PROGRAMS:
            for lang in ("cpp", "ocpp"):
                code, why = faust.compile(lang, [], Path(temp) / f"{name}.dsp", Path(temp) / f"{name}.{lang}")
                if code is None:
                    print(f"FAIL the program {name} is refused by {lang} : {why}")
                    sys.exit(1)
        why = self_test(faust, temp)
        if why:
            print(f"FAIL self-test : {why}")
            sys.exit(1)
        print("ok   self-test : an altered code differs, an option left out is not named")

        jobs = []
        for lang in langs:
            for context in CONTEXTS.get(lang, OTHER_CONTEXTS):
                for row in ROWS:
                    if not set(context) & row[4]:
                        jobs.append((lang, context, row))
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.j) as ex:
            verdicts = list(ex.map(lambda j: check(faust, j[0], j[1], j[2], temp), jobs))

    fails, notes, skipped, held = [], [], 0, 0
    by_config, applied = {}, set()
    for (lang, context, row), (v, applies) in zip(jobs, verdicts):
        if applies:
            applied.add((row[0], lang, " ".join(context)))
        key = (lang, " ".join(context) or "(default)")
        stat = by_config.setdefault(key, [0, 0, 0])
        if v.startswith("SKIP"):
            skipped += 1
            stat[1] += 1
        elif v.startswith("NOTE"):
            notes.append(f"{lang} {key[1]} {row[0]} : {v[5:]}")
            stat[0] += 1
            held += 1
        elif v:
            fails.append(f"{lang} {key[1]} {row[0]} : {v}")
            stat[2] += 1
        else:
            stat[0] += 1
            held += 1
    for (lang, ctx), (ok, skip, bad) in by_config.items():
        print(f"{'ok  ' if not bad else 'FAIL'} {lang:8s} {ctx:12s} {ok} options checked"
              + (f", {skip} refused by the backend in this context" if skip else "") + (f", {bad} failed" if bad else ""))
    for flag, *_ in ROWS:
        for lang, ctx in APPLIES_AT.get(flag, []):
            if lang in langs and (flag, lang, ctx) not in applied:
                fails.append(f"{lang} {ctx or '(default)'} {flag} : does not apply, where it must (APPLIES_AT)")
    for n in notes:
        print(f"note {n}")
    for f in fails:
        print(f"FAIL {f}")
    print(f"{len(jobs)} pairs of codes : {held} hold, {len(fails)} fail, {skipped} refused by the backend "
          f"({len(langs)} backends, {len(ROWS)} scoped options)")
    if fails:
        sys.exit(1)
    print("compile_options names a scoped option exactly when the option shapes the code.")


if __name__ == "__main__":
    main()
