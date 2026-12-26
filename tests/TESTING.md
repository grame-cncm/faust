# Testing the Faust compiler

This document states what has to be checked before a compiler change is
trusted, and how to run each check so that its result means something.

## The four criteria, in order of importance

1. **Accept and reject.** Every correct program must compile, every
   incorrect program must be rejected, and both in a reasonable time.
2. **Preserve the semantics.** Whatever the compiler's internal
   strategies and whatever the compilation options, a given program must
   produce the same samples, within the tolerances stated in "What
   conforming means numerically" below.
3. **Speed of the generated code.**
4. **Speed of compilation** — a real criterion, the least critical of the
   four.

This document covers criteria 1 and 2. Criteria 3 and 4 obey different
rules (paired measurement, named C++ judges, reserved machines) and belong
to a separate document. Gate 8 is the one exception : it does not measure
the speed of compilation, it only checks that a change does not pass a
ceiling. `AGENTS.md` lists the gates to run for each kind of change.

A fifth property is checked by its own gate (Gate 3) : **the emitted code
is reproducible** — for one commit of the compiler and one program it is
the same, byte for byte, whatever C++ compiler built faust on one machine.
Between machines, only the constants the compiler folds through the host's
libm may differ (see Gate 3).

A sixth property is checked by Gate 4 : **the generated code never reads
or writes outside the memory it owns**, whatever the control values, the
audio inputs and the C++ compiler options. It is a security requirement,
since a Faust program may come from an untrusted source, and it must hold
even where the semantics are no longer defined (a control value outside
its declared range, a NaN, `-ffast-math`).

> **The central invariant.** There is **one** reference set. It is
> produced once, by a trusted compiler, under the default options, and
> *every* option set of the compiler under test is compared against it.
> Not one reference set per backend, not one per mode. That is what
> criterion 2 says: the semantics depend neither on the backend, nor on
> vectorisation, nor on the scheduling strategy. A reference set per
> option would only check each option against itself.

## The contract of a gate

A gate is a script whose verdict can be trusted without reading its log.
Every gate, and every script a gate calls, satisfies the rules below. A
gate that breaks one of them is a defect of the gate, whatever its
verdict.

1. **The verdict is the exit code.** A gate exits 0 only when it passed,
   and a script that compares (an output, a fingerprint) exits non-zero
   on a difference. A line such as `diff a b ; echo Done` is not a
   comparison.
2. **A failure on either side is not an identity.** A comparison counts
   only the outputs both sides produced. When a generation, a compilation
   or a run fails on one side or both, the gate reports it, and it does
   not conclude "same". Two identical failure markers are not two
   identical outputs.
3. **A gate names and checks its inputs.** It prints the `Source commit:`
   line of every binary, and the path and sha of the library it uses. It
   passes that library explicitly (`-I` and `FAUST_LIB_PATH`) and refuses
   to run when it does not contain `stdfaust.lib`: the library installed
   on a machine is not the library of the tree. It prints how many
   programs it compared, and fails when that number is zero.
4. **A verdict is qualified.** An expected refusal is a refusal by the
   certification, recognised by its message. A syntax error, an unknown
   symbol, a missing library or a crash of the compiler (a signal, an
   assertion) is a failure of the gate, never an expected refusal.
5. **A comparison checks what it claims.** A partial comparison checks
   the number of samples it expects. A tolerance stated for a program
   applies to every leg of the same precision.
6. **A gate exercises the controls.** The certification decides on the
   whole range of each control, not on its default value: a gate that
   checks semantics also runs each program with its controls at other
   values inside their ranges, and at both bounds.
7. **Every test is run, and what is not a gate says so.** A test script
   that no gate or target runs is attached to one. The snapshots of
   `tests/impulse-tests/reference` (`.sig`, `.fir`, `.cpp1`) are not a
   gate: no verdict depends on them, and their scripts only print the
   differences.
8. **An accepted failure is not a regression.** A program enters the list
   of accepted failures only when the reference compiler fails it too, or
   when the difference is stated and approved. A program that passes with
   `master-dev` and fails with the branch is a defect of the branch.

Before a gate is trusted, it is made to fail once: an output altered on a
value, a program refused for a wrong reason, an empty corpus. Each must
turn its verdict into a failure.

## Gate 1 — the impulse suite

Reference responses are versioned in the repository, so this gate needs no
trusted compiler and is re-derivable from the commit alone.

```sh
make -C tests/impulse-tests clean-ir    # discard the previous run
make -C tests/impulse-tests all         # everything (long)
make -C tests/impulse-tests help        # what else can be run
```

The impulse suite and the library gate select their compiler by **opposite defaults**, which is
worth knowing before reading any result:

| gate | variable | default |
| :--- | :------- | :------ |
| impulse suite | `FAUST` | `../../build/bin/faust` — the tree you are in |
| library specs | `FAUST` | `faust` — the one in the `PATH`, i.e. installed |

So the same `make` command tests a different binary in each. Name the
binary explicitly in both, and have the report say which one was judged.

`all` chains seventeen targets: `cpp`, `cpp1`, `ocpp`, `c`, `c1`, `mute`,
`wasm`, `wast`, `llvm`, `llvm1`, `interp`, `interp1`, `rust`, `dlang`,
`nnx`, `linen`, `julia`. Several need toolchains that are not installed
everywhere, so running a subset is normal — but choose it knowingly:

- `cpp-core` is the required C++ subset: twenty-one option sets, eighteen
  in double (scalar, `-vec` at `lv 0` and `lv 1`, each plain, with `-fun`
  and with `-vs 16`, plus `-uim`, `-it`, `-fp`, `-wall`, `-mcd 0`, `-mapp`,
  `-norui`, `-nvi`, `-dlt 0`, `-dlt 256`, `-ftz 2`) and three in float
  (scalar, `-vec` and `-ftz 2`).
- `ocpp` and `ocpp-float` cover the legacy backend in double and single
  precision, each in scalar mode, with `-mcd 0`, with `-ftz 2`, and with
  `-vec` at `lv 0` / `lv 1`. The continuous integration never exercises it.

**OpenMP (`-omp`) and the scheduler (`-sch`) are optional.** Neither is
required for routine compiler validation or integration into `master-dev`;
an omitted leg is not a failing gate. The broader `cpp` target still runs
all twenty-seven option sets, including these six optional legs, when
their coverage is wanted. Use `cpp-core` for the required gate.

**A change to the code generator tests every backend.** The C and C++
legs judge only what the C and C++ containers make of the FIR. A change
to what reaches the backends — the instruction compiler
(`instructions_compiler*`, `compile_scal.cpp`, `compile_vect.cpp`...), the
code containers and their sub-containers, the FIR, its builders and its
passes — or to a backend itself is tested on **every backend family the
harness can run on the machine**: `cpp-core`, `ocpp`, `ocpp-float`, `c`,
`llvm`, `llvm1`, `interp`, `interp1`, `wasm`, `wast`, `rust`, and the other
families of `make help` whose toolchain is installed. The report names
each family it could not run, and why. Each failure is checked against
the reference compiler (rule 8 of the contract): a failure the reference
compiler does not have is a defect of the change.

An example of what a C and C++ gate cannot see: `2a582c4fb` (2026-11-15)
declared a constant table with the class of its generator, and adapted the
C and C++ containers, its test covering cpp, ocpp and c. The LLVM backend
produces each container with its own visitor, which no longer knew the
type of the table: every program that reads a table stopped on an
assertion (`llvm_instructions.hh`, `LoadVarInst`), 21 programs of the
suite, in every libfaust JIT, and `dynamic-faust` could not compile them.
The computation form of the branch gave the `fill` of a generator a
stack variable : inlined once per table it fills, the variable was
declared twice in one block, which the C and C++ scopes accept, and the
interpreter, whose variables are all fields, stopped on `modulations`. No
required gate ran those backends, and both defects lived for two weeks.

**Every driver checks the empty block.** Before its first block, each
driver calls `compute` once with `count = 0`, its inputs at 1000, a value
that a computed frame would take into the state of the program, then sets
them back to zero; the blocks that follow are compared with the reference
as usual. The drivers that do so:

- `computeEmptyBlock` of `archs/controlTools.h`, called by `runDSP`,
  `runPolyDSP` and the `runDSP2` of the `impulsearch*.cpp` files: the C
  and C++ legs, `llvm`, `llvm1`, `interp`, `interp1`, `signal`, `cmajor`;
- the Rust architectures that call `compute` (`architecture_trait_ff32.rs`,
  `architecture_trait_ff64.rs`, `architecture_cm.rs`,
  `architecture_inpl.rs`, `architecture_ecrnt.rs`); the `-os` ones call
  `frame` once per sample, and have no block to leave empty;
- `archs/architecture.d`, `archs/impulsejulia.jl`, `archs/impulsearch.java`,
  `tools/impulseasc.js` (its mono runs);
- the node wrapper of the `wasm` and `wast` legs
  (`architecture/webaudio/wasm-standalone-node-wrapper-double.js`).

The drivers of `nnx`, `linen`, `jsfx` and `rnbo` do not call it.

Before `wasm, wast : loops test their end before their code`, the loops
of the `wasm` and `wast` backends tested their end after their code, and a
module called with `count = 0` computed one frame: with such a compiler,
75 of the 112 programs fail in each of the 13 legs (measured 2026-12-13,
Apple M5, Node 22.23). Most programs of a leg failing at once point there
first. The interpreter also writes its
loops with the code before the end test (`interpreter_instructions.hh`,
`ForLoopInst`): its runtime returns at once on an empty block
(`interpreter_dsp_aux::compute`), and the `interp` and `interp1` legs
check that it still does.

The `llvm`, `llvm1`, `interp`, `interp1`, `wasm`, `wast`, `rust` families
chain their legs in one recipe ("Known harness defects" 3): they stop at
their first failing leg, `-k` or not. Run their legs one by one, and count
the responses of each leg as above:

```sh
cd tests/impulse-tests
FAM=llvm   # or llvm1, interp, interp1, wasm, wast, rust...
awk -v fam="$FAM" '$0 ~ "^"fam":" {on=1; next} on && /^[^ \t#]/ {on=0}
    on && /^[ \t]+\$\(MAKE\) -f / {sub(/^[ \t]+\$\(MAKE\) /, ""); print}' Makefile |
while read -r leg; do
    out=$(eval "make $leg -k -j 8 FAUST=<binary under test>" 2>&1)
    dir=$(printf '%s\n' "$leg" | sed -nE 's/.*(outdir|wasmdir|wastdir)=([^ ]*).*/\2/p')
    echo "$leg : $(ls ir/$dir/*.ir 2>/dev/null | wc -l) responses : $(printf '%s\n' "$out" |
        grep -o '\*\*\* \[ir/[^]]*\]' | sed 's|.*/||; s|\]$||; s|\.[^.]*$||' |
        sort -u | tr '\n' ' ')"
done
```

