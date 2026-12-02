#!/usr/bin/env python3
"""The option panel : every option of the compiler on a panel of programs.

Each variant of variants.tsv is compiled on every program of the panel, for each backend and
precision, and compared with the default compilation of the same backend and precision.

The inventory (always) : every option of `faust -h` and of the parser of compiler/global.cpp is
covered by a variant, or listed in excluded.tsv with its reason. An option added to the
compiler without a line here fails the panel.

The crash stage (--stage crash) : the compiler alone. A run is OK, REFUSED (an error message,
exit status 1), ASSERT (an assertion or a stack trace), MEMORY (beyond --memory GB of address
space, 8 by default, on Linux), SIGNAL (killed by a signal) or TIMEOUT (--timeout seconds, 300 by
default, or the compiler's own -t limit, SIGALRM). Defects : every ASSERT, MEMORY, SIGNAL and
TIMEOUT of a variant that the default compilation does not have, and every refusal of a program
that the default compilation accepts. The refusals of a variant on a backend outside its scope
(variants.tsv) are the expected answers, counted apart. The defects of the default compilation
itself are listed apart. With --ref <faust>, a trusted compiler (master-dev) compiles every defect
and every refusal again : a case is old when the reference does not accept it either, new when the
reference accepts it or does not know the option ; only the new defects fail the panel
(<out>/crash-ref.tsv lists the verdicts).

The values stage (--stage values) : the variants marked =, ~ or ≠, on the programs the default
compilation accepts. The program is compiled with the impulse driver of tests/impulse-tests,
whose responses are printed in %a and not normalized, by a C++ compiler at --cxx-opt (-O1) with
-ffp-contract=off, and run for --samples samples (60000 by default, as in the impulse suite :
four passes, the last two polyphonic, the second on random inputs). A variant whose code is the default code
(the lines that name the options left out) passes without running. Otherwise :
  =  the response must be the default response, to the bit ;
  ~  at the first sample where they differ, the two values must agree within 8 units in the
     last place of the precision, relative to the peak of the response (judged in absolute : a
     value near zero is judged against the peak, not against itself) ; what follows a legal first divergence is not judged (a recursion amplifies it) ;
     A divergence beyond 8 units that examined.tsv explains, for its variant, program and
     precision, is EXAMINED up to the ceiling of its line, and SUSPECT beyond ;
  ≠  recorded : the first divergence and the largest difference.

Results : <out>/crash.tsv, <out>/values.tsv, and a summary on the standard output. The exit
status is 1 when a defect is found, 2 when the panel could not judge (no program, a default
compilation that fails everywhere, an exception of the harness : HARNESS-ERROR, recorded in its
case). <out>/values-partial.tsv receives the lines of the values stage as the programs complete.
"""

import argparse
import concurrent.futures as cf
import hashlib
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]

HELP_OPTION = re.compile(r"^\s+(-[a-zA-Z0-9][a-zA-Z0-9-]*)")
PARSER_OPTION = re.compile(r'isCmd\((?:argv\[i\]|arg), "(-[a-zA-Z0-9][a-zA-Z0-9-]*)"')
# the exits of the options that print and stop on purpose
BENIGN = re.compile(r"Dump normal form finished")
# the lines of the generated code that spell the options : left out when two codes are compared
SIGNED = re.compile(r"Compilation options|Code generated with|compile_options|^// name:|^// version:")


def read_tsv(path, ncols):
    rows = []
    for line in path.read_text().splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) != ncols:
            raise SystemExit(f"{path.name} : {ncols} columns expected : {line!r}")
        rows.append(cols)
    return rows


def inventory(faust, variants, excluded):
    """the options of the help and of the parser, against the variants and the exclusions"""
    helptext = subprocess.run([str(faust), "-h"], capture_output=True, text=True).stdout
    found = {m.group(1) for line in helptext.splitlines() if (m := HELP_OPTION.match(line))}
    parser = (REPO / "compiler/global.cpp").read_text()
    found |= set(PARSER_OPTION.findall(parser))
    covered = set()
    for v in variants:
        covered |= set(v["covers"].split())
    covered |= {row[0] for row in excluded}
    missing = sorted(found - covered)
    unknown = sorted(covered - found)
    return found, missing, unknown


# the synthetic programs : a sum of N members of one form, fed by one source, every member with
# coefficients of its own (sliders whose initial values differ, so that the values stage sees
# them) : the shapes that the sum families of ocpp plan
MEMBERS = {
    "gain": "*(c(j))",
    "pole": "fi.pole(0.9 + 0.1 * c(j))",
    "biquad": "fi.tf22t(1, c(j), 0.3, 0.5 * c(j), 0.2)",
    "tf2": "fi.tf2(c(j), 0.2, 0.3, 0.4 * c(j), 0.1)",
    "nfc2": "nfc2(c(j), 0.2 * c(j))",
    "nfc1": "nfc1(c(j))",
    "resonator": "fi.resonbp(200 + 400 * c(j) * 10, 5, 1)",
    "comb": "fi.fb_comb(64, 8 + j, 0.5, c(j))",
    "delay": "@(j + 1) : *(c(j))",
    "vdelay": "de.fdelay(64, 4 + 40 * c(j))",
    "sine": "*(c(j)) : sin",
    "smooth": "si.smooth(0.9 + 0.1 * c(j))",
    "osc": "*(os.osc(100 + 1000 * c(j)))",
    "select": "_ <: select2(c(j) > 0.15, *(c(j)), fi.pole(c(j)))",
}
SOURCES = {
    "input": "_ <: ",
    "inputs": "_, _ :> _ <: ",
    "noise": "no.noise <: ",
    "filtered": "fi.lowpass(1, 1000) <: ",
    "own": "",
}
SYNTH_HEAD = ('import("stdfaust.lib");\n'
              'c(j) = hslider("c%j", 0.1 + 0.04 * j, 0, 0.5, 0.001);\n'
              'int1 = +~_;\n'
              r"nfc2(c1, c2) = (\(fb, x).(x - fb)) ~ (int1 <: (mem : int1 : *(c2)), *(c1) :> _);" "\n"
              r"nfc1(c1) = (\(fb, x).(x - fb)) ~ (int1 : *(c1));" "\n")


def synthetic(args):
    d = args.out / "synthetic"
    d.mkdir(parents=True, exist_ok=True)
    files = []
    for m, member in MEMBERS.items():
        for s, source in SOURCES.items():
            for n in (4, 8):
                if s == "own":
                    process = f"process = par(j, {n}, {member}) :> _;"
                else:
                    process = f"process = {source}par(j, {n}, {member}) :> _;"
                f = d / f"fam_{m}_{s}_{n}.dsp"
                f.write_text(SYNTH_HEAD + process + "\n")
                files.append(f)
    return files


def corpus(args):
    if args.corpus:
        files = [Path(l.strip()) for l in Path(args.corpus).read_text().splitlines() if l.strip()]
    else:
        out = subprocess.run(["git", "-C", str(REPO), "ls-files", "tests/impulse-tests/dsp/*.dsp", "examples/*.dsp"], capture_output=True, text=True, check=True).stdout
        files = [Path(l) for l in out.splitlines()]
    files = [(REPO / f) if not f.is_absolute() else f for f in files]
    if not args.no_synthetic:
        files += synthetic(args)
    if args.only:
        files = [f for f in files if re.search(args.only, str(f))]
    return files


def classify(rc, err, timed_out):
    if timed_out:
        return "TIMEOUT", ""
    first = next((l for l in err.splitlines() if l.strip()), "")
    if "bad_alloc" in err or "out of memory" in err.lower():
        return "MEMORY", first[:200]
    sig = -rc if rc < 0 else (rc - 128 if rc > 128 else 0)
    if sig == 14:
        return "TIMEOUT", "the compiler's own time limit (-t, SIGALRM)"
    if sig:
        return "SIGNAL", f"signal {sig} {first}"[:200]
    if "ASSERT" in err or "stack trace" in err:
        line = next((l for l in err.splitlines() if "ASSERT" in l), first)
        return "ASSERT", line[:200]
    if rc != 0 and not BENIGN.search(err):
        return "REFUSED", first[:200]
    return "OK", ""


def limit_memory(gigabytes):
    def apply():
        try:
            import resource
            lim = int(gigabytes * 2**30)
            resource.setrlimit(resource.RLIMIT_AS, (lim, lim))
        except (ValueError, OSError, ImportError):
            pass  # macOS does not bound the address space
    return apply