A program can fail before its response : `llvm1` first writes an object
file with `dynamic-faust` (`ir/<leg>/<program>.o`), `interp1` a `.fbc`.
Make reports that intermediate target (`*** [ir/.../prefix.o]
Segmentation fault: 11`), and the response is only "not remade because
of errors", with no `***` line of its own : a count that looks for the
`.ir` targets alone misses the program. The script takes every target
under `ir/`, and prints the number of responses : programs of the leg
minus failures must give it.

`impulsellvm` keeps the machine code of a program in
`/var/tmp/<program>-llvm-factory-machine`: two runs of the `llvm` family at
once (two trees, or a leg and a run by hand) share those files, and a
program then fails at random. Run one at a time.

These families need a compiler and a `libfaust` built with the LLVM and
interpreter backends, which the default build leaves out. Build them before
the legs :

```sh
make -C build cmake BACKENDS=regular.cmake TARGETS=developer.cmake LLVM_CONFIG=<llvm-config> \
    CMAKEOPT="-DLLVM_BACKEND='STATIC DYNAMIC' -DINTERP_BACKEND='COMPILER STATIC DYNAMIC'"
make -C build
```

Each leg builds its tool (`impulsellvm`, `impulseinterp`, `impulseinterp1`,
`impulsesignal`, and `tools/benchmark/dynamic-faust` for `llvm1`) and
`filesCompare` before its first program, also under `-j`, with the
`libfaust` of the build tree (`LIB`, and `MACHINE_LIB` for `impulseinterp1`),
and rebuilds it when that library is newer: a tool linked with an older
`libfaust` would test its backend, not the one under test.

With an LLVM installed as a shared library (Ubuntu), add
`-DLINK_LLVM_STATIC=OFF -DINCLUDE_LLVM_STATIC_IN_ARCHIVE=OFF` to `CMAKEOPT`,
and pass the same link flags to the legs, as `LLVM_LIB=` for their tools
and `LLVM=` for `dynamic-faust`, for instance
`"$(llvm-config --ldflags) -lLLVM-21"`.

A later rebuild of the tree with the default configuration (the root
`make`) brings back a compiler without them : every program of an
`interp` leg then fails with `-lang interp not supported since
Interpreter backend is not built`, a leg with no response at all. Compile
one program with `-lang interp` before the legs.

Do not settle for the double-precision legs. A one-sample float bug can
live for weeks under a double-only gate; the harness has float legs, a
gate built on top of it must use them.

**Run `make -C tests/impulse-tests clean-ir` before every run.** The suite
writes each leg under a path that spells out its options
(`ir/cpp/double/vec/lv1/…`), so a change of
options cannot be mistaken for an up-to-date result — the libraries gate
has no such protection. But the path says nothing about the *compiler*:
run the same options with another binary and make finds the files already
there and does nothing. The `clean-ir` target removes only `ir/`, keeping
the test harness executables. To remove those executables separately,
run `make -C tests/impulse-tests clean`. Both targets preserve the
versioned references.

**Always run with `-k`, and read the whole table.** A leg is one run of
`Make.gcc` — an output directory, a language, an architecture, the faust
options — and each leg is a target of its own, `leg/<outdir>`; a family
such as `cpp` is the list of its legs. So `-k` carries past a failing
leg and reports every failure at the end, which it could not do when the
legs were successive lines of one recipe: make abandons a recipe at its
first failing line, and `-k` only carries across targets. Until this
change, the `cpp` target stopped at its third leg on a real branch and
the other twenty-two never ran.

```sh
make -C tests/impulse-tests cpp-core ocpp ocpp-float -k -j 8 FAUST=<binary under test>
make -C tests/impulse-tests leg/cpp/double/vec/lv1 FAUST=<binary>   # one leg alone
make -C tests/impulse-tests legs                                # list available legs
```

`-j` is shared with the legs through the jobserver, so the legs run in
parallel and the total stays bounded. A leg used by two families
(`cpp/double` by `cpp` and `travis`, for one) is defined once.

**Count what a leg produced.** Two programs are excluded by rules in
`Make.gcc` that succeed by printing a line, so the leg reports success
and the program is simply never tested. The count is the only trace:

| program | legs | reason |
| :------ | :--- | :----- |
| `prefix` | every leg run through `Make.gcc` (C++, ocpp, C) | issue #1071, whose title names only rust with `-vec` |
| `bs` | every leg whose options contain `-os` or `-ec` ; `rnbo` leaves it out of its list and prints `SKIP bs.dsp: ...` | these modes, and Codebox, do not allow the foreign variable `count` it reads |

`osc_enable` is not tested at all : the `enable` and `control` primitives
it uses are being removed, and every harness file leaves it out of its
list of programs.

`sound` is not tested by the backends that have no soundfiles :
`Make.java`, `Make.cmajor`, `Make.jsfx` and `Make.rnbo` leave it out of
their list, so their legs compare 111 programs (110 for `rnbo`, which
leaves out `bs` too), and each leg prints `SKIP sound.dsp: ...` ;
`Make.dlang` keeps a rule for it that only prints
`sound.ir cannot be tested with D backend`.

**Half-length legs.** Twelve drivers (`impulsearch6`, `7bis`, `7qua`, `8`,
`8bis`, `8ter`, `9`, `9bis`, `9ter`, `9qua`, `10`, `10bis`) have no
polyphonic run and print 30000 samples instead of 60000 ; their header
says so, and `Make.gcc` compares their legs with `filesCompare -part 30000`,
against the first half of the reference : the response must hold exactly
30000 samples (the `signal` leg, a quarter : `-part 15000` ; a `-part`
without a count still requires at least one sample and no more than the
reference). A response shorter than its
header still fails. `impulsejsfx` and `impulsernbo` also write two runs
of 15000 samples under a header of 30000, and `Make.jsfx` and
`Make.rnbo` compare them with `-part 30000`.

**Controls legs.** The legs above keep the sliders, numerical entries and
checkboxes at their default values. Four legs drive them inside their
ranges (rule 6 of "The contract of a gate") : `archs/impulsecontrols.cpp`
runs three passes of 4000 samples after an impulse, every control set to a
value drawn inside its range, then to its minimum, then to its maximum,
buttons pressed during the first block of each pass. A checkbox is drawn 0
or 1, its range ; the value drawn for a control depends on its path in the
interface (its groups and label) and a fixed seed, not on its rank, so that
a compiler that leaves out an unused control does not change the values of
the others. The legs are compared with `reference-controls/`, produced once
by the trusted compiler with the libraries of the tree (`Make.refcontrols` :
every response is checked against the `-vec` response of the same compiler
; `prefix` is left out, as in every leg) :

```sh
make -C tests/impulse-tests controls FAUST=<binary under test>      # cpp and ocpp, double and float
make -C tests/impulse-tests reference-controls FAUST=<trusted faust>  # once, for the references
```

The references in the tree come from `master-dev` `923ac1776`, libraries
`db56585` ; `master-dev` passes the double legs on all 100 programs. In
the float legs, a float response is compared with double references :
`master-dev` fails 29 programs there, in cpp and in ocpp, the float legs'
accepted failures. On 2026-10-26, `515b25417` fails two more programs :

- `int_bool_left` (double, the pass at the maximum) : `int()` of a value
  beyond Int32 saturates on the branch, where `master-dev` converts with an
  undefined behaviour (INT_MIN on x86-64) ; a stated and approved
  difference, the conversion to an integer saturates always ;
- `lfboost` (float, the pass at the minimum) : an error of 6.2e-5 against
  the double reference, 4.2e-5 with `master-dev`, beyond its tolerance of
  5e-5 ; an open defect of the branch, to fix in the computing form (see
  "Still to be settled").

`norm1` passes : the normal form reads `pow(x, 2)/(x*x)` as 1, and its
slider leaves the interface ; `master-dev` computes the quotient, NaN at
`x = 0` only, a value the passes do not draw. The normal form holds `x/x =
1`.

In the float `-ftz 2` legs (`c/float/ftz2`, `cpp/float/ftz2`,
`ocpp/float/ftz2`), the branch fails `tf_exp`, which `master-dev` passes :
3e-6 at line 30027 (-0.150417 where the reference has -0.150414), beyond
the default tolerance of 2e-6, since `tf_exp` has no entry in
`FLOAT_TOLERANCES` (it fails the plain float legs on both sides, see
"Accepted failures"). The delay is normalized after the constant
propagation, and a rule of the branch takes a constant factor out of the
delay line : one multiplication fewer, the same value in exact arithmetic,
another rounding in single precision. Observed from
`master-dev-certification-8` to `master-dev-certification-9` `93481e9f7`
(2026-11-28 to 2026-12-01, rizen, g++ 15.2.0) ; see "Still to be settled".

Every leg of `Make.gcc` checks its library : `FAUST_LIB_PATH` when set, the
tree's `libraries` otherwise, which must hold `stdfaust.lib` ; it is
exported to faust.

**The arithmetic is pinned by default.** In the files where the C++
compiler compiles the program itself, the default `GCCOPTIONS` holds
`-ffp-contract=off` (see "The arithmetic of the C++ compiler"):
- `Make.gcc`, for the `cpp`, `ocpp` and `c` legs;
- `Makefile`, for the `mute` legs;
- `Make.ref`, which writes the references;
- `Make.rnbo`;
- `Make.refcontrols`, which already had it.

A `GCCOPTIONS` given on the command line replaces that default, so keep
`-ffp-contract=off` in it. The other harness files compile only a driver,
or no C++ at all: the arithmetic of their programs belongs to LLVM, the
interpreter, a WebAssembly engine or another language, and this option
does not reach it.

Without the option, Apple clang on arm64 fuses `a*b+c`, and a leg
measures those fusions. Observed on 2026-12-17 on the code that `master-dev`
`bbf112ac0` writes, in `cpp/float`:
- without the option, `tester2` passes and `tf_exp` diverges (3e-06 from
  frame 30057);
- with the option, `tester2` diverges (4e-06 from frame 34413) and
  `tf_exp` passes.

**Regression scripts.** `tests/compile-tests` holds one script per defect
once fixed (a shared node of a bargraph's tail computed once, a negation
hoisted out of the loop, integer powers, the path of the executable…), each
documented in its README. `make -C tests/compile-tests check-scripts
FAUST=<binary under test>` runs those that need only faust and a C/C++
compiler, as part of this gate ; `check-scripts-all` runs every one (Java,
Julia, Cargo, Node, the Xilinx `ap_fixed.h` header ; `SCRIPT_ARGS` passes
their paths). Both pass the tree's `libraries` (checked, as `FAUST_LIB_PATH`),
print one verdict per script, and fail when one script fails.

An exclusion is legitimate; an exclusion nobody can see is not. The suite
holds 113 programs (`ls tests/impulse-tests/dsp/*.dsp | wc -l`), and a
leg tests 111 of them (`prefix` and `osc_enable` left out), 110 under
`-os` or `-ec` : a leg that yields 109 with no reported failure has silently
dropped two programs, and a report must say which ones and why.

## Gate 2 — the library specifications

The `*_test` specifications of the `libraries` sub-project (2346 at
`libraries` db56585 ; `cd libraries && scripts/extract_tests.sh tests/*.dsp | wc -l`
counts them) are the widest semantic gate available. Their reference outputs are **not**
versioned — they would take too much space — so they must be computed,
and that computation is where the validity of the whole gate is decided.