def read_ends(path, size=65536):
    with open(path, "rb") as fh:
        head = fh.read(size)
        fh.seek(0, os.SEEK_END)
        n = fh.tell()
        tail = b""
        if n > size:
            fh.seek(max(size, n - size))
            tail = fh.read()
    return (head + b"\n" + tail).decode(errors="replace")


def compile_faust(args, prog, lang, prec, variant, work, arch=None, faust=None):
    """the compiler on a copy of the program in its own directory ; returns (class, message, seconds, code)"""
    src = work / prog.name
    shutil.copyfile(prog, src)
    # -quad is a precision : it replaces the precision of the leg
    precision = [] if "-quad" in variant.split() else ["-" + prec]
    cmd = [str(faust or args.faust), "-lang", lang, *precision, *variant.split(), "-I", str(prog.parent)]
    if arch:
        cmd += ["-i", "-A", str(REPO / "architecture"), "-a", str(arch)]
    cmd += [prog.name, "-o", "generated.cpp"]
    env = dict(os.environ, FAUST_LIB_PATH=str(args.lib))
    t0 = time.time()
    # the standard output is not read (-d, -norm, -tg... print a lot on a large program) ; the
    # error channel goes to a file, of which the head and the tail are read ; the compiler's
    # address space is bounded, so that one compilation cannot take the machine
    errfile = work / "stderr.txt"
    with open(errfile, "wb") as ef:
        try:
            r = subprocess.run(cmd, cwd=work, stdout=subprocess.DEVNULL, stderr=ef, timeout=args.timeout, env=env,
                               start_new_session=True, preexec_fn=limit_memory(args.memory))
            rc, to = r.returncode, False
        except subprocess.TimeoutExpired:
            rc, to = -9, True
    err = read_ends(errfile)
    cls, msg = classify(rc, err, to)
    code = None
    if cls == "OK" and (work / "generated.cpp").exists():
        code = (work / "generated.cpp").read_text(errors="replace")
    return cls, msg, time.time() - t0, code


def code_hash(code):
    h = hashlib.sha256()
    for line in code.splitlines():
        if not SIGNED.search(line):
            h.update(line.encode())
            h.update(b"\n")
    return h.hexdigest()


# ---------------------------------------------------------------------------------------------
# the crash stage


def crash_task(args, prog, lang, prec, variant, faust=None):
    with tempfile.TemporaryDirectory(prefix="option-panel-") as temp:
        cls, msg, sec, _ = compile_faust(args, prog, lang, prec, variant, Path(temp), faust=faust)
    return (lang, prec, variant, prog, cls, msg, sec)


# the reference does not know the option : its refusal says nothing of the program
UNKNOWN_OPTION = re.compile(r"unrecognized option|unknown option|invalid option", re.I)


def reference_verdicts(args, cases):
    """the cases (lang, prec, variant, prog) compiled again by the reference ; returns
    {case: 'old' | 'new' | 'unknown option'} : old when the reference does not accept either"""
    if not args.ref or not cases:
        return {}
    print(f"the reference : {len(cases)} cases compiled again by {args.ref}", flush=True)
    verdicts = {}
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        futures = [pool.submit(crash_task, args, prog, lang, prec, variant, args.ref) for (lang, prec, variant, prog) in cases]
        for f in cf.as_completed(futures):
            lang, prec, variant, prog, cls, msg, _ = f.result()
            if cls == "REFUSED" and UNKNOWN_OPTION.search(msg):
                v = "unknown option"
            else:
                v = "new" if cls == "OK" else "old"
            verdicts[(lang, prec, variant, prog)] = (v, cls, msg)
    return verdicts