The trusted compiler is the latest released version. At the time of
writing: 2.88.0, tag `2.88.0`, commit
`8c00913e44d42f9d25aa3f1a0d500bde5662d7bc`.

```sh
# the arithmetic of the C++ compiler, the same for the references and every check
X="CXXFLAGS=-O2 -std=c++17 -ffp-contract=off"

# 1. with the TRUSTED compiler installed, from the libraries directory
cd libraries
make distclean                 # no reference left from another compiler or option set
make reference "$X"            # writes tests/reference/*.ref and tests/reference/PARAMS

# 2. with the compiler UNDER TEST installed
make clean
make check "$X" FAUST_OPT="-lang cpp  -double -t 0"        -k -j 8
make clean
make check "$X" FAUST_OPT="-lang cpp  -double -t 0 -vec"   -k -j 8
make clean
make check "$X" FAUST_OPT="-lang ocpp -double -t 0"        -k -j 8
make clean
make check "$X" FAUST_OPT="-lang ocpp -double -t 0 -vec"   -k -j 8
```

`make clean` between two option sets is **mandatory, not a precaution**:
see "Known harness defects" below.

**Know where the trusted compiler lies.** It is trusted in the mode that
produces the references — scalar, default options — and nowhere else by
construction. Once per reference set, run it under every option set the
gate uses, against its own references. Any failure there is a defect of
the *reference* compiler, to be listed before a divergence of the
compiler under test can be attributed. Measured on 2.88.0: `freeverb`
diverges under `-vec` and `-omp`, double and float, in the impulse suite
(the output blows up), while the current branch is conforming. Without
that run, the same failure seen the other way round — a branch that
reintroduces it — would look identical to a branch that never had it.

`FAUST` selects the compiler (default: `faust`, i.e. the installed one)
and `FAUST_OPT` its options (default: `-double -t 0`, i.e. the `cpp`
backend in scalar mode). `FAUST_OPT` is also what `make reference` uses,
so it defines the default options of the central invariant.

## Gate 3 — determinism of the emitted code

**What it checks.** One commit of the compiler, one program, the same
options and the same libraries : the emitted code must be identical, byte
for byte, whether faust was built by g++ or by clang, on Linux or on
macOS. The compiler's trees carry a serial number given at creation, and
every order the compiler reads — sets, the normal forms of sums and
products, the members of a recursive group — is that creation order. When
two arguments of one call both create trees, the C++ compiler that built
faust chooses which is created first (the evaluation order of function
arguments is unspecified ; GCC evaluates right to left, clang left to
right), and the emitted code follows. Before the fix of September 2026,
771 of 1332 programs came out differently from a g++ build and a clang
build of the same commit.

**Why one build cannot check it.** The order the code fixes is left to
right, clang's order : a developer who builds faust with clang produces
the reference code whatever they write. Only a right-to-left compiler or
the static check below can see a new violation. Measured with the probe
`tests/determinism/order.cpp` : GCC on x86-64 evaluates right to left ;
clang, on x86-64 as on arm64, and GCC on arm64 (MacPorts gcc15 on a Mac)
evaluate left to right. A pair of two left-to-right compilers is blind to
this family (`build-two.sh` says so) : on an arm64 Mac, run the lint, or
compare against a binary built with g++ on an x86-64 Linux machine.

**The rule for the code.** When two arguments of one call — or two
operands of one unsequenced operator — build trees, directly or through
a function that does (`getFreshID` and `unique` included), compute them
in separate statements, left to right, then call :

```cpp
// not this                              // this
return boxSeq(boxPar(a, b), boxAdd());   Tree p = boxPar(a, b);
                                         Tree s = boxAdd();
                                         return boxSeq(p, s);
```

Operators the standard sequences since C++17 (`<<`, `>>`, `=`, the
compound assignments, `[]`, `&&`, `||`, the comma) and braced
initializer lists are not concerned. The build requires C++17 for this
reason.

**How to run it.** Everything is in `tests/determinism/` :

```
make -C tests/determinism binaries            # builds faust twice, with g++ and clang++
                                              # (CXX_A=..., CXX_B=... to choose ; two full builds)
make -C tests/determinism check               # the witnesses by both binaries, compared
make -C tests/determinism check FAUST_A=/path/faust-1 FAUST_B=/path/faust-2
make -C tests/determinism lint                # the static check, no second compiler needed
```

`check` generates sixteen witness programs — chosen among those that
diverged most before the fix, one per family of sites, and a few tiny
ones for speed — under six option sets (`-lang cpp` and `-lang ocpp`,
scalar and `-vec`, then `-ftz 2` and ocpp `-ls`) with both binaries, and
compares the outputs byte for byte. All six sets are in double
precision. It takes a minute or two once the binaries exist (the library
witnesses dominate). Expected : every cell `same`, exit status 0. A
`DIFF` gives exit status 1 and means the emitted code depends on how
faust was built ; the outputs are left in `tests/determinism/out/{a,b}`
for a diff. A generation that fails on either side is not a verdict
(exit status 2, with the first error). The `-I` paths are relative so
that the `compile_options` string the emitted code quotes is the same on
both sides ; the same trick lets outputs of two machines be compared :
`make -s --no-print-directory -C tests/determinism fingerprint > /abs/mac.txt`
on one machine, `make -C tests/determinism compare FILE=/abs/mac.txt` on
the other (`FILE` absolute, or relative to `tests/determinism`) — the
witnesses that fold constants through the host's libm are reported apart.
A generation that failed is written `FAIL name` in the fingerprint, never
as the md5 of its failure marker : `fingerprint` exits 1, and `compare`
refuses to conclude (exit status 2) on a failed or missing generation, or
when nothing is identical. Every mode checks that `libraries` holds
`stdfaust.lib` (exit status 2 otherwise : with an empty sub-project, faust
would silently read the library installed on the machine), passes it as
`FAUST_LIB_PATH`, and prints its path and sha.

`lint` runs `tests/determinism/lint/unsequenced.py` on `compiler/` : it
computes Fx, the set of functions that reach a tree creation or a fresh
name (about 2000 of the compiler's 9100 functions), and lists every call or unsequenced operator whose
operands reach Fx twice — the line to fix. It needs the clang python
bindings and a matching libclang (`LIBCLANG` and `CLANG_RESOURCE_DIR`
when the defaults do not find them) and runs in a few minutes. Expected
: no site, exit status 0. The lint has blind spots (indirect calls,
function pointers, units it cannot parse — it lists them) ; `check` is
the judge, the lint is the finger.

A second, older lint covers the other family of non-determinism, the
orders by address : `make -C build ... NONDETERMINISM_LINT=yes` builds
with a clang plugin (`build/lint.query`) that warns on every ordering
comparison (`<`, `>`, `<=`, `>=`) of `CTree*` or `Symbol*` pointers,
including those made inside standard-library calls. It needs the
`node-matcher-plugin` sub-project.

**Known residual, across machines.** Eleven programs of the library
corpus (the bells, `rotate`, `iBasicDecoder`, `colored_noise`,
`fft_spectral_level_demo`, `true_peak`) differ between macOS and Linux
by one constant at the last ulp : the compiler folds constants with the
`pow`, `tan`, `sin`, `cos` of the host's C library, and glibc and Apple's
libm do not agree on the last bit. Not FMA (`-ffp-contract=off` changes
nothing). Of the gate's sixteen witnesses, only `fft_spectral_level_demo`
is among them (`tests/determinism/libm-witnesses.txt`). A cross-machine
comparison must expect exactly these ; a cross-compiler comparison on one
machine must expect none.

## Gate 4 — memory safety

**The rule it protects.** The compiler removes the guard of a table index
(`-ct`, on by default) or sizes a delay line from the interval it proved
for the index or the delay. Those intervals are exact for integer
arithmetic, but the bounds of a float are those of a program that rounds
every operation apart and in the written order — which neither the
compiler's own rewriting nor the C++ compiler keeps (fused multiply-add,
reassociation under `-ffast-math`, the libm) — and a conversion to an
integer turns one ulp into a whole unit of the index. Hence the rule:
**a memory-safety decision never relies on a bound computed from floats**;
it relies on exact integer arithmetic or on a test at run time. Control
values are a second door: by default (`-rui`) sliders and numerical
entries are clamped to their declared range once per block, and buttons
and checkboxes read as 0 or 1; under `-norui` nothing clamps them, so a
host can write any value, NaN included.

**The audio inputs.** An audio input may hold any number, infinities
included : the analysis gives it no range, since a host may send a control
voltage, a frequency or a phase through it. It never holds a NaN : a NaN
at an input is a fault upstream of the program, which no program can
repair, and the analysis does not mark an input as possibly invalid. Every
proof that a conversion to an integer is defined holds under this
hypothesis. A NaN sent to an input is outside the contract : the index of
a delay line read from a float stays clamped to the line in the code this
gate runs, but the conversion of that NaN to an integer is undefined — for
`x @ (10*min(abs(x), 1))` under g++ on x86-64, the minimum written as a
comparison lets the NaN through. A NaN made by the program itself is
within the contract : the analysis follows it, refuses a signal that is
NaN for sure, and gives a delay computed from a value that may be NaN the
value 0 (see Gate 7).

**The impulse suite under sanitizers.**

```sh
ASAN_OPTIONS=detect_leaks=0 make -C tests/impulse-tests -f Make.gcc -k -j 8 \
    FAUST=<binary> outdir=cpp/asan lang=cpp arch=impulsearch.cpp \
    FAUSTOPTIONS="-I dsp -double" \
    GCCOPTIONS="-O1 -I../../architecture -Iarchs -pthread -std=c++11 \
                -fsanitize=address,undefined -fno-omit-frame-pointer"
grep -c "ERROR: AddressSanitizer" <log>; grep -c "runtime error" <log>
```

then the same with `-O2 -march=native -ffast-math -ffp-contract=fast` in
place of `-O1`, so that contraction and reassociation act on the code, and
the same again with `outdir=ocpp/asan lang=ocpp` for the legacy backend.

Then the code as it is measured (the basket of `mesure.py`), at `-O3`, where
the loop vectorizer rewrites the accesses, in single and double precision
(`FAUSTOPTIONS="-I dsp"` and `"-I dsp -double"`), for `cpp` and `ocpp`,
under the two execution contracts in place of `-O1` :

- the contract of the branch : `-O3 -march=native -fno-fast-math
  -ffp-contract=fast -fno-math-errno -include ftz.h`, where `ftz.h` sets
  flush-to-zero and denormals-are-zero at the start of the program (the
  file `mesure.py` writes beside its results) ;
- the contract of the reference : `-O3 -march=native -ffast-math`.

Expected, on every leg : the 111 programs compiled and run (`prefix` and
`osc_enable` are left out, see Gate 1), zero AddressSanitizer report, zero
`runtime error`. The comparison with the references is not this gate's
verdict, and a failed comparison deletes the `.ir` : count the programs
that ran, not the `.ir` files. The references are in double, so a
single-precision leg differs on about thirty programs ; `reverb_designer`
differs under `-ffast-math`, with the same output from `master-dev`.