def crash_stage(args, variants, programs):
    tasks = []
    for lang in args.langs:
        for prec in args.precisions:
            for prog in programs:
                tasks.append((prog, lang, prec, ""))
                for v in variants:
                    tasks.append((prog, lang, prec, v["variant"]))
    print(f"crash stage : {len(tasks)} compilations ({len(programs)} programs, {len(variants)} variants and the "
          f"default, backends {' '.join(args.langs)}, precisions {' '.join(args.precisions)}, {args.jobs} jobs)",
          flush=True)
    results = {}
    done = 0
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        futures = [pool.submit(crash_task, args, *t) for t in tasks]
        for f in cf.as_completed(futures):
            lang, prec, variant, prog, cls, msg, sec = f.result()
            results[(lang, prec, variant, prog)] = (cls, msg, sec)
            done += 1
            if done % 5000 == 0:
                print(f"  {done} / {len(tasks)}", flush=True)
    out = args.out / "crash.tsv"
    with out.open("w") as fh:
        fh.write("lang\tprecision\tvariant\tprogram\tclass\tseconds\tmessage\n")
        for (lang, prec, variant, prog), (cls, msg, sec) in sorted(results.items(), key=lambda kv: (kv[0][0], kv[0][1], kv[0][2], str(kv[0][3]))):
            fh.write(f"{lang}\t{prec}\t{variant or '(default)'}\t{prog.relative_to(REPO) if prog.is_relative_to(REPO) else prog}\t{cls}\t{sec:.2f}\t{msg}\n")
    # the verdicts
    defects, refusals, base_defects = [], [], []
    base_ok = 0
    for lang in args.langs:
        for prec in args.precisions:
            for prog in programs:
                b = results[(lang, prec, "", prog)][0]
                base_ok += b == "OK"
                if b in ("ASSERT", "SIGNAL", "TIMEOUT", "MEMORY"):
                    base_defects.append((lang, prec, prog, *results[(lang, prec, "", prog)][:2]))
                for v in variants:
                    cls, msg, _ = results[(lang, prec, v["variant"], prog)]
                    if cls in ("ASSERT", "SIGNAL", "TIMEOUT", "MEMORY") and cls != b:
                        defects.append((lang, prec, v["variant"], prog, cls, msg))
                    elif cls == "REFUSED" and b == "OK":
                        refusals.append((lang, prec, v["variant"], prog, msg))
    rel = lambda p: p.relative_to(REPO) if p.is_relative_to(REPO) else p
    scope = {v["variant"]: v["scope"] for v in variants}
    # a refusal outside the scope of the variant is the expected answer of the backend
    expected = [r for r in refusals if scope[r[2]] not in ("all", r[0])]
    refusals = [r for r in refusals if scope[r[2]] in ("all", r[0])]
    ref = reference_verdicts(args, sorted({d[:4] for d in defects} | {r[:4] for r in refusals},
                                          key=lambda c: (c[0], c[1], c[2], str(c[3]))))
    tag = lambda c: f" [reference : {ref[c][0]}, {ref[c][1]}]" if c in ref else ""
    if ref:
        with (args.out / "crash-ref.tsv").open("w") as fh:
            fh.write("lang\tprecision\tvariant\tprogram\tverdict\tclass\tmessage\n")
            for c, (v, cls, msg) in sorted(ref.items(), key=lambda kv: (kv[0][0], kv[0][1], kv[0][2], str(kv[0][3]))):
                fh.write(f"{c[0]}\t{c[1]}\t{c[2]}\t{rel(c[3])}\t{v}\t{cls}\t{msg}\n")
    print(f"default compilation : {base_ok} accepted of {len(programs) * len(args.langs) * len(args.precisions)} ; "
          f"{len(base_defects)} defects of its own")
    for lang, prec, prog, cls, msg in base_defects:
        print(f"  DEFAULT {cls} [{lang} {prec}] {rel(prog)} : {msg}")
    by_variant = {}
    for d in defects:
        by_variant.setdefault(d[2], []).append(d)
    print(f"defects of the variants : {len(defects)} in {len(by_variant)} variants")
    for v, ds in sorted(by_variant.items(), key=lambda kv: -len(kv[1])):
        print(f"  {v} : {len(ds)}")
        if ref:
            n_new = sum(ref.get(d[:4], ("new",))[0] != "old" for d in ds)
            print(f"    new {n_new}, also with the reference {len(ds) - n_new}")
        for lang, prec, var, prog, cls, msg in ds[:args.show]:
            print(f"    {cls} [{lang} {prec}] {rel(prog)} : {msg}{tag((lang, prec, var, prog))}")
    by_variant = {}
    for r in refusals:
        by_variant.setdefault(r[2], []).append(r)
    print(f"refusals of programs the default compilation accepts : {len(refusals)} in {len(by_variant)} variants")
    for v, rs in sorted(by_variant.items(), key=lambda kv: -len(kv[1])):
        print(f"  {v} : {len(rs)}")
        if ref:
            n_new = sum(ref.get(r[:4], ("new",))[0] != "old" for r in rs)
            print(f"    new {n_new}, also with the reference {len(rs) - n_new}")
        for lang, prec, var, prog, msg in rs[:args.show]:
            print(f"    [{lang} {prec}] {rel(prog)} : {msg}{tag((lang, prec, var, prog))}")
    by_variant = {}
    for r in expected:
        by_variant.setdefault(r[2], []).append(r)
    print(f"refusals outside the scope of the variant (expected, with their message) : {len(expected)} in "
          f"{len(by_variant)} variants : " + ", ".join(f"{v} {len(rs)}" for v, rs in sorted(by_variant.items())))
    slow = sorted(((sec, k) for k, (cls, _, sec) in results.items() if cls == "OK"), reverse=True)[:5]
    print("slowest compilations : " + " ; ".join(f"{sec:.1f} s {k[2] or '(default)'} [{k[0]} {k[1]}] {rel(k[3])}" for sec, k in slow))
    if base_ok == 0:
        return 2
    if ref:
        new = [d for d in defects if ref.get(d[:4], ("new",))[0] != "old"]
        print(f"new defects (the reference accepts, or does not know the option) : {len(new)} of {len(defects)}")
        return 1 if new else 0
    return 1 if defects else 0


# ---------------------------------------------------------------------------------------------
# the values stage


def bx_archs(args):
    """the impulse driver printing every sample in %a, without the normalization of tiny values"""
    d = args.out / "archs"
    if d.exists():
        shutil.rmtree(d)
    shutil.copytree(REPO / "tests/impulse-tests/archs", d)
    tools = d / "controlTools.h"
    text = tools.read_text()
    a = 'return (fabs(f) < FAUSTFLOAT(0.000001) ? FAUSTFLOAT(0.0) : f);'
    b = 'printf(" %8.6f", f);'
    if text.count(a) != 1 or text.count(b) != 2:
        raise SystemExit("controlTools.h has changed : the driver in %a cannot be made")
    text = text.replace(a, "return f;").replace(b, 'printf(" %a", (double)f);')
    # the relative includes of the driver, from its own directory in the tree
    src = REPO / "tests/impulse-tests/archs"
    text = re.sub(r'#include "(\.\./[^"]+)"', lambda m: f'#include "{(src / m.group(1)).resolve()}"', text)
    tools.write_text(text)
    # the driver runs four passes of a quarter of its samples : plain, random inputs, and two polyphonic
    arch = d / "impulsearch.cpp"
    text = arch.read_text()
    if text.count("int nbsamples = 60000;") != 1:
        raise SystemExit("impulsearch.cpp has changed : the number of samples cannot be set")
    arch.write_text(text.replace("int nbsamples = 60000;", f"int nbsamples = {args.samples};"))
    return d


def respond(args, archs, prog, lang, prec, variant, work):
    """the response of a compilation : (status, message, code hash, response lines)"""
    cls, msg, _, code = compile_faust(args, prog, lang, prec, variant, work, arch=archs / "impulsearch.cpp")
    if cls != "OK":
        return cls, msg, None, None
    h = code_hash(code)
    return "OK", "", h, None