`SAN=asan` in `Make.gcc` adds AddressSanitizer only; the explicit `GCCOPTIONS` adds the undefined
behaviour sanitizer too. `detect_leaks=0` is required: see "Known harness
defects".

What this gate does **not** see: the impulse driver keeps the sliders,
numerical entries and checkboxes at their default values for the whole
response (only the buttons, pressed at the first block, and the controls
bound to MIDI move), so a control is never driven to another value of its
range, nor to an edge. A rounding overflow needs a value within one ulp of
an edge; an interface overflow needs a value outside the range. Neither is
exercised, so zero reports is not a proof of safety. The gate guards
against gross regressions. The controls legs of Gate 1 drive the controls
inside their ranges and to their bounds (rule 6 of "The contract of a
gate") ; no leg of this gate does yet.

## What actually decides what is being tested

A gate compares three things one believes one knows: a compiler, a
library, an option set. Each is selected differently from what one
expects.

### The compiler

`make check` calls `$(FAUST)`, which defaults to `faust` — the one in the
`PATH`, that is, the installed one. Pointing `FAUST` at a build tree lets
several compilers coexist on one machine without overwriting anything.

Installing is still worth doing for its own reason: it is the only way to
check that the installation itself works. So the release gate runs an
**installed** compiler; working gates that compare several binaries use
`FAUST=<path>/build/bin/faust`.

Installing needs root. On a machine where `sudo` asks for a password
interactively, only the pointed-binary mode can be run, and the
installation half of the gate stays unexercised — the report must say so
rather than let the reader assume both halves were covered.

Whichever mode is used, the binary says which source it was built from:

```console
$ build/bin/faust --version
FAUST Version 2.90.10
Source commit: eaf608dd1
```

A version number names a release, not a build: two binaries from
different commits print the same one. The second line is the one to quote
in a report (releases up to 2.88.0 predate it and print only the
version). It carries a `-modified` suffix when the working tree had
uncommitted changes, because a binary built from a modified tree is not
the commit it names — and `unknown` when the build did not go through
CMake, or had no git available.

### The libraries

The `.dsp` specifications say `library("aanl.lib")`, with no path. The
search order is:

1. the **current directory**,
2. the `-I` paths,
3. `FAUST_LIB_PATH`,
4. `INSTALL_PREFIX/share/faust`, then `<exe>/../share/faust`, then
   `<exe>/share/faust`,
5. `/usr/local/share/faust`, then `/usr/share/faust`,
6. the directory of the compiled `.dsp`, **last**.

Two of these ranks are worth stating plainly, because they are not what
one expects. The current directory wins over everything, including `-I`
and `FAUST_LIB_PATH`. And the directory of the `.dsp` comes last, after
the installed prefixes: a library file sitting next to the program that
imports it does **not** shadow an installed library of the same name.

Two consequences for the gate:

- `make check` does test the working copy's libraries, installed compiler
  or not, because its recipe runs with `libraries/` as the current
  directory.
- A gate that compiles the same specifications from **another** directory
  silently falls through to the installed libraries. No message, no
  failure, plausible-looking numbers.

The reference half and the checking half must use the **same** version of
the `libraries` sub-project. Otherwise a divergence may be a library
change taken for a compiler change.

### The arithmetic of the C++ compiler

`CXXFLAGS` defaults to `-O2 -std=c++17`, which leaves the C++ compiler
free to contract `a*b+c` into a fused multiply-add. Scalar and vectorized
code do not offer the same expression shapes, so they do not receive the
same contractions, and the two results differ — by more than the gate's
tolerance on a resonant filter.

That divergence belongs to the C++ compiler, not to the compiler under
test, and it is platform-bound: on arm64 the contraction happens by
default, while a baseline x86-64 has no FMA instruction to contract into.
The same faust binary therefore passes on one machine and fails on the
other. Measured on `SFFormantModelFofSmooth_ui_test` and `fm_test` under
`-lang ocpp -double -t 0 -vec`: divergent on macOS/arm64 with Apple
clang, identical on Linux/x86-64 with g++, and identical on both once
`-ffp-contract=off` is added.

A gate that compares option sets must therefore **pin the arithmetic**,
or it measures the C++ compiler instead of the semantics:

```sh
make check CXXFLAGS="-O2 -std=c++17 -ffp-contract=off" FAUST_OPT="…" -k -j 8
```

The impulse suite already has this option in its default `GCCOPTIONS`
(see Gate 1).

And never `-ffast-math`, nor `-Ofast` which implies it: it authorises
reassociation, and then every option set is entitled to its own answer.

### What "conforming" means numerically

The impulse suite and the library gate do not use the same criterion, and
neither is exact equality:

| gate | criterion | default |
| :--- | :-------- | :------ |
| impulse suite | absolute difference ≤ tolerance plus half a printed digit (the drivers print 6 decimals : 5e-7), in `filesCompare` | `2e-6` ; per-program overrides in `Make.gcc` (`FLOAT_TOLERANCES`, one value per program) on every float leg, whatever its option directory (`vec`, `sched`, `omp`, `ftz2`, `vec/lv0`…), up to `0.065`, and `0.04` on `cpp/double/sched/parametric_eq` ; the Rust cross-precision legs override the whole leg (up to `24`) |
| library specs | `math.isclose(rel_tol=t, abs_tol=t)`, `floatdiff.py` | `t = FLOAT_TOL = 1e-5`, so either criterion suffices |

A consequence worth keeping in mind when reading a divergence: the first
differing sample may well be inside the tolerance while a later one is
not — a resonant filter amplifies an initial difference of one ulp. Judge
the **first** divergence, not the loudest.

## Gate 5 — public Signal and Box API exports, C++ and C

Run this gate when changing the public Signal/Box headers, their
implementations, visibility macros or libfaust build definitions. It
checks the external shared-library interface that static-library clients
cannot validate (issue #1343).

`tests/signal-tests/signal-api-test.cpp` and `box-api-test.cpp` are two
independent clients of the C++ headers (`libfaust-signal.h`,
`libfaust-box.h`), and `signal-c-api-test.cpp` and `box-c-api-test.cpp` two
clients of the C headers (`libfaust-signal-c.h`, `libfaust-box-c.h`) : a
function a header declares and no library defines fails the link. At build time, `generate-api-references.py` reads
each selected public header and emits typed, volatile function pointers
for **every exported free-function signature, including overloads and
the common API**. This forces linker relocations even with optimisation
and LTO; newly declared functions are covered automatically. The opaque
`CTree` declaration and the inline methods of `dsp_factory_base` require
no external function symbols. An unsupported declaration makes the
generator fail rather than silently omit it.

The clients link directly to `libfaust.dylib` on macOS or `libfaust.so` on
Linux. They also run small constructor/predicate checks inside a paired
`createLibContext()` / `destroyLibContext()` scope. Taking an address
checks link coverage; it does not claim to exercise every function's
semantics. The final lines report the number of signatures linked for
each API. No missing export is an accepted failure.

`signal-c-attach-test.c`, written in C, is a fifth client. It checks that the C Signal API's
`CsigAttach` preserves distinct constant operands and forwards an input as
its first operand. Both checks must pass; the C++ signature checks alone
cannot detect a swapped or duplicated operand in this wrapper.

From the repository root:

```sh
make compiler CMAKEOPT="-DINCLUDE_STATIC=ON -DINCLUDE_DYNAMIC=ON"
make -C tests/signal-tests clean-api
make -C tests/signal-tests check-shared-api -k \
  FAUST="$(pwd)/build/bin/faust" LIB="$(pwd)/build/lib" \
  INC="$(pwd)/architecture" CXX=c++ CXXFLAGS="-O2 -ffp-contract=off"
```

`make compiler` leaves the LLVM backend out. A change to the files of that
backend, to their compilation flags or to the exceptions of libfaust runs
the gate a second time on a library that contains it (`clean-api` first):

```sh
make most CMAKEOPT="-DINCLUDE_DYNAMIC=ON"
```

The C++ signal client also catches, as `std::exception`, what
`sigBpf`, `sigIIR` and `sigFIR` throw when they refuse their arguments.
When it stops on macOS arm64 with `terminating due to uncaught exception
of type faustexception`, the library has its own copy of the `type_info`
of `std::exception`, whose address the C++ runtime compares with the one of
the client. A file that throws or catches exceptions compiled with
`-fno-rtti` puts it there: until 2026-12-24 `llvm_dsp_aux.cpp` and
`llvm_dynamic_dsp_aux.cpp` were, and the copy was in every library
with LLVM, and in none without. Only `llvm_object_cache.cpp`, which needs it, is
compiled so (its comment says why). This command must print nothing:

```sh
nm build/lib/libfaust.dylib | c++filt | grep "typeinfo for std::exception$" | grep -v " U "
```

A program linked with the static library had the same defect: it could not
catch as `std::exception` what the C++ library itself throws (`std::stoi`).

The gate prints the compiler's full version output, including
`Source commit:`, the C++ compiler, machine, shared-library path and
header path, then the dates of the compiler and of the library. Read these
before the results and ensure the library and compiler come from the same
root build : the `Source commit:` line is the compiler's, and a library
left from an older build fails on what it does not know yet. Override `SHARED_LIBFAUST` to
select a different shared-library filename explicitly. Match any required
SDK/deployment flags through `CXXFLAGS`/`LDFLAGS`.

`clean-api` removes the five clients, `api-sequence-test`, and the
generated reference files; use it before changing the library, headers or build options.
`check-signal-api`, `check-box-api`, `check-signal-c-api`,
`check-box-c-api` and `check-signal-c-attach` can run separately, but the
combined gate is required for interface changes. Run with `-k` so a failure
of one client does not prevent the others from being checked. Record the
five client results and the signature counts of the first four (160, 229,
147 and 192 at `515b25417`); these are link and constructor checks, not
impulse-program comparisons.

Before trusting this gate on a new platform or after changing its
harness, verify a negative control: link against a disposable shared
library missing one referenced signal export, then one box export. Each
corresponding client must fail at link time, including with optimisation
enabled. Do not alter the library under test or suppress linker errors.

### Successive compilations in one context

A libfaust client often compiles several programs in one context. Each
compilation must give what it gives alone : the same refusal, or the same
generated code. A certificate, a warning or an option left over from the
previous compilation must not leak into the next one.

`api-sequence-test` runs ten steps, once in a single context (`seq`), then
each one in a fresh process (`one i`), and the target compares the two
outputs. The steps alternate the options (`-norui`, none, `-double`, none)
on signals built with the Signal API and on a program read through the Box
API, and compile a program certified for 30 seconds, first under `-mcs 60`
(refused), then without the option (accepted) : an option or a certificate
that survives its compilation changes the output of the next step.

```sh
make -C tests/signal-tests check-api-sequence \
  FAUST="$(pwd)/build/bin/faust" LIB="$(pwd)/build/lib" \
  INC="$(pwd)/architecture" CXX=c++
```

The last line gives the number of steps and the verdict. When the two runs
differ, the gate prints the first lines of the difference and fails.

**Repeated generations to a file.** A client of `generateAuxFilesFromString`
(faustwasm's `generateAuxFiles`, an editor, an agent tool) calls it many
times in one context, each time with `-o <file>`. `aux-files-sequence-test`
does the same : 60 rounds (`AUX_ROUNDS`) of two programs (an identity and a
table), in single and double precision, for each backend of `AUX_LANGS`
(default `cmajor`; `fir` when the library has the FIR backend), each call to
a file whose name grows with a counter. Every call must succeed and write
what the first call of its case wrote, and the first files must equal those
written in fresh processes (`one <lang> [-double]`). The client links the
static `libfaust.a` of the build under test.

```sh
make -C tests/signal-tests check-aux-files-sequence \
  FAUST="$(pwd)/build/bin/faust" LIB="$(pwd)/build/lib" \
  INC="$(pwd)/architecture" CXX=c++ AUX_LANGS="cmajor fir"
make -C tests/signal-tests check-aux-files-vptr \
  FAUST="$(pwd)/build/bin/faust" LIB="$(pwd)/build/lib" \
  INC="$(pwd)/architecture" CXX=c++ AUX_LANGS="cmajor fir"
```

A defect of this kind may write the right files natively and still be
undefined behaviour : up to 2.96.1 the Cmajor and FIR containers read their
output stream as an `ostringstream` (`static_cast`) to build their factory,
while with `-o` it is an `ofstream`. The native library happened to read
harmless bytes; the WebAssembly libfaust of faustwasm threw `length_error`
or `bad_alloc` on a few calls out of 60, at positions that depend on the
names of the files and on what the earlier calls left in memory.
`check-aux-files-vptr` makes such a confusion visible natively : it copies
`libfaust.a` into `tests/signal-tests/vptr/`, rebuilds there the containers
of `AUX_LANGS` (`compiler/generator/<lang>/<lang>_code_container.cpp`, or
`VPTR_SOURCES`) from the current sources with `-fsanitize=vptr` and the flags
of the build (`VPTR_FLAGS_MAKE`, by default those of `build/libdir`), and
runs the 60 rounds against it; the first stream used as a type it is not
stops the run with `runtime error: member call on address ... which does
not point to an object of type 'std::stringbuf'`. The archive and the
sources must come from the same commit. Negative control : with
`VPTR_SOURCES` set to a copy of the container before the fix, the run stops
at its first call.

## Gate 6 — canonicity of the normal form

Run this gate when changing the normal form or the rules around it
(`compiler/normalize/`, `compiler/transform/`, the reveals of mix, FIR and
IIR, the interval rules of `compiler/signals/sighorizon.cpp`). The interval
analysis, and the acceptance or refusal of a program, are computed on the
normal form : equivalent writings of one computation should give the same
normal form, or at least the same intervals, so that a program is not
refused, or bounded less precisely, for the way it is written.

`tests/canonical-tests/` holds one directory per family : its `.dsp` files
are writings of the same computation, with the same controls and inputs
clipped to [-1, 1] (unbounded inputs would make every interval infinite).
`canonical.py` compares every writing with the first one (in name order) on
the output of `faust -norm` :

| status | meaning |
| :--- | :--- |
| `same` | the equations and their types are identical |
| `intervals` | the equations differ ; the intervals of the outputs have the same bounds and validity (a different lsb is reported) |
| `differs` | the intervals of the outputs differ |
| `error` | the writing does not compile |

`expected.tsv` records the status each writing is expected to reach, with
the reason when it is not `same`. The gate fails when a writing does worse
than expected ; a writing that does better is reported, and its
expectation raised with `make update`, which rewrites every status from
the run, worse ones included (read the report first), and keeps the
reasons. The text
of `-norm` depends only on the signal (names are numbered in the order of
the equations), and it was checked identical for faust built by Apple
clang, g++ 15 and clang 22.

```sh
make -C tests/canonical-tests check FAUST=<binary under test>
make -C tests/canonical-tests update FAUST=<binary>   # after an improvement
```

67 of the 101 writings import `stdfaust.lib`, for a library function
(`si.smooth`, `fi.fir`, `fi.iir`, `ba.bpf`, …) or only for `ma.SR`, and
depend on the `libraries` sub-project ; the others are written out in
Faust. The gate passes the library explicitly (`LIB`, the tree's
`libraries` by default, given as `-I` and `FAUST_LIB_PATH`) and refuses to
run when it has no `stdfaust.lib` (exit status 2) : with an empty
sub-project, faust would silently read the library installed on the
machine, whose `SR` may start at 1 and change the intervals. A run that
compares no writing gives no verdict either (exit status 2). The report
starts with the `Source commit:` of the binary and the path and sha of
the library : read them first.

## Gate 7 — the acceptance policy

Run this gate when changing the interval analysis, the certificates, the
checks of delays and soundfile parts, or the `-nocert` and `-mcs` options. It checks criterion 1 on small programs written for it, one
property per program.

`tests/acceptance-tests/` holds four directories :

| directory | content | expected |
| :--- | :--- | :--- |
| `accepted/` | delays the analysis must bound, a coefficient beyond `FLT_MAX` that must not stop the compilation, and programs whose code is defined although they are not certified free of NaN : a conversion of a value that may be NaN, an integer remainder by a divisor that may be 0 or -1, an integer power of variable exponent, a foreign function, a table index beyond the table, the square root of an input ; delays computed from a value that may be NaN, which the conversion to an integer gives the value 0 (a foreign function masked or held within bounds, the sine of an input) | accepted under every option set |
| `refused/` | delays that are unbounded, beyond the integer range, or possibly negative ; signals without any valid value, even kept away from the outputs | refused under every option set |
| `nocert/` | programs refused only for what the analysis could not prove | refused by default, accepted under `-nocert` |
| `mcs/` | programs certified for a duration between 10 and 60 seconds | accepted by default, refused under `-mcs 60`, accepted under `-mcs 60 -nocert` |

`make check` compiles every program of `accepted/` and `refused/` under
eight option sets (`cpp`, `ocpp`, `c`, `-double`, `-mcd 2000`, `-dlt 0`,
`rust -dlt 0`, `ocpp -ls`). `make check-nocert` compiles every program of
`refused/` and `nocert/` without and with `-nocert` : without, all are
refused ; with it, the programs of `nocert/` and the delay whose lower
bound only may be negative (`refused/delay-slider-negative.dsp`) are
accepted, and every other program of `refused/` stays refused.
`make check-mcs` compiles every program of `mcs/` under the three option
sets of its line in the table, then checks that the accepted program prints
its certified duration under `-lang cpp` and under `-lang ocpp` (which
writes its code without a factory).

```sh
make -C tests/acceptance-tests check FAUST=<binary under test>
make -C tests/acceptance-tests check-nocert FAUST=<binary under test>
make -C tests/acceptance-tests check-mcs FAUST=<binary under test>
```

Each line is a verdict (`ok` or `MISMATCH`, with the first error line).
A verdict comes from `verdict.sh` : `accepted`, `refused` when faust stops
with a refusal of the certification (one of its messages : `can't compute
the min and max values`, `possible negative values`, `highest` or `lowest
of a signal that may be invalid`, `certified for only`, `out of range
soundfile part number`, `invalid delay parameter range`, `too big delay
value`, `an integer remainder may stop the execution`, `a signal has no
valid value`), or `failed` for anything else : a syntax error, an unknown
symbol, a missing library, a signal or an assertion of the compiler is
never an expected refusal. The last line gives the number of verdicts and
of mismatches; every program and option set is run, and the gate fails
when there is at least one mismatch, or when no verdict was given. A new program goes in the
directory of its expected verdict, with a first comment line that says why.

To check the gate, move one program of `refused/` into `accepted/` in a
copy of the directory : `check` must report a mismatch for each of the
eight option sets, and fail. A program with a syntax error placed in
`refused/` must fail the gate too.

## Gate 8 — the compile-time budget

Compilation speed is criterion 4, measured elsewhere. This gate does not
measure it : it only checks that a change does not pass a ceiling.

`budget.py` compiles two sets of programs with the binary under test and
with a reference binary (normally the current `master-dev`), in single and
double precision, and keeps the best of `RUNS` runs of each. The sets are
the impulse tests (`tests/impulse-tests/dsp`) and the seven programs whose
compilation was the slowest against `master-dev` when the gate was set.
The gate fails when the ratio of the total times of a set passes `TOTAL`
(3 by default), when the ratio of one program passes `ONE` (8 by default),
when the binary under test refuses a program the reference accepts
(leaving out a costly program would lower the ratio), or when a compilation takes
more than `TIMEOUT` seconds (300 by default). A program the reference
refuses is left out and counted.
A reference time below `FLOOR` (0.05 s) counts as `FLOOR`, since a fixed
step of a few milliseconds multiplies the time of a program the reference
compiles at once.

```sh
make -C tests/compile-time-budget check FAUST=<binary under test> REF=<reference binary>
```

The gate passes the library explicitly (`LIB`, the tree's `libraries` by
default, as `-I` and `FAUST_LIB_PATH`) and refuses to run when it has no
`stdfaust.lib` (exit status 2) : the slowest programs import it, and the
library installed on a machine may refuse one of them for a cause foreign to
the compiler. The report gives both `Source commit:` lines, the path and sha
of the library and the machine with the
ceilings, then one line per set and precision : the number of programs measured and of programs the reference
refuses, the two total times and their ratio, the largest single ratio and its
program, then the programs over the
ceiling, refused by the binary under test, or too long. The last line
gives the number of failed legs. Run it on a quiet machine : a
measurement shared with another load only adds time, and can fail the gate
without a cause in the compiler. A failure caused by load disappears when
the gate is run again ; a failure caused by the compiler does not.

When the gate was set (2026-10-21, `eaf608dd1` against `1a52f7785`), the set
ratios were 2.0 to 2.2, and the largest single ratios were 5.7
(`reverb_tester`) and 5.6 (`table`).

## Accepted failures

A gate that does not know its legitimate failures stops at the first one
and hides everything after it. Run with `-k`, and read the following as
expected:

- **`-dlt` with `ocpp` or `-vec`.** `ERROR : '-dlt < INT_MAX' option can
  only be used in scalar mode and not with the 'ocpp' backend` is a
  documented refusal ; the harness defines no such leg.
- **Divergences that predate the change under test.** They must be listed
  with the date and the commit at which they were observed, otherwise
  they are indistinguishable from the regressions of the day. Observed on
  2026-10-21 with `master-dev` `1a52f7785` and `libraries` db56585, every
  `Make.gcc` leg, Linux x86-64, g++ 15 :
  - every program in the `sched` legs (`cpp` and `c`, double, float and
    `quad`) : the program crashes at run time (signal 11) ;
  - every program but three in the `fx` legs : they need the `ap_fixed`
    headers in `/usr/local/include/ap_fixed` (`sfx_t` is not declared
    without them) ;
  - `subcontainer1`, whose table reads `ma.SR`, until the two
    `master-dev-certification-9` fixes below : in the `-it` legs (the
    `-mem 2` legs among them) of `cpp`, `c` and `llvm`, and in every leg
    of `interp`, `interp1` and `julia`. A subcontainer merged in the main
    class copied its own `fSampleRate` next to the main one (the C++ does
    not compile : `redeclaration of 'int mydsp::fSampleRate'` ; julia
    rejects the struct), and the inlined fill of the table read the field
    in `classInit`, before `instanceConstants` wrote it (`llvm/double/it` :
    50 where the reference has 44100 ; the interpreter : 192000). Fixed
    in `db965ef60` for the interpreter (`classInit` stores the rate in
    the heap before the static init block) and in `1eb2fede2` for the
    others (the merged `instanceInit` stores the rate first, and the
    duplicate field is dropped). The observations below
    that list `subcontainer1` predate these fixes ; kept here for reading
    older logs.
  - in the float legs (`cpp/float`, `c/float`, their `vec` and `omp`
    legs, `ocpp/float`), nineteen programs beyond the tolerance : `bells`,
    `comb_bug_exp`, `comb_delay1`, `comb_delay2`, `grain3`,
    `long_convolution`, `math`, `modulations`, `osc`, `pow`, `priority`,
    `priority1`, `sound`, `table`, `table2`, `tester`, `tester2`, `tf_exp`,
    `vocal_impulse_train` ; in `ocpp/float/mcd0` and its `vec` legs,
    twenty-eight ;
  - in the `quad` legs, nine programs beyond the tolerance : `comb_delay1`,
    `comb_delay2`, `grain3`, `long_convolution`, `osc`, `sound`, `table`,
    `table2`, `vocal_impulse_train` ;
  - `sound` in the `cpp2/double/ecmem0`, `cpp2/double/osecmem` and
    `cpp3/double/vececmem0` legs: `ERROR : wrong size`, then a trap
    (observed 2026-10-01, `b1e46d6cf`).
  - `sound` in the `float` legs: see "Known harness defects" 5.
  - every program in the `ocpp` leg under `-dlt 0`: no response at all
    (observed 2026-10-07, `52de44cac`).
  - Observed 2026-11-02 with the compiler of `8f5262224`, built as 2.92.0
    (Apple clang 21.0.0, Apple M5, `cpp-core ocpp ocpp-float -k -j 8`). The
    emitted code is identical with and without the `-A` change of that
    commit, the only compiler change of its series:
    - `subcontainer1` in `cpp/double/it`: does not compile (duplicate
      member `fSampleRate`, `clone` not covariant ; fixed in `1eb2fede2`).
    - `bells`, `comb_bug_exp`, `comb_delay1`, `comb_delay2`, `grain3`,
      `long_convolution`, `math`, `modulations`, `osc`, `pow`, `priority`,
      `priority1`, `table`, `table2`, `tester`, `tester2`, `tf_exp` and
      `vocal_impulse_train` in `cpp/float` and `cpp/float/vec`: diverge
      beyond the tolerance, the same with `-ffp-contract=off`, so not a
      contraction (79 responses of 99, with `sound`).
    - `osc_enable`, `pow_float_int` and `pow_int_float` in `ocpp/double`,
      `ocpp/double/mcd0`, `ocpp/double/vec/lv0` and `ocpp/double/vec/lv1`
      (95 responses of 99). The `pow` ones give `2.5e+09` where the
      reference has `-1.79497e+09`: an out-of-range conversion to int,
      whose result depends on the platform.
    - In `ocpp/float`: the `cpp/float` list above without `math`, plus
      `osc_enable`, `pow_float_int` and `pow_int_float` (76 responses).
    - In `ocpp/float/mcd0`, `ocpp/float/vec/lv0` and `ocpp/float/vec/lv1`:
      the `ocpp/float` list plus `carre_volterra`, `cubic_distortion`,
      `lfboost`, `lowcut`, `osci`, `parametric_eq`, `phaser_flanger`,
      `spectral_tilt`, `thru_zero_flanger`, `virtual_analog_oscillators`
      and `zita_rev1` (65 responses).
  - `table2` in `cpp/double/mapp`, and in `llvm/double/mapp` and
    `interp/double/mapp`, up to `master-dev-certification-9` `f1bd542b6`
    (observed 2026-11-23 to 2026-11-30) : `-mapp` wrote `fmod(x, y)` as
    `x - y * float(int(x / y))` when the signals were built, the normal
    form distributed the division over `2 + x`, and at `x = 19` the read
    index of the table came out one cell off. The same holds for
    `remainder`, wrong besides for a negative quotient. Fixed in
    `93481e9f7` : `fmod` and `remainder` stay nodes through the normal
    form, and the computing form writes the approximation only outside
    the cone of the decisions (a table index, the amount of a delay, an
    integer conversion, a comparison...) ;
    `tests/compile-tests/mapp-remainders.py` checks it. Kept here for
    reading older logs.
  - Observed 2026-11-29 in the `llvm` (19) and `llvm1` (13) legs, each run
    alone, with `master-dev-certification-8` `16dbeab18` plus the LLVM fix
    of the tables read across containers, and with `master-dev`
    `ba7873735` (Apple clang 21.0.0, Apple M5, LLVM 23.1.6). Each failure
    below gives the same bytes, or the same crash, with the binary without
    the fix, but `int_power`, which that binary cannot compile:
    - `bs` in every `llvm` leg : diverges from frame 75001 ;
    - `subcontainer1` in `llvm/double/it` (fixed in `1eb2fede2`) ;
    - `prefix` in the `-vec` legs of `llvm`, and of `llvm1` but
      `lv0/fun`, `lv1/fun` and `gfun` : in those three, `dynamic-faust`
      crashes (signal 11) while it writes `prefix.o`, and the count, on
      the `.ir` targets only, missed it (2026-12-07, `463065630`, the
      same Mac : `prefix` fails in every `-vec` leg of `llvm1`, the three
      legs give 108, 109 and 109 responses of 110) ;
    - `table2` in the `-vec -lv 0` legs of `llvm` and `llvm1`, and in
      `llvm/double/mapp` up to `f1bd542b6` (see `table2` in
      `cpp/double/mapp` above) ;
    - in `llvm/double/vec/gfun` : `smoothdelay` crashes (signal 11) ;
      `priority1` crashes with `master-dev` ; `spectral_level` diverges
      with the branch ;
    - `constant` in `llvm/double/mapp` with `master-dev` ; `int_power` in
      `llvm/double/mapp` with the branch : one sample, 0 where the
      reference has 1.5e-05, and none without fast-math
      (`FAUST_OPT=FAUST_LLVM_NO_FM`) : the fast-math flags of the LLVM JIT
      on the approximations of `-mapp`. `int_power` passes there with
      `93481e9f7` (rizen, LLVM 21.1.8).
  - Observed 2026-11-30 with `master-dev-certification-8` `a71874d92`
    plus the renaming of the stack variables of an inlined function, in
    the families that renaming changes (each leg alone ; Apple clang
    21.0.0, Apple M5). Each failure is a failure of `a71874d92` too:
    - `interp` : `bs` and `subcontainer1` (fixed in `db965ef60`) in every
      leg, `prefix` and `sound` in the `-vec` legs, and in
      `interp/double/mapp` thirty programs (79 responses of 109) ;
    - `interp1` : `subcontainer1` (fixed in `db965ef60`) in every leg,
      `prefix` and `sound` (no `.fbc` produced) in the `-vec` legs ;
    - `wasm` (run without `--expose-wasm`, see "Known harness defects"
      10) : `sound` in every leg (fixed in the node wrapper, see "Known
      harness defects" 10), and in `wasm/double/mapp` twenty-eight
      programs, `sound` among them (80 responses) ;
    - `julia` : `subcontainer1` (fixed in `1eb2fede2`) in every leg,
      `prefix` in the `-vec` legs ;
    - `c` : every program of the `sched` legs ; `subcontainer1` in
      `c/double/it` and in the `-mem 2` legs of `c1`, `c2` and `cpp4`
      (fixed in `1eb2fede2`) ;
      in `c/float` and its `ftz2`, `omp` and `vec` legs the nineteen
      programs of the float list above, but `tester2`, plus
      `lazyselect_sharesums`.
  - Observed 2026-12-01 with `master-dev-certification-9` `93481e9f7`
    (rizen, Ubuntu, AMD Ryzen AI 9, g++ 15.2.0, LLVM 21.1.8), each leg
    alone. Each failure is a failure of `f1bd542b6` and of `master-dev`
    `ba7873735` too ; `master-dev` fails besides `pow_float_int` and
    `pow_int_float` in every `interp` and `interp1` leg :
    - `llvm` : `bs` in every leg, `subcontainer1` in `llvm/double/it`
      (fixed in `1eb2fede2`), `prefix` in the `-vec` legs, `table2` in
      the `-vec -lv 0` legs ;
    - `llvm1` (linked with `-no-pie`, "Known harness defects" 11) :
      `prefix` in the `-vec` legs, `table2` in the `-vec -lv 0` legs ;
    - `interp` : `bs` and `subcontainer1` (fixed in `db965ef60`) in every
      leg, `prefix` and `sound` in the `-vec` legs ;
    - `interp1` : `subcontainer1` (fixed in `db965ef60`) in every leg,
      `prefix` and `sound` in the `-vec` legs.
  - The float legs of the D backend, observed 2026-12-07 with the
    literals in float of `65336ba85` (Apple M5, ldc2 1.43.0, dub 1.42.0,
    each leg alone and with `-j 1`, "Known harness defects" 12 ; `sound`
    is not tested, 109 programs) :
    - `dlang/float` : `bells`, `grain3`, `lazyselect_sharesums`,
      `long_convolution`, `math`, `modulations`, `pow`, `priority`,
      `table`, `table2`, `vocal_impulse_train` beyond the tolerance (98
      responses), each in the list of the C or C++ float legs above ;
    - `dlang/float/vec` : the same, and `prefix`, which does not compile
      (`undefined identifier pfTemp3`, `pfTemp4`) (97 responses).
    The D code of before, its literals in double, failed besides
    `int_bool_left`, `int_power`, `neg_int_min` and `zita_rev1` in
    `dlang/float`, and `math` did not compile (`atan2` called with
    `(float, double)` matches two overloads) (94 responses).
  - Observed 2026-12-13 (Apple M5, Apple clang 21.0.0, `libraries`
    d02cd24), the scalar legs of the families this machine runs, the
    drivers computing an empty block first. The legs marked * give the
    same failures, and the same responses byte for byte, with the drivers
    that do not compute it :
    - `cpp/float`*, `ocpp/float`*, `c/float`* : the float list above,
      but `tester2` passes and `lazyselect_sharesums` is beyond the
      tolerance (3e-06 from frame 80) (92 responses of 111) ;
    - `c/quad`* : `math` does not compile (`isnanl`, `isinfl`
      undeclared) ; `long double` is `double` on arm64, and the other
      programs pass (110 responses). Fixed since 2026-12-22 : the C
      backend writes the type-generic macros `isnan` and `isinf` of C99
      for every precision, and the leg passes on all 111 programs ;
    - `signal/double`* : `bs`, which faust refuses (`accessing foreign
      variable 'count' is not allowed in this compilation mode`) ;
      `sound`, whose output is 0 from frame 1 ; `reverb_designer`,
      beyond the tolerance from frame 2738 (109 responses of 112) ;
    - `assemblyscript/double`* (`make asc`) : 24 programs whose
      AssemblyScript code `asc` refuses (`AS238`, `TS2322`, `TS1109`...),
      `comb_delay1`, `comb_delay2`, `grain3`, `int_add_wrap`,
      `int_power`, `int_rem_sign`, `long_convolution`, `modulations`,
      `osc`, `osci`, `priority`, `priority1`, `sound`, `subcontainer1`,
      `table`, `table1`, `tester`, `tester2`, `thru_zero_flanger`,
      `waveform2` to `waveform6` ; and `bs`, which reads `count` and
      diverges from frame 15001, where the block size changes (87
      responses of 112) ;
    - `cmajor` : `bs`, see "Known harness defects" 13 (110 responses of
      111) ;
    - `dlang/float` : the eleven programs above (100 responses of 111).
  - Observed 2026-12-22 with `master-dev` `12660a6d5` plus the C backend
    writing `isnan` and `isinf` (Apple M5, Apple clang 21.0.0, LLVM
    23.0.0git of MacPorts, Node 22.23.3, `libraries` d02cd24), every leg
    of the families this machine runs, `-k`, the chained families leg by
    leg, the D and `cmajor` legs with `-j 1`. Each failing program was run
    again with `e802366ea`, built with the same options, in a worktree
    with the same harness : in the legs of `Make.gcc`, the same failing
    programs in every leg, and the same code from faust up to the writing
    of the numbers (`50.0` for `5e+01`, `dd7433771`), but `math` in the C
    legs ; in the chained families, each program alone, the same
    divergence or the same crash :
    - `cpp/float`, `ocpp/float`, `c/float`, their `vec`, `mcd0` and `omp`
      legs : the list of 2026-12-13 (92 responses of 111) ; in
      `ocpp/float/vec/lv0` and `lv1`, `tester2` in place of `tf_exp` ; in
      the `ftz2` legs, the same without `tf_exp` (93). `math` diverges in
      `cpp/float` and now in `c/float` (output 75 of the first frame,
      14866.3, 3e-03 off) ; in `ocpp/float` it does not compile
      (`isnanf`, `isinff` undeclared) : `ocpp` writes a foreign function
      under the name its declaration gives for the precision ;
    - `c/quad`, `c/quad/vec`, `c/quad/omp` : all 111 programs ;
      `e802366ea` fails `math` in `c/quad` (110) ;
    - every program of the `sched` legs : the scheduler's atomics are
      written for x86 (`invalid output constraint '=a' in asm`,
      `atomic_xadd` and `CAS1` undeclared on arm64) ;
    - every program but `parseint`, `select2` and `waveform2` in the `fx`
      legs, `sfx_t` undeclared although the `ap_fixed` headers are
      installed : `archs/controlTools.h` includes
      `faust/dsp/fixed-point.h` only under `HAS_FX`, which no rule of the
      harness defines ;
    - faust crashed (signal 11) on thirteen programs in
      `cpp1/double/mem1fpgamemth0` (`comb_delay1`, `comb_delay2`,
      `grain3`, `long_convolution`, `modulations`, `osc`, `osci`,
      `priority`, `table`, `table2`, `tester`, `tester2`,
      `thru_zero_flanger` ; 98 responses) and on `table` in
      `cpp1/double/mem1fpgamemth2` (110), after writing the same part of
      the code. Fixed since 2026-12-22 : under `-mem1` and `-mem2`, an
      array moved in `iZone`/`fZone` leaves a `NullDeclareVarInst`, which
      has no address, and the filter of the subcontainers' `fSampleRate`
      in `mergeSubContainers` (`1eb2fede2`) read the name of every
      declaration. With the fix, the two legs give 111 responses, the
      other legs of `cpp-core`, `ocpp`, `ocpp-float`, `cpp1` to `cpp4`,
      `c1` and `c2` the same failing programs as above, and no program of
      `dsp/` crashes faust under `-it -mem1` or `-mem2` and
      `-fpga-mem-th 0`. Only `cpp` and `c` accept these options, so the
      other families were not run again ;
    - `sound` in `cpp2/double/ecmem0`, `cpp2/double/osecmem` and
      `cpp3/double/vececmem0`, as above ;
    - the controls legs : `int_bool_left`, `mixer` and `panpot` in the
      double legs (98 responses of 101), thirty programs in the float
      legs (71) ; not investigated ;
    - `llvm` : `bs` in every leg, `prefix` in the `-vec` legs (a crash in
      the three `-fun` legs), `table2` in the `-vec -lv 0` legs ; in
      `llvm/double/vec/gfun`, `smoothdelay` (signal 11) and
      `spectral_level` (bus error) ;
    - `llvm1` : `prefix` in the `-vec` legs (`dynamic-faust` crashes in
      the three `-fun` legs), `table2` in the `-vec -lv 0` legs ;
    - `interp` : `bs` in every leg, `prefix` and `sound` (an assertion of
      `interpreter_instructions.hh`) in the `-vec` legs ; `interp1` :
      `prefix` and `sound` in the `-vec` legs ;
    - `julia` and `dlang/double/vec` : `prefix` in the `-vec` legs ;
      `dlang/float` (100 responses) and `dlang/float/vec` (99), as on
      2026-12-07 ; `signal/double`, `assemblyscript/double` (87 responses
      of 112) and the three `cmajor` legs (`bs`), as on 2026-12-13.
    The `wasm`, `wast`, `rust`, `java`, `mute` and `me` legs pass, and
    `make -C tests/compile-tests check-scripts`.
  - Gate 2, observed 2026-11-30 (rizen, `libraries` d02cd24, 2629
    references) : `ac15_jump_test` and `bassman_middle_jump_test` fail
    in the four legs with `master-dev` `ba7873735` and with the branch.
    `tonestacks.lib` writes the coefficients `a3`, `b3`, `a2` and `b2` as
    sums of monomials of the switch `m` whose terms cancel at `m = 1`. In
    double, the trusted 2.88.0 and the compilers from 2.93 on are each
    off the exact output (0.8673063794, checked with mpmath and `-quad`)
    by about 1e-7, by different amounts : 9.2e-8 with 2.88.0, 4.2e-8
    from 2.93. The remedy belongs to the compiler, not to the library :
    `m * m = m` for a boolean signal, and the constants of a sum folded
    exactly, one rounding per coefficient.

A program that is already broken cannot witness a second breakage: an
innocuity test run over an already-failing case has no power there, while
producing a report that looks exactly like a passing one.

A third class must **not** be added to this list: divergences caused by
fused-multiply-add contraction. They are not accepted failures, they are
a gate that was not pinned — see "The arithmetic of the C++ compiler"
above, and fix the flags rather than excuse the tests.

## What continuous integration covers today

| workflow | what it actually does |
| :------- | :-------------------- |
| `ubuntu.yml` | builds, then the Java impulse leg (`java -k`, double, scalar), then `tests/impulse-tests make github_action` |
| `macos.yml` | builds only, no test |
| `windows.yml` | builds only, no test |
| `libfaust.yml` | manual only (`workflow_dispatch`) : builds and packages libfaust, no test |
| `jax-tests.yml` | builds, then the jax / nnx / linen tests |

`github_action` is three Rust legs and **one** C++ leg, and the workflow
adds one Java leg, all in `-double` scalar. No `-vec`, no `ocpp`, no float, no library specification. Vector
backend regressions are invisible to it by construction, which is why the
gates of this document are run by hand before anything is trusted.

## What a run report must state

A number without its command is not a measurement. A report of any gate
states:

- the exact command line, including `FAUST_OPT`;
- the compiler under test by the `Source commit:` line of its
  `--version`, and the trusted compiler that produced the references, by
  version and commit. A scripted gate prints, at the top of its verdict,
  the commit it actually built on each side; read it first and compare
  it with the expected one — a gate script derived from another by text
  substitution once rebuilt the previous branch while reporting on the
  new one;
- the sha of the `libraries` sub-project;
- the C++ compiler by name and version, and the machine;
- **how many programs were actually compared** — "zero divergence" means
  nothing without the count, because a gate that fails on both sides
  passes double failures in silence;
- which failures were expected, from the list above.

## Known harness defects

These are the places where the procedure above is correct but the tooling
does not protect it.

1. **Outputs do not depend on the options.** `tests/output/<test>.out`
   records nothing about the options that produced it, nor about the
   faust binary or the reference it was compared with, so re-running with
   a different `FAUST_OPT`, another binary or new references does not
   invalidate it: make answers `Nothing to be done for 'check'` and tests
   nothing. This is why `make clean` is
   mandatory. *Fix:* make the outputs depend on a stamp holding
   `FAUST_OPT` and the identity of the faust binary.

2. **The reference stamp is written but never read.** `make reference`
   writes `tests/reference/PARAMS` (faust version, `FAUST_OPT`, sample
   count, sample rate, tolerance), but `check` never opens it, and
   `PARAMS` has only an order-only prerequisite (its directory), so once
   written it is never rewritten. After a
   partial deletion of the `.ref` files without `make distclean`, it
   lies. *Fix:* have `check` print `PARAMS` in its header and refuse a
   reference set that was not produced by the declared trusted compiler;
   add the `libraries` sha and the C++ compiler to it. `PARAMS` also
   keeps only the first line of `--version`, so it records the release
   and, for a binary that prints it, loses the commit : record the
   `Source commit:` line by matching it (`grep '^Source commit:'`) rather
   than by its position, since releases up to 2.88.0 do not print it.

3. **Some impulse targets chain their legs in one recipe.** The legs run
   through `Make.gcc`, and `java`, are targets of their own (see Gate 1).
   Still chained : `all` (one line per family, so `make all -k` stops at
   the first failing family), `github_action` (which the continuous
   integration runs without `-k`), and the `wasm`, `wast`, `llvm`,
   `llvm1`, `interp`, `interp1`, `rust`, `dlang`, `julia` and `cmajor`
   families. A recipe that chains independent runs as successive lines
   stops at the first failure, and `-k` will not save it.

4. **The error and warning suites are wired to nothing.**
   `tests/error-tests/CMakeLists.txt` declares one `add_test` per file
   with `WILL_FAIL TRUE`, which is exactly right, but no
   `add_subdirectory` includes it and the build registers no ctest tests.
   The same holds for `tests/warning-tests`. Gate 7 checks the acceptance
   and refusal of the certification ; the syntax and typing errors these
   two suites cover are checked by nothing.

5. **The soundfile buffers do not follow the DSP precision.** The impulse
   architectures create `SoundUI` with `is_double = sizeof(FAUSTFLOAT) ==
   sizeof(double)`, and `FAUSTFLOAT` is `double` in every leg. In the
   `float` legs (`-single`) the generated code reads `float**` buffers
   that were filled as `double`, so `sound` ends with `ERROR : isnan`
   (observed 2026-10-01, `b1e46d6cf`). *Fix:* derive `is_double` from the
   precision the DSP was compiled with. `tests/soundfile-tests` passes it
   explicitly.

6. **The impulse driver leaks memory.** `impulsearch` does not free all
   it allocates, so under AddressSanitizer every program fails on
   LeakSanitizer before its output is compared: the leg shows 0 responses
   of 102, which looks like a catastrophe and is only a false start. Run
   with `ASAN_OPTIONS=detect_leaks=0`. *Fix:* free what the driver
   allocates.

7. **Parallel legs raced on their output directory** — fixed: the rules
   that write the first file of a leg into `ir/<outdir>` did not depend
   on the rule that creates it, so under `-j` faust could open
   `ir/<outdir>/APF.cpp` before `mkdir -p` had run. The program failed
   with `ERROR : file '…' cannot be opened` and counted as a failure of
   the leg; rerun alone, it passed (observed in `ocpp/double/vec/lv1`
   with `ocpp ocpp-float -k -j 20`). Each such rule, in `Make.gcc` and
   the other `Make.*` files, now has the directory as an order-only
   prerequisite: `ir/$(outdir)/%.$(ext) : dsp/%.dsp | ir/$(outdir)`.
   Kept here for reading older logs: a program that failed this way,
   and only under `-j`, says nothing about the compiler.
8. **Dead rules for `control`.** Several harness files keep a rule for
   `dsp/control.dsp`, a program that no longer exists. They are never
   used. *Fix:* remove them.
9. **The tool of a family is built by its first leg, in parallel with it.**
   Under `-j`, the programs of the first `interp1` leg ran before
   `impulseinterp1` existed (`./impulseinterp1: No such file or
   directory`, every program of `interp1/double` failed); the next legs,
   and the same leg rerun, passed. The same in `signal` (observed
   2026-12-13) : every program of the leg, `../impulsesignal: No such file
   or directory`. *Fix:* build the tool before the legs
   (`make impulseinterp1`, `impulsellvm`, `impulseinterp`,
   `impulsesignal`), or make it an order-only prerequisite of each
   response. The rule of the tool in `Make.llvm`, `Make.interp`,
   `Make.interp1` and `Make.signal` depends on `archs/controlTools.h`, as
   in the `Makefile` : a change of the driver alone rebuilds it.
10. **Some families need a runner the machine may lack.** Observed on
    2026-11-30 (Apple M5, Node 22.12, binaryen of MacPorts):
    - `wasm` runs `node --expose-wasm`, a flag Node 24 refuses (`bad
      option`; checked 2026-12-03 : Node 24.22 of MacPorts refuses it,
      Node 18.14 and 22.12 to 22.23 accept it): every response is
      missing. The legs run with the flag removed : `make -f Make.web
      wasm ... 'runnode=(cd $(dir $1) && node $(notdir $1)) > $2 || (rm
      -f $2; false)'`.
    - `wast` assembled with `wasm-as`, which refused the imports faust
      wrote (`expected import module name`): every response was missing,
      up to `bfe64a2b9`. The text itself was the cause, not binaryen : the
      imports in the syntax that preceded the WebAssembly standard
      (`(import $sin "env" "_sin" (param f64) (result f64))`), `if`
      without `then`, `tee_local`, and no definition of `min_i` and
      `max_i`, which `instanceConstants` calls (a prototype marked them as
      written) ; `wasm-tools parse` refused it as well. The backend now
      writes the standard syntax, and `Make.web` assembles with
      `$(WASMAS)`, by default `wasm-as --enable-nontrapping-float-to-int`
      (binaryen leaves off `i32.trunc_sat_*`, which node runs) ;
      `WASMAS="wasm-tools parse"` works too. Observed 2026-12-03 with that
      fix (Apple M5, Node 22.12, binaryen 132, wasm-tools 1.230.0) :
      `wast/double`, `lp`, `dlt0`, `dlt256`, `ftz1` and `ftz2` pass on all
      110 programs, `wast/double` with `wasm-tools parse` too ;
      `wast/double/mapp` on 83 : faust stops on the assertion of
      `wast_instructions.hh` that a local is declared without a value, on
      the 27 programs that diverge in `wasm/double/mapp` (the same with
      `4676c5407`).
    - `sound` failed in every `wasm` leg (`memory import must be a
      WebAssembly.Memory object`) up to `4676c5407` : a module with a
      soundfile imports its memory, and the node wrapper
      (`architecture/webaudio/wasm-standalone-node-wrapper-double.js`)
      neither gave it one nor built the soundfile. It now does both, as
      the faustwasm runtime does, and fills each part as the
      `TestMemoryReader` of the C++ impulse architectures. Observed
      2026-12-03 with that fix (Apple M5, Node 22.12) : `wasm/double`,
      `dlt0`, `dlt256`, `ftz1` and `ftz2` pass on all 110 programs,
      `wasm/double/mapp` on 83 (27 failures, where the observation of
      2026-11-30 above counted 28 with `sound`).
    - Observed 2026-12-13 with `wasm, wast : loops test their end before
      their code` (Apple M5, Node 22.23.3, binaryen 132, `libraries`
      d02cd24) : the 13 legs of `wasm` and `wast`, the `mapp` legs
      included, pass on all 112 programs, the node wrapper computing an
      empty block first (Gate 1).
    - `jsfx` runs `./impulsejsfx`, which no rule of the harness builds.
    - `rnbo` needs Max with the RNBO package : the patch of each program
      is opened in Max (`open`, then 15 s), and its `rnbo~` object
      exports the C++ code into `archs/rnbo`, which `impulsernbo`
      compiles. Every response was missing up to `020e2fc95` : the rule
      gave `-cpp_path $(realpath archs/rnbo)`, empty while the directory
      does not exist, and `faust2rnbo` took the next option as the path
      (`cannot open file 'rnbo_source.cpp'`). The rule now makes the
      directory, runs `faust2rnbo` with the directory of `$(FAUST)` first
      in `PATH` and `FAUSTARCH` set to `architecture/` (the binary of the
      build tree answers `-archdir` with `build/share/faust`), and removes
      the previous export first : a patch that Max does not export fails
      the build instead of testing the previous program again. Max does
      not reload a patch whose window is still open, and the windows stay
      open : close them, or quit Max, before running a program again.
      Observed 2026-12-03 (Apple M5, Apple clang 21.0.0, Max 9.2.1, RNBO
      1.4.6), the whole leg, then 110 programs, the first twelve with the
      binary of `020e2fc95` and the others with that of `6cfc0cf6f`,
      rebuilt during the leg (the two commits differ only in tests) : 101
      pass. `sound` and `bs` stop in faust (Codebox has no soundfiles, and
      does not allow the foreign variable `count`) : the list now leaves
      them out. `priority1` did not compile : the C++ export of RNBO writes
      `a < b <= c` where the Codebox code has `((a < b) <= c)`, the same
      value in C++, which clang 21 refuses by default ; `GCCOPTIONS` now
      has `-Wno-parentheses`, and `priority1` passes. Six failures
      remain, of RNBO or of the Codebox backend :
      - `math` : no export. The Codebox code calls `isinff` and
        `copysignf`, which `codebox_instructions.hh` does not translate
        (the probable cause, not checked in the Max console) ;
      - `int_bool_left` : 0 - INT_MIN does not wrap. The Codebox backend
        writes an integer subtraction with a plain `-` ;
      - `pow_float_int`, `pow_int_float` : the `imul` of RNBO
        (`RNBO_Math.h`) returns the product as an unsigned integer under
        `number`, where ECMAScript `Math.imul` returns a signed one ;
      - `int_power` : 1/0 gives 0 where the reference has +inf, probably
        the division of RNBO ;
      - `nfc_decoder` : the first sample of each run differs by 5e-06 ;
        not investigated.

      71 programs print `ERROR runDSP in checkDefaults after
      'instanceInit'` on the error channel, which does not fail the leg ;
      not investigated.

    A family whose runner is missing produces no response at all : the
    report names it as not run, it is never a pass.
11. **`llvm1` links objects that are not position independent.**
    `dynamic-faust` writes non-PIC object code, and `Make.llvm1` links it
    with `GCCOPTIONS`, which does not say `-no-pie`. A toolchain that
    links position-independent executables by default (g++ on Ubuntu)
    refuses every link (`relocation R_X86_64_32 against ... recompile
    with -fPIE`) : every leg yields 0 responses, on both sides, and a
    comparison of the two compilers finds no difference (observed
    2026-11-30, rizen, g++ 15.2.0). Run the legs with
    `GCCOPTIONS="-O3 -I../../architecture -Iarchs -pthread -std=c++11
    -no-pie"`. *Fix:* have `dynamic-faust` write position-independent
    code, or add `-no-pie` where the toolchain needs it.
12. **The D legs cannot run with `-j`.** The D backend names the dub
    package of every program after its class, `/+ dub.sdl: name "mydsp"
    +/`, and `dub run --single` builds each one in the same cache
    directory (`~/.dub/cache/mydsp/~master/build/...`). Two programs built
    at once overwrite each other's object (`ld: file is empty`), or one
    runs the executable of the other, whose response is then compared
    with the wrong reference (`input1 : 0 different from input2 : 10` on
    the header) : with `-j 6`, 16 responses of 109 in `dlang/float`
    (observed 2026-12-07). Run the D legs with `-j 1`. *Fix:* a package
    name of its own for each program.
13. **The `cmajor` leg cannot run with `-j`.** Each rule of `Make.cmajor`
    writes the Cmajor code, the C++ that `cmaj generate` makes of it and
    the executable to the same three files of the current directory,
    `cmajordsp.cmajor`, `cmajordsp.h` and `impulsecmajor`, whatever the
    program. Two programs built at once overwrite each other's files :
    `cmaj` reads a file still being written (`A brace-enclosed
    declaration should not be followed by a semicolon`), or a response
    comes from the executable of another program. Observed 2026-12-13
    (Apple M5, Cmajor 1.0.3209) : with `-j 8`, 93 of the 111
    programs failed ; with `-j 1`, 110 responses, and `bs`, which faust
    refuses (`accessing foreign variable 'count' is not allowed in this
    compilation mode`). Run the leg with `-j 1`. *Fix:* files named after
    the program, under `ir/$(outdir)`.

## Still to be settled

- **`lfboost` in the float controls legs** : an error of 6.2e-5 against the
  double reference with the branch, 4.2e-5 with `master-dev` (tolerance
  5e-5), at the pass where every control is at its minimum ; a defect of
  the computing form, open.

- **`tf_exp` in the float `-ftz 2` legs** : 3e-6 against a tolerance of
  2e-6 with the branch, passed by `master-dev` ; a constant factor taken
  out of a delay line rounds otherwise in single precision (see Gate 1).
  To decide : an entry for `tf_exp` in `FLOAT_TOLERANCES`, or a change of
  the rule.

- The status of each of the other suites under `tests/` — gate,
  informative, or abandoned. This has to be written down once.
- What "a reasonable time" means for criterion 1: a per-program
  threshold, or a global one over the corpus.
- Whether the library gate should run in float as well as double, as the
  impulse suite already can.
- A "hostile controls" leg for Gate 4: control values outside their
  ranges, NaN and infinities injected by the driver under
  AddressSanitizer — what the impulse driver avoids by construction.