def run_binary(args, archs, work):
    cxx = [args.cxx, "-std=c++17", args.cxx_opt, "-ffp-contract=off", "-I", str(REPO / "architecture"), "-I", str(archs),
           "-I", str(REPO / "compiler"), "generated.cpp", "-o", "dsp"]
    try:
        r = subprocess.run(cxx, cwd=work, capture_output=True, text=True, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        return "CXX-TIMEOUT", None
    if r.returncode != 0:
        return "CXX-ERROR " + next((l for l in r.stderr.splitlines() if "error" in l), "")[:160], None
    try:
        r = subprocess.run([str(work / "dsp")], cwd=work, capture_output=True, text=True,
                           timeout=args.timeout)
    except subprocess.TimeoutExpired:
        return "RUN-TIMEOUT", None
    if r.returncode != 0:
        return f"RUN-ERROR {r.returncode}", None
    # the driver stops a pass on a NaN or an infinity, in the middle of a line, and says so on its
    # error channel (sound.dsp in single precision : the soundfile buffers, TESTING.md)
    error = next((l.strip() for l in r.stderr.splitlines() if l.startswith("ERROR")), None)
    if error:
        return "RUN-ABORTED " + error, None
    values = []
    for line in r.stdout.splitlines():
        if ":" in line and line.split(":")[0].strip().isdigit():
            values.append([float.fromhex(x) if x.startswith(("0x", "-0x")) else float(x) for x in line.split(":", 1)[1].split()])
    return "OK", values


def judge(effect, prec, base, var, examined=()):
    """the verdict of a response against the default response ; examined : the entries of
    examined.tsv that name this variant, program and precision"""
    if len(base) != len(var) or any(len(a) != len(b) for a, b in zip(base, var)):
        return "DEFECT", "responses of different shapes"
    peak = max((abs(x) for row in base for x in row if math.isfinite(x)), default=0.0)
    first = None
    largest = 0.0
    for i, (ra, rb) in enumerate(zip(base, var)):
        for j, (a, b) in enumerate(zip(ra, rb)):
            same = (a == b) or (math.isnan(a) and math.isnan(b))
            if not same:
                d = abs(a - b) if math.isfinite(a) and math.isfinite(b) else math.inf
                largest = max(largest, d)
                if first is None:
                    first = (i, j, a, b)
    if first is None:
        return "IDENTICAL", ""
    i, j, a, b = first
    eps = 2.0 ** -52 if prec == "double" else 2.0 ** -23
    d = abs(a - b) if math.isfinite(a) and math.isfinite(b) else math.inf
    # in units of the last place of the larger value, or of the peak below it : judged in absolute
    ulps = d / (eps * max(abs(a), abs(b), peak, 1e-300))
    detail = f"first at sample {i} output {j} : {a!r} and {b!r} ({ulps:.3g} ulp) ; largest difference {largest:.3g} ; peak {peak:.3g}"
    if effect == "=":
        return "DEFECT", detail
    if effect == "~":
        if ulps <= 8:
            return "ULP", detail
        # a divergence examined and explained is accepted up to its ceiling, never beyond
        for e in examined:
            if ulps <= e["ceiling"]:
                return "EXAMINED", f"{detail} ; examined, ceiling {e['ceiling']:g} : {e['reason']}"
        return "SUSPECT", detail
    return "DIFFERENT", detail


def examined_for(args, variant, prog, prec):
    """the entries of examined.tsv for one variant, program and precision"""
    return [e for e in args.examined if re.fullmatch(e["variant"], variant) and re.fullmatch(e["program"], prog.name)
            and e["precision"] in ("all", prec)]


def harness_error():
    """the exception being handled, in one line : its type, its message and where it was raised"""
    e = sys.exc_info()[1]
    where = traceback.extract_tb(e.__traceback__)[-1]
    return f"{type(e).__name__}: {str(e)[:200]} (panel.py line {where.lineno})"


def values_task(args, archs, prog, lang, prec, variants, base_hash_cache):
    """the default response, then every variant whose code differs from the default code ; an exception
    of the harness is recorded as the verdict of its case, so that it neither stops the stage nor hides
    the other cases"""
    try:
        return values_cases(args, archs, prog, lang, prec, variants)
    except Exception:
        return [(lang, prec, "(default)", prog, "HARNESS-ERROR", harness_error())]


def values_cases(args, archs, prog, lang, prec, variants):
    rows = []
    with tempfile.TemporaryDirectory(prefix="option-panel-") as temp:
        work = Path(temp) / "default"
        work.mkdir()
        cls, msg, h0, _ = respond(args, archs, prog, lang, prec, "", work)
        if cls != "OK":
            return [(lang, prec, "(default)", prog, "NOT-JUDGED", f"the default compilation : {cls} {msg}")]
        status, base = run_binary(args, archs, work)
        if status != "OK":
            return [(lang, prec, "(default)", prog, "NOT-JUDGED", f"the default response : {status}")]
        rows.append((lang, prec, "(default)", prog, "OK", f"{len(base)} samples"))
        for v in variants:
            vw = Path(temp) / f"v{len(rows)}"
            vw.mkdir()
            try:
                cls, msg, h, _ = respond(args, archs, prog, lang, prec, v["variant"], vw)
                if cls != "OK":
                    rows.append((lang, prec, v["variant"], prog, "NOT-JUDGED", f"{cls} {msg}"))
                elif h == h0:
                    rows.append((lang, prec, v["variant"], prog, "SAME-CODE", ""))
                else:
                    status, resp = run_binary(args, archs, vw)
                    if status != "OK":
                        rows.append((lang, prec, v["variant"], prog, "DEFECT", status))
                    else:
                        verdict, detail = judge(v["effect"], prec, base, resp,
                                                examined_for(args, v["variant"], prog, prec))
                        rows.append((lang, prec, v["variant"], prog, verdict, detail))
            except Exception:
                rows.append((lang, prec, v["variant"], prog, "HARNESS-ERROR", harness_error()))
            shutil.rmtree(vw, ignore_errors=True)
    return rows


def values_stage(args, variants, programs):
    judged = [v for v in variants if v["effect"] in ("=", "~", "≠")]
    archs = bx_archs(args)
    tasks = [(prog, lang, prec) for lang in args.langs for prec in args.precisions for prog in programs]
    print(f"values stage : {len(tasks)} default responses, {len(judged)} variants each ({args.samples} samples, "
          f"{args.cxx} {args.cxx_opt} -ffp-contract=off, {args.jobs} jobs)", flush=True)
    rows = []
    rel = lambda p: p.relative_to(REPO) if p.is_relative_to(REPO) else p
    line = lambda r: f"{r[0]}\t{r[1]}\t{r[2]}\t{rel(r[3])}\t{r[4]}\t{r[5]}\n"
    # the rows are also written as the programs complete : a stage that is stopped keeps what it judged
    partial = (args.out / "values-partial.tsv").open("w")
    partial.write("lang\tprecision\tvariant\tprogram\tverdict\tdetail\n")
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        futures = {}
        for prog, lang, prec in tasks:
            vs = [v for v in judged if v["scope"] in ("all", lang)]
            futures[pool.submit(values_task, args, archs, prog, lang, prec, vs, None)] = (prog, lang, prec)
        for k, f in enumerate(cf.as_completed(futures)):
            try:
                new = f.result()
            except Exception:
                prog, lang, prec = futures[f]
                new = [(lang, prec, "(default)", prog, "HARNESS-ERROR", harness_error())]
            rows += new
            partial.write("".join(line(r) for r in new))
            partial.flush()
            if (k + 1) % 50 == 0:
                errors = sum(r[4] == "HARNESS-ERROR" for r in rows)
                print(f"  {k + 1} / {len(futures)} programs ({time.strftime('%H:%M')}"
                      + (f", {errors} harness errors" if errors else "") + ")", flush=True)
    partial.close()
    out = args.out / "values.tsv"
    with out.open("w") as fh:
        fh.write("lang\tprecision\tvariant\tprogram\tverdict\tdetail\n")
        for r in sorted(rows, key=lambda r: (r[0], r[1], r[2], str(r[3]))):
            fh.write(line(r))
    counts = {}
    for r in rows:
        counts.setdefault(r[2], {}).setdefault(r[4], 0)
        counts[r[2]][r[4]] += 1
    order = ["SAME-CODE", "IDENTICAL", "ULP", "EXAMINED", "DIFFERENT", "SUSPECT", "DEFECT", "NOT-JUDGED",
             "HARNESS-ERROR"]
    print("variant\t" + "\t".join(order))
    for v in ["(default)"] + [v["variant"] for v in judged]:
        c = counts.get(v, {})
        if v == "(default)":
            print(f"(default)\tOK {c.get('OK', 0)}, not judged {c.get('NOT-JUDGED', 0)}, "
                  f"harness errors {c.get('HARNESS-ERROR', 0)}")
            continue
        print(v + "\t" + "\t".join(str(c.get(k, 0)) for k in order))
    bad = [r for r in rows if r[4] in ("DEFECT", "SUSPECT")]
    print(f"defects {sum(r[4] == 'DEFECT' for r in rows)}, suspects {sum(r[4] == 'SUSPECT' for r in rows)}")
    for r in bad[:args.show * 10]:
        print(f"  {r[4]} [{r[0]} {r[1]}] {r[2]} {rel(r[3])} : {r[5]}")
    errors = [r for r in rows if r[4] == "HARNESS-ERROR"]
    print(f"harness errors {len(errors)}")
    for r in errors[:args.show * 10]:
        print(f"  HARNESS-ERROR [{r[0]} {r[1]}] {r[2]} {rel(r[3])} : {r[5]}")
    if errors or not any(r[4] == "OK" and r[2] == "(default)" for r in rows):
        return 2
    return 1 if bad else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=REPO / "build/bin/faust")
    parser.add_argument("--ref", type=Path, help="crash stage : a trusted compiler, that compiles again every "
                        "defect and every refusal, to tell the new ones from the old")
    parser.add_argument("--lib", type=Path, default=os.environ.get("FAUST_LIB_PATH", REPO / "libraries"))
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxx-opt", default="-O1", help="the optimization of the C++ compiler (values stage) : "
                        "-O0 compiles faster ; the default and the variants are compiled alike")
    parser.add_argument("--stage", choices=["inventory", "crash", "values"], default="crash")
    parser.add_argument("--langs", nargs="+", default=["cpp", "ocpp"])
    parser.add_argument("--precisions", nargs="+", default=["double", "single"])
    parser.add_argument("--corpus", help="a file listing the programs, one path per line (default : the impulse "
                        "suite and the examples, by git ls-files)")
    parser.add_argument("--no-synthetic", action="store_true", help="without the synthetic programs of the families")
    parser.add_argument("--only", help="a regular expression on the paths of the programs")
    parser.add_argument("--variants", help="a regular expression on the variants")
    parser.add_argument("--table", type=Path, default=HERE / "variants.tsv", help="the table of the variants")
    parser.add_argument("--examined", dest="examined_table", type=Path, default=HERE / "examined.tsv",
                        help="values stage : the divergences examined and explained, each up to its ceiling")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--memory", type=float, default=8, help="the address space of a compilation, in GB")
    parser.add_argument("--samples", type=int, default=60000, help="values stage : the samples of the "
                        "impulse driver, in four passes (60000, as in the impulse suite)")
    parser.add_argument("--show", type=int, default=5, help="examples printed per variant")
    parser.add_argument("--out", type=Path, default=Path("option-panel-out"))
    args = parser.parse_args()
    args.faust = args.faust.resolve()
    args.ref = args.ref.resolve() if args.ref else None
    args.lib = Path(args.lib).resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)

    variants = [dict(zip(["variant", "effect", "scope", "covers"], row)) for row in read_tsv(args.table, 4)]
    excluded = read_tsv(HERE / "excluded.tsv", 2)
    args.examined = [dict(zip(["variant", "program", "precision", "ceiling", "reason"], row))
                     for row in read_tsv(args.examined_table, 5)]
    for e in args.examined:
        e["ceiling"] = float(e["ceiling"])
    version = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout
    print(f"{args.faust} : " + next((l for l in version.splitlines() if l.startswith("Source commit")),
                                    "no Source commit line"))
    if args.ref:
        rv = subprocess.run([str(args.ref), "--version"], capture_output=True, text=True).stdout
        print(f"reference {args.ref} : " + next((l for l in rv.splitlines() if l.startswith("Source commit")),
                                                "no Source commit line"))
    print(f"libraries : {args.lib} {subprocess.run(['git', '-C', str(args.lib), 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True).stdout.strip()}")
    found, missing, unknown = inventory(args.faust, variants, excluded)
    print(f"inventory : {len(found)} options in the help and the parser ; {len(variants)} variants ; "
          f"{len(missing)} not covered ; {len(unknown)} covered but unknown")
    for o in missing:
        print(f"  NOT COVERED {o}")
    for o in unknown:
        print(f"  UNKNOWN {o}")
    status = 1 if missing or unknown else 0
    if args.stage == "inventory":
        sys.exit(status)
    if args.variants:
        variants = [v for v in variants if re.search(args.variants, v["variant"])]
    programs = corpus(args)
    if not programs:
        print("no program : nothing judged")
        sys.exit(2)
    stage = crash_stage if args.stage == "crash" else values_stage
    sys.exit(max(status, stage(args, variants, programs)))


if __name__ == "__main__":
    main()
