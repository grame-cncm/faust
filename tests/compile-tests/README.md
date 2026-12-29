
# Compile tests

### Prerequisites
- `faust` must be available from the command line or from the `build/bin` folder. It must be compiled with all backends but the `interp` backend.

### What's being done
All examples found is the `examples` and `regression` folders are compiled using all the available backends (apart the `interp` backend). In addition and for the c, cpp and ocpp backends, the output is also compiled using the available compilers.


Type `make help` for details on the available targets.


### The regression scripts

Each script below checks one defect once fixed. `make check-scripts
FAUST=<binary>` runs those that need only faust and a C/C++ compiler
(`backend-regions`, `clock-regions`, `dead-recursion-members`, `directed-rounding`, `display-contexts`, `display-tail-sharing`, `division-by-zero`, `exe-path`,
`family-writable`, `filter-gain`, `hoist-negation`, `llvm-foreign-functions`,
`mapp-remainders`, `multiplicative-algebra`, `phase-decisions`,
`infinite-coefficients`, `integer-pow`, `defined-integer-operations`, `power-nature`,
`ocpp-examples`, `random-regions`, `region-diagrams`, `spectral-diagrams`, `step-regions`, `svg-inner-process`, `svg-root-name`, `trig-special-angles`) ;
`make check-scripts-all` runs every one, the others needing Java, Julia,
Cargo, Node, the Xilinx `ap_fixed.h` header or the static libfaust of the build
(`SCRIPT_ARGS` passes their paths). One verdict per script ; the target fails when one script fails.

### The examples of the clock regions, of spectral and of convolve

`ocpp-examples.py` compiles and runs the examples that only `-lang ocpp` compiles: those of
`examples/` whose header says ``Needs '-lang ocpp'``. In float and in double, three seconds of a
noise, the buttons and the boxes pressed after one second: the samples must be finite, not all
zero, and below 10. The code is compiled in C++14, as by the faust2 scripts, and the DSP must not
need more than the usual alignment, that `new` would not respect. A convolve receives a response of one impulse per file, and the files its label
names must exist. The other backends must refuse each program with a message. `--plant` checks that
a silent output, an infinite sample and a missing file are seen. The targets that compile the
examples by the other backends leave these programs out.

### Defined integer operations

`defined-integer-operations.py` runs, under the undefined-behaviour sanitizer, the
conversion to an integer of a value that may be NaN (it gives 0 ; a NaN operand of `min` or
`max` makes it return the other one, whose values the conversion then sees), extreme and
negative constant exponents (powers beyond 32 bits in the normal form, a negative constant
left by the constant propagation), an integer remainder by a
divisor that may be 0 or -1 (x % 0 gives 0, -2147483648 % -1 its exact value, 0), a
power of integers whose exponent may be negative, a real (the product of k factors
wrapping on 32 bits, converted ; for a negative exponent, 1 / the wrapped product of |k|
factors, +inf when it is 0) on 15 bases and 111 exponents, and the selector of `-selectn` (a real converted
to the index of a leaf : beyond the integers it saturates, NaN reaches the leaf its failed
comparisons give it), compared with the tree of comparisons. Legs : `cpp`, `ocpp` and `c`,
`ocpp -selectn` for the selector, single and double precision :

```sh
python3 tests/compile-tests/defined-integer-operations.py --faust build/bin/faust
```

### The certified gain of a filter, and the directed rounding

`filter-gain.py` builds the interval sources and calls `filterGain`, which bounds the L1
norm of the impulse response of an IIR filter from a block length after which its
companion matrix contracts, proved in double-word arithmetic : for stable filters (the
pink noise filter, first order, resonators up to r = 0.999, a cascade) the bound must
exist, be at least the L1 norm and within 1e-4 of it, from a response of at most 65536
samples ; for a pole on or outside the unit circle, no bound. In double, the error bound
of the squarings exploded and a NaN norm ended the search : the pink noise filter was
certified from 524288 samples (0.7 s of compilation for table and reverb_tester).

`directed-rounding.py` compares, bit for bit on 28 million operand pairs, the directed
rounding of products and quotients by a fused multiply-add with the exact comparison of
128-bit significands it replaces where nothing underflows :

```sh
python3 tests/compile-tests/filter-gain.py
python3 tests/compile-tests/directed-rounding.py
```

### The multiplicative algebra, before the natures

`multiplicative-algebra.py` checks the values of products and quotients simplified before
the natures are known, read through `* 2147483647 + 1` (an integer 1 wraps to
-2147483648, a real 1.0 gives 2147483648.0) : `n/n` and `x/x` are the integer 1,
`(n*4)/(n*2)` is 2, `n*4/2` is `2*n`, `(n*1.0)/n` is 1.0 ; and `(0.5*r)*(0.5*r)`, r the
integer state of a noise generator, stays a real product (no integer square of r, which
would wrap). Legs : `cpp` and `ocpp`, single and double precision :

```sh
python3 tests/compile-tests/multiplicative-algebra.py --faust build/bin/faust
```

### The nature of a power of integers

`power-nature.py` checks that `pow(x, k)` of integers is an integer when the sign of k,
computed on the structure, proves k >= 0, and a real otherwise (the wrapped product
converted, its inverse for k < 0), read through `* 2147483647 + 1` : `pow(2, n) * 2`, n in
[0, 100], is 0 at n = 31 ; `pow(2, m) * 2`, m in [-1, 100], is -4294967296.0 at m = 31 ;
`pow(0, m)`, a possible division by 0, compiles and is +inf at m = -1 ;
the same under `-norui` ; `-fui` folds `pow(2, 34 - 3)` as written by hand, an integer ;
two constants are folded to the value the code computes (`pow(3, 0)` the integer 1,
`pow(2, -31)` 1 / -2147483648) ; `pow(0, -1)` and `pow(2, -32)` are refused. The sign at run
time : each rule that proves an exponent >= 0, pushed to NaN, -0.0, the infinities, values
beyond the integers and divisors 0 and -1, never gives a negative exponent. Legs : `cpp`
and `ocpp`, single and double precision :

```sh
python3 tests/compile-tests/power-nature.py --faust build/bin/faust
```

### The power in the interpreter of the signals

`signal-renderer-pow.py` links a runner with the static libfaust (`build/lib/libfaust.a`,
or `--libfaust`) and runs the interpreter of the signals (`signalRenderer`,
`createSignalDSPFactoryFromString`) on `pow(b, k)` : an integer power for k in [0, 70],
the product wrapping on 32 bits (it was `std::pow` in double converted to int, undefined
beyond the integers : INT_MIN for `pow(3, 21)`), a real power for k in [-40, 70], whose
base 0 gives +inf at run time (the interpreter divided with the folding of constants, which
refuses a divisor 0). 15 bases, double precision :

```sh
python3 tests/compile-tests/signal-renderer-pow.py --faust build/bin/faust
```

### A certain division by 0

`division-by-zero.py` compiles programs that divide by a constant 0, written as a division
(`1/0`, `_/0.0`) or as a power of 0 with a negative exponent (`pow(0.0, -1)`, `pow(0,
-0.5)`, `pow(0.5 - 0.5, -2)`, which stands for 1 / 0^|k|) : each must stop with `ERROR :
division by 0` ; a power of 0 used to be folded to INFINITY. A power of 0 with an exponent
>= 0, and a power whose base may be 0 only at run time, must compile :

```sh
python3 tests/compile-tests/division-by-zero.py --faust build/bin/faust
```

### Infinite coefficients in a sum

`infinite-coefficients.py` compiles a sum whose terms have an infinite
coefficient (`1e308*10`, `ma.INFINITY*2` in single and double precision) :
the normal form must finish within 30 seconds (the common divisor of the
terms keeps its symbols, its coefficient dropped and not divided out) :

```sh
python3 tests/compile-tests/infinite-coefficients.py --faust build/bin/faust
```

### The additions of a merge

`merge-sums.py` checks that the additions of a merge `:>` give the code of the
same additions written `+` (two equal recursions are computed once), that the
decoder of `oneSourceToStereo.dsp` keeps its factored gains (its operations are
counted), and that a merge and a `sum(i, N, C)` of 8192 terms compile within a
minute, with the right values on a bus of 200 lines :

```sh
python3 tests/compile-tests/merge-sums.py --faust build/bin/faust
```

### Sine, cosine and tangent of a special angle

`trig-special-angles.py` folds sin, cos and tan of 22 constant angles : at
a multiple of pi/6 (sin, cos) or pi/4 (tan) written from `ma.PI`, the
constant in the code must be the exact value when it is representable (0,
+-1/2, +-1, a zero being +0) ; an angle only close to a special one
(`sin(0.000005)`), or one without a representable value (pi/3 for sin, the
pole pi/2 for tan), keeps the library value :

```sh
python3 tests/compile-tests/trig-special-angles.py --faust build/bin/faust
```

### Files excluded from tests

- `faust-stk` : the 'c' backend doesn't compile due to C++ specific implementation of foreign functions.
- `TODO` : files names containing TODO

### Fixed-point C++ table regression

`fixed-point-tables.py` compiles generated C++ with the shipped
`faust/dsp/fixed-point.h` and the Xilinx `ap_fixed.h` headers. It covers static
and writable real tables, mixed integer/real tables, several fixed-point sizes,
inline tables and the memory manager. Use a C++ compiler compatible with your
Xilinx headers (for example GCC with libstdc++):

```sh
python3 tests/compile-tests/fixed-point-tables.py \
  --faust build/bin/faust --cxx g++ \
  --ap-fixed-include /path/to/xilinx/include
```

### Non-finite constants

`nonfinite-constants.py` generates a program whose outputs are the constants
+inf, -inf and `1e38 * 10` (an infinity in single precision, folded in double)
at its first sample, in single and double precision, and runs it with the
cpp, ocpp, Julia, Rust and Java backends: the sign of -inf is kept, ocpp tests
a constant in the precision of the program, and the languages without the C
macro `INFINITY` use their own constants (`Inf32`, `f32::INFINITY`,
`Float.POSITIVE_INFINITY`, `f32.POSITIVE_INFINITY`, `float('inf')`...). `--backends dlang`
compiles the D code with `ldc2` (stubs replace the dplug imports), `--backends csharp`
checks the generated C# names, `--backends wast` checks the generated WAST names,
`--backends asc` compiles the AssemblyScript code with `asc` and runs it with Node
(`--asc`, `--node`), `--backends nnx linen` checks generated Python names and validates
syntax with `ast.parse`; Rust needs Cargo with `libm` and `num-traits` (`--offline`
for cached dependencies):

```sh
python3 tests/compile-tests/nonfinite-constants.py --faust build/bin/faust
python3 tests/compile-tests/nonfinite-constants.py --faust build/bin/faust --backends dlang csharp asc nnx linen wast
```

### Math functions out of their domain (Julia, Cmajor)

`math-domain.py` reads -2 and runs `sqrt`, `log`, `log10`, `asin`, `acos`,
`acosh`, `atanh` and `pow(x, 0.5)`, which must give NaN as in C (Julia's
functions throw `DomainError` there), then `isnan` and `isinf` as integers
(Cmajor's return a `bool`) and the constant -inf, in Julia and with
`cmaj render`, in single and double precision:

```sh
python3 tests/compile-tests/math-domain.py --faust build/bin/faust
```

### Float-to-integer conversions in Julia

`julia-float-to-int.py` runs `process = _ : int;` in Julia on 0.5, -2.7, NaN,
1e10, -1e10 and 3e9, in single and double precision: the conversion
saturates (0 for a NaN, the nearest bound of the Int32 range beyond it), as
in the C++ (arm64) and WebAssembly backends, where `trunc` threw
`InexactError`:

```sh
python3 tests/compile-tests/julia-float-to-int.py --faust build/bin/faust
```

### Integer powers with run-time exponents

`integer-pow.py` executes the C++ regression, including `-ffast-math`.
`integer-pow-backends.py` compiles and executes six integer-power expressions
in both single and double precision for Rust and Julia, including `25^6`, negative bases,
and values near the Int32 limit. An exponent not proven >= 0 (`6*s`, `2*s - 1`) makes the
power real (`power-nature.py`) : the integer product converted, `2^-1` is 0.5.

```sh
python3 tests/compile-tests/integer-pow.py --faust build/bin/faust --cxx clang++
python3 tests/compile-tests/integer-pow-backends.py --faust build/bin/faust
```

The backend test requires Cargo (`libm` and `num-traits`) and Julia
with `StaticArrays`. Use `--backends rust julia` to select installed
toolchains, `--offline` for cached Cargo dependencies. A missing toolchain or a failed compilation fails the test;
backends are never silently skipped. Each backend/precision leg compares six
expressions over two samples.

### Hoisting of negated constants

`hoist-negation.py` checks that a negated constant or control-rate
expression (`0 - exp(-k)`, `0 - expm1(-k)`, `y*-1`) used once in a
select2 branch is computed in `instanceConstants` or once per block, not
in the sample loop, with the cpp, c and ocpp backends:

```sh
python3 tests/compile-tests/hoist-negation.py --faust build/bin/faust
```

### Integer decisions on a phase

`phase-decisions.py` compiles `int(k * ba.period(N) / N)` for literal periods N, and the
voice selector of the formant model, `int(k * ba.period(k*P) / (k*P))` with `P = int(SR/10)`,
at ten sampling rates. Over a whole period of each output, with the cpp and ocpp backends in
single and double precision, the value must equal the exact integer quotient computed in
64-bit integers by the runner. The literal periods 49 and 98 are a known defect, printed and
not counted: the normal form writes the division by N as a product by fl(1/N):

```sh
python3 tests/compile-tests/phase-decisions.py --faust build/bin/faust
```

### fmod and remainder under -mapp

`mapp-remainders.py` compiles table reads at an index computed by `%` on reals
(the read index of `table2`, `(x + 2) % 7` with `x = +(0.1) ~ _`), and `int()` of
`fmod` and of `remainder`, with and without `-mapp` : with the cpp and ocpp
backends, single and double precision, the outputs must be the same bit for bit
over 3000 samples, since in the cone of the decisions fmod and remainder stay the
exact functions. It then checks the code under `-mapp` : an fmod or a remainder
that reaches no decision is written without a call to fmod or remainder (the
quotient of remainder is rounded by `rint`, ties to even), and the same one under
`int()`, or by a divisor that may be 0, keeps its exact function:

```sh
python3 tests/compile-tests/mapp-remainders.py --faust build/bin/faust
```

### Dead members of a recursive group

`dead-recursion-members.py` compiles a recursion whose body chooses, by a
constant, between a one-pole high-pass and a cascade of two one-pole
low-passes (issue #1447), written three ways : `select2(0, ...)`,
`select2(m == 1, ...)` with `m = 0`, and a sum weighted by `m == 0` and
`m == 1`. The unselected low-passes are read by nobody once the choice is
simplified ; with the cpp, c and rust backends, the loop of `compute` must
update one state, the one of the high-pass:

```sh
python3 tests/compile-tests/dead-recursion-members.py --faust build/bin/faust
```

### Shared nodes in a bargraph's block-rate tail

`display-tail-sharing.py` compiles a bargraph showing a chain of 16
`_ <: sin + cos`, each level using the previous one twice, with the ocpp
and cpp backends in single and double precision. The generated code must
call `sin` 16 times (a node of the block-rate tail with several uses is
computed once), and the bargraph must hold the chain computed on the last
input sample:

```sh
python3 tests/compile-tests/display-tail-sharing.py --faust build/bin/faust
```

### Display contexts

`display-contexts.py` compiles, with the ocpp backend, seventeen programs
whose harvested bargraph displays an expression, and for each a witness
program that outputs the same expression. After each of 30 blocks, the
bargraph must hold the last sample of the witness channel. The cases cover
a negation shared by an output and the display, a node shared with the
branch of `enable`, `control` or `select2` (`-lazyselect`, `-selectn`),
the rewrites `-reassoc`, `-temp 1` and `-mindelay 2`, a block of no sample
(the bargraph keeps its value, 0 at first) and an input read by the display
only under `-ls`, and under `-inpl` and `-ls -inpl` (called in place). Two
programs display a signal of a clock region, an `ondemand` and a circuit of a
selection, that does not run in every block: the bargraph shows the last value
that the region computed. The chain of 16 shared negations must call `sin` 16 times:

```sh
python3 tests/compile-tests/display-contexts.py --faust build/bin/faust
```

### Java backend execution

`java-math.py` generates Java, compiles it with `javac`, and executes it with
`java`, in both single and double precision. It checks hyperbolic functions
and their inverses, NaN/infinity classification, signed zeros, `copysign`,
IEEE remainder versus modulo, both rounding modes, integer powers, boolean
conversions, mixed selections, enable conditions, double casts, UI accessors
and integer/real table initialization.
The numeric comparator must reject an intentionally corrupted output before
its results are accepted. A missing JDK, compilation error or wrong value
fails the test; neither precision is skipped.

```sh
python3 tests/compile-tests/java-math.py --faust build/bin/faust \
  --javac /path/to/jdk/bin/javac --java /path/to/jdk/bin/java
```

The default commands are `javac` and `java` from `PATH`. Use
`--work-dir /tmp/faust-java-math` to keep generated sources and diagnostic
logs. The test provides a minimal Java DSP/UI harness with sample types
matching each precision; it does not depend on an installed Faust runtime.

### Locating the faust binary through PATH

`exe-path.py` calls faust by a bare name, through two symbolic links (as
`/usr/bin/faust -> /etc/alternatives/faust -> /usr/bin/faust-x.y.z`), with a
`which` that writes to stderr and fails first in `PATH` (as the deprecated
which(1) of Debian bookworm warns), and a directory and a non-executable
file named `faust` before the real one. faust must find its own directory
without running `which` and without printing on stderr, through a regular,
an empty (the current directory) and a relative `PATH` entry: `--libdir`
must name the `lib` directory next to the binary.

```sh
python3 tests/compile-tests/exe-path.py --faust build/bin/faust
```

### Root of an -svg drawing

`svg-root-name.py` checks that `-svg` writes the root diagram to
`process.svg`, the file that faustgen~, `faust2firefox`, `faust2svgviewer`,
`faust2feh` and `faust2mathdoc` open, whatever the name of the entry point:
without `-pn`, with `-pn p2`, with `-pn test` where `test` uses `process`,
and with a component whose `process` is redefined. The root must be the only
file without a back link and carry the name of the entry point; every other
file is `<name>-<serial>.svg`, an inner `process` included, with a back link
to a file that links to it; every link names an existing file and every file
is reachable from the root; a second run writes the same bytes. It also
checks the `-ps` file names (`process-1.ps` for the root) and the figures of
`-mdoc`, which include the `process.svg` of each diagram directory. The
checks must first reject corrupted drawings (a missing link target, an inner
diagram as root, no `process.svg`, a changed file).

```sh
python3 tests/compile-tests/svg-root-name.py --faust build/bin/faust
```

### Tables read by the generator of another table

`tables-read-by-generators.py` compiles eight programs whose tables read one
another: a table whose generator reads a table, a chain of three tables, a
table read both by the program and by a generator, a table read by two
generators, a rwtable whose generator reads a table, a rdtable whose generator
reads a rwtable, and one generator for a rwtable and a rdtable. Each runs ten
samples in cpp, ocpp and c, single and double, scalar and `-vec`, and must give
the expected values, with one static array per constant table. `-it` and `-mem`
must refuse the two forms they cannot place. The specification is
LES-TABLES-DU-PROGRAMME in faust-migration.

```sh
python3 tests/compile-tests/tables-read-by-generators.py --faust build/bin/faust
```

### A soundfile sample has no assumed range

`soundfile-sample-range.py` compiles two programs that scale or compare a sample of a
soundfile, in float and double, runs them on a soundfile whose samples are all 1000 and checks
that they output 3. A float or double sound file stores any value, and an architecture may fill
the buffers with any data : the intervals must not fold a computation by the range [-1, 1].

```sh
python3 tests/compile-tests/soundfile-sample-range.py --faust build/bin/faust
```

### An affine sum keeps its exact root

`affine-root.py` compiles six programs on `(h - 20) / 230`, the sum, its square root (also
divided by 232) and its comparisons with 0, in float and double, with the C++ contraction at
its most and without it, and runs them at `h = 20`, the default of the slider. Each must give
its exact value there : 0, never NaN, and the comparisons of the real values. The normal form
writes an affine sum of an exact root around it, `0.004347826 * (-20 + h)`, and decides a
comparison of such a sum with a number on `h`. The specification is LA-RACINE-DES-SOMMES-AFFINES
in faust-migration.

```sh
python3 tests/compile-tests/affine-root.py --faust build/bin/faust
```

### The sine and the cosine of one argument

`inline-math-pairs.py` reads the code of twelve programs in cpp, ocpp and c.
In single precision, a sine, a cosine or a hyperbolic tangent whose argument
has a bounded interval is written without a call of the libm (`faustsin17f`,
`faustcos17f`, `fausttanhf`). The sine and the cosine of the same argument are
the exception: both keep their calls, which the C++ compiler joins in one call
that reduces the argument once for the two values (`sincosf`). The script
counts, in each code, the calls of the inline versions and those of the libm:
a pair at the sample rate, in one output or in two, and at the rate of the
controls, keeps one call of the sine and one of the cosine; a sine alone, a
cosine alone, and a sine and a cosine of two arguments are inline; next to a
pair, the other sines and cosines and the hyperbolic tangent of the argument
of the pair are inline. The generator of a table has a loop of its own: the
sine of one table and the cosine of another, the two in one generator, and a
sine of the program next to the cosine of a table are inline. A node has one
version: the sine of a pair of the program, when a generator computes it too,
keeps its call in the generator. Under `-noim` and in double precision every
call stays; under `-vec`, with the loop variant that writes each loop once
(`-lv 1`), the counts are those of the scalar code. The specification is
LES-FONCTIONS-MATHEMATIQUES-EN-LIGNE in faust-migration.

```sh
python3 tests/compile-tests/inline-math-pairs.py --faust build/bin/faust
```

### One loop of terms for the hosts of a family

`family-term-loop.py` reads the ocpp code of eight programs, each a sum of
terms of one shape that the compiler cuts in partial sums: a family with
several hosts, where each host has a loop over its own members. When the
member calls a function written without a call of the libm (`faustsin17f`,
`faustcos17f`, `fausttanhf`), the terms of every host are stored by one loop
over all the members, which a C++ compiler vectorizes across more members
than a host has, and each host is summed from its terms, in the lanes and the
order of its own loop. The script checks, in single precision, for 64 sines,
64 cosines, 64 hyperbolic tangents, 10 sines and 48 sines: one array of terms
of the size of the family; the loop over all the members written twice with
the same body, in plain loops of whole vectors (the multiples of 16 members,
then 8, then 4, then the members that remain) for clang and for a compiler
told that no floating-point exception is observed (`__NO_TRAPPING_MATH__`,
which gcc defines under `-fno-trapping-math`), and in groups of four for the
other compilers; one sum per host, the hosts reading every term once, in
order. Under `-noim` and in
double precision, and for a member without a call, with a call that has no
inline version (`exp`) or with the sine and the cosine of one argument, each
host keeps its own loop. The specifications are
LES-FONCTIONS-MATHEMATIQUES-EN-LIGNE and LES-FAMILLES-DE-LA-FORME-DE-CALCUL
in faust-migration.

```sh
python3 tests/compile-tests/family-term-loop.py --faust build/bin/faust
```

### The loop of every planned family is written

A family is planned on the shapes of its members, and its private nodes then
leave the scalar code. `family-writable.py` compiles, in ocpp, single and
double precision, sums of four or eight members of two kinds. The first is a
section of a near-field compensation filter, y = x - c1·A - c2·B, with A and B
integrators of the past of y and of A. The normal form writes it as one
recursive group whose last definition reads the two others at the current
sample, and the loop writes those two first. The sum must be computed in the
loop of its family, and its outputs, over 4096 samples with every slider set
and a noise at the inputs, must be those of `-nofam` within 1e-5 of the peak
in single precision and 1e-12 in double. The second kind feeds its members
with a sum of the inputs, a noise or a filter: the writing refuses these
families (an input read where the loop expects a slot, the history of a node
that is not a state), so they are tried when the families are planned and
dismantled before the schedule. These programs must compile.

```sh
python3 tests/compile-tests/family-writable.py --faust build/bin/faust
```

### Smoothers of a control written by their error

`smoother-error-form.py` compiles `si.smoo` of a slider, alone and feeding a
comparison (a node that reaches a decision), and `si.smooth(ba.tau2pole(0.1))`
of the same slider, in cpp (scalar and `-vec`) and ocpp (scalar ; its `-vec` goes
through `-ls`, which keeps the weighted sum), single and double. The
slider goes from 0 to 4000, 4001 and 1000, each value held 4 s at 48 kHz. In
single precision, compute() must add the jump of the target to the error
before its loop, and the output must equal the target exactly over the last
second of each value, never below 0 ; in double precision, the code is the
weighted sum and the output within 1e-8 of the target. The weighted sum in
single precision stops 0.06 short of 4000 (`irmErrorForm.hh`).

```sh
python3 tests/compile-tests/smoother-error-form.py --faust build/bin/faust
```

### The options named by compile_options

Some options apply only in some backends, or only under other options:
`-mc`, `-im`, `-st` and `-gt` in C, C++ and ocpp, the families and the
experimental options (`-lazyselect`, `-selectn`, `-iirt`, `-ls`, `-stage`,
`-temp`, `-reassoc`, `-rp`, `-gatequiv`, `-mindelay`) in ocpp only. The
matrix `kScopedOptions` (`compiler/global.cpp`) gives, for each one, the
backends that apply it and what each generator needs besides (the scalar
loop, a floating-point precision, no `-ls`...). The generators ask it,
through `global::optionApplies`, before applying the option, and
`compile_options` names the option only then: it lists the options that
shape the code, not those asked and ignored by the backend.

`scoped-options.py` first reads the sources of the compiler: no flag of a
scoped option may be read there but through `optionApplies` (two reads that
decide nothing are listed in the script), and a read planted on purpose must
be seen. It then turns each of these options on and off, for every
backend the compiler embeds, in several contexts (`-double`, `-quad`,
`-vec`, `-os`, `-sch`, `-omp`, `-sts`, `-fm def`, `-ec`, `-it`, `-fp`, `-mem`,
`-ls`, `-lazyselect`),
on programs whose code the option changes where it applies (among them,
programs on which ocpp's `-ls` falls back to the classic emission, where
`-gt` and `-selectn` still apply). Apart from the
lines that spell the options, the code must change exactly when
`compile_options` names the option, never name it with the option off, spell
the same options in the header comment, the metadata, the JSON and the name
of an LLVM module, name `-fam-split` with `-fam`, and each option must apply
where it is expected to (in C++ and ocpp by default, in quad...). `-reassoc`
has no known witness: it is reported when named, not refused. Before the
verdict, the comparison must see an altered code as different and a
`compile_options` without `-st` as not naming it. The `llvm` backend is
read through `llvm-dis` (`--llvm-dis`), skipped without it.

```sh
python3 tests/compile-tests/scoped-options.py --faust build/bin/faust
```

### The bargraphs of the same name

`bargraph-groups.py` checks that several bargraphs of the same name in the same
group, those of the channels of `par(i, n, meter)`, are put in a group of that
name, where their names are 1, 2, 3... in the order of the inputs their signals
depend on : the interface read in the JSON, an index per bargraph in the JSON of
the wasm backend, and the order, by running C++ programs whose channels are
mixed, crossed or multiplied, the meter being beside the signal, across it, or
in a loop.

```sh
python3 tests/compile-tests/bargraph-groups.py --faust build/bin/faust
```

### Labels named after a math primitive

`primitive-labels.py` is the regression test of issue #323: a string named
after an extended primitive (`exp`, `cos`, `pow`...) shares the primitive's
symbol, and `nentry("exp", ...)` crashed the compiler. It compiles, for each of
the 22 primitives, its name as the label of a slider, a nentry, a button and a
bargraph, and also as a group, a soundfile, a declared value and the include of
an ffunction, under eight option sets (C++, C, ocpp, -vec, -double, -os, -svg,
-json). Each compilation must succeed and the C++ must carry every label.

```sh
python3 tests/compile-tests/primitive-labels.py --faust build/bin/faust
```

### The front end of the clock regions

`clock-regions.py` checks the front end of `ondemand(P)`, `upsampling(P)` and
`downsampling(P)`: a region has one input more than `P`, the rate of its clock;
the three words are reserved; a region is printed by its keyword in the error
messages and by `-e`, and drawn by `-svg` as a labelled frame. A region is
propagated, and refused by the default backend, `-lang cpp`, which does not
compile a region. The first input of an `upsampling` or of a `downsampling` is
its factor, a constant integer: a signal there is refused by the propagation.

It checks `interleaved(n, m, C)` in the same way: `n` inputs and `m` outputs for
a body of `k*n` inputs and `k*m` outputs, a body of other arities refused,
`interleaved(n, m, C)` being `C` itself when `k` is 1, and the reserved word. A
interleaved circuit is propagated, and refused as an `ondemand` is by the default
backend.

```sh
python3 tests/compile-tests/clock-regions.py --faust build/bin/faust
```

### The code of a clock region

`clock-code.py` compiles small programs with an `ondemand` by `-lang ocpp`,
runs them, and compares their samples with a model of each program, the loop
that the calculus describes. The region of an `ondemand` is the body of an `if`
guarded by its clock; its exit is a variable that keeps the last value
computed; its delay lines, and the count of instants that indexes those that are
rings, advance with the clock. The programs are the cases that the corpus of
`tests/impulse-tests` (`Make.od`), wrapped in one region, does not reach: a
region in a region, a path that leaves a region and comes back in the same
instant (two zones for one clock, a filter of the parent between them), an exit
delayed outside, a signal of the outside delayed inside (the line belongs to the
clock that reads the past), a long delay, a recursion through the boundary, the
same circuit under two clocks, a button as a demand. Four programs put a
recursion outside a region and another inside it, that read each other, through
an `upsampling` (the inner one linear, then not), an `ondemand` and a
`downsampling`: the normal form keeps them in two groups, one per clock, since
`normalizeRecGroups` does not join two recursions through the exit of a region.
The samples are computed by
blocks of several sizes, the state being kept from a call to the next. Needs a
C++ compiler (`--cxx`, `g++` by default).

Six programs check `interleaved(n, m, C)`: `C` receives, once per frame of `k`
instants, the `k` samples of each input, and its `k` results per output are
unrolled over the `k` instants that follow, a latency of `k - 1`. Its two
operations are `Unbraid`, the sample `j` of the frame of an input (the input
delayed by `k-1-j` instants and seen from the clock of the frames), and
`Braid`, the exit of the result `(t + 1) mod k` at the instant `t`. In the code
each one has a buffer of the frame, an array of the object: a sample of an
input is written at each instant, the frame is processed once per frame, and a
result is read at each instant. The programs are frames given back
as they are, frames reversed, two inputs, a state in the body (it runs once per
frame), frames in an `ondemand`, and an `ondemand` in the body of a frame.

Eight programs check `upsampling(C)(N)` and `downsampling(C)(N)`. The region of
an `upsampling` is the body of a loop over the `N` instants of `C` in a sample:
its delay lines advance at the end of each iteration, its exit keeps the value of
the last one, and an input is held. The region of a `downsampling` runs one
sample out of `N`. The programs are a state in an upsampling, a signal of the
outside delayed in it, a downsampling, the sampling rate that each one sees
(`N` times the rate of the run, and the rate divided by `N`), an `ondemand` in an
upsampling and the reverse, a downsampling in an upsampling, and two loops for
two upsamplings of the same factor with a filter of the parent between them.
The clock of a region is the clock of its occurrence: two regions of the same
cadence have the same instants and two clocks, and each one computes its own
signals, the same expression written in both included. Two programs check
it: a ramp written in both regions, and the past of that ramp read in the second
one; their values are those of the semantics, that one ramp would give. Two
more check the sampling rate seen by the generator of a table, the rate of the
region where the table is written: a lowpass in an upsampling whose coefficient
is read in a table has the samples of its model at the rate of the region, and
the same samples as when its coefficient is computed.

```sh
python3 tests/compile-tests/clock-code.py --faust build/bin/faust
```

### The place of the operations without memory

`clock-placement.py` checks in the code of `-lang ocpp` where the operations
without memory at the inputs and at the outputs of a region are computed: in an
`ondemand` or a `downsampling`, which run less often than their outside, and
outside of an `upsampling`, which runs more often. Their value does not depend
on the place; the test reads the block of each call of a function of the math
library, and has the cases where the operation must stay where it is (it is
read elsewhere, its past is read, it is not 0 at 0, a control may change
between two instants).

```sh
python3 tests/compile-tests/clock-placement.py --faust build/bin/faust
```

### The selection of a circuit

`circuit-selection.py` checks `oneof(P, Q, C)`. `C` is the parallel composition
of `n` circuits of `P` inputs and `Q` outputs, written in any way; the result
has `1+P` inputs and `Q` outputs, and its first input, an integer saturated in
`[0, n-1]`, chooses at each sample the only circuit that is executed. Each
program is compiled twice by `-lang ocpp`, with `oneof` and with its definition
by `ondemand`, one region per circuit; both run, in single and in double
precision, and their samples are the same, digit for digit. The programs are
selectors of every kind (a control, a signal, a constant, a real, out of
bounds), circuits with and without inputs, two alike, constants, a selection in
a selection, a region in a circuit and the reverse, a recursion around the
selection, delays inside and outside, circuits written by an iteration, by a
route, by one recursion.

The test also reads the code: a selection is one `switch` whose last case is the
default, or an `if` and its `else`, inside the loop for a signal, and around it,
with one loop for each circuit, for a control; the states of a circuit advance
in its case;
an operation without memory is computed in the cases that read it, or before the
`switch` when they all do; a circuit that is never chosen is not compiled. It
checks the refusals (the arities of `C`, a circuit that reads the input of
another one, the backends that do not compile a region), the printing, the
drawing and the reserved word.

```sh
python3 tests/compile-tests/circuit-selection.py --faust build/bin/faust
```

### The propagation of ondemand

`clock-propagation.py` checks what the propagation builds for `ondemand`: the
current clock given to every circuit that counts time (a delay, a recursion,
the taps of a FIR), the exit `Up` that brings each output back, a region in a
region, a recursion through the boundary of a region, the constant cadence 1
that makes no region (`ondemand(C)(1)` is compiled as `C`, the same code), and
the content of a table computed outside the region. It reads the normal form
(`-norm`), where an operation written on another clock than the clock of the
samples `S` shows its clock, and compares it with the trees of the reference
interpreter of the clock calculus. The clock of a region shows its occurrence,
`S.(h)#1`: the application of the region to its inputs, numbered in the order of
the propagation. Two regions of one cadence have two clocks; one region applied
twice to the same inputs is one computation. The scalar code of `-lang ocpp` compiles a
region, by its scalar emission under `-vec` (the loop-split emitter does not
know the regions yet); the other backends and the OpenMP mode refuse it with a
message that names the regions. `clock-code.py` runs every program twice, in the
scalar mode and under `-vec`.

The compiler checks the clock rules twice, after the propagation and after the
normal form. A program cannot violate them, since the propagation builds the
clocks: the test asks the compiler for two deliberate faults, with the
environment variable `FAUST_OPT`, and checks that each one is refused by the
rule it breaks. `FAUST_OPT=FAUST_CLOCK_FAULT_EXIT` removes the exits (a signal
leaves its region without `Up`), `FAUST_OPT=FAUST_CLOCK_FAULT_CLOCK` puts each
exit on another clock than the clock of its signal.

A cadence that the normal form simplifies to the constant 1 makes no region, as
the cadence 1 written in the program: the exit `Up` disappears with its clock
(`ondemand(_')(_ <: ==)` is `_'`). And the demand of an `ondemand` must be proved
to be in [0, 1]: the proof is read on the type that the demand has in the normal
form, an interval that holds for all time. The rule of the region converts the
demand to an integer, so that a real demand is written as it is: a button, a
slider from 0 to 1, a comparison, a clamped signal, the constant 0, and the
toggle `(1-_)~_`, an integer IIR whose definition holds at every sample, are
accepted (0.5 is converted to 0, 1.0 to the cadence 1, which makes no region); an
audio input, an integer that is not bounded, the constant 2, and a slider from 0
to 2 are refused: the compilation fails, a cadence is not corrected.
`-norm` prints the normal form before that check, with the type of each signal.

With `FAUST_OPT=FAUST_CLOCK_STAGES` the rules are checked after each pass of the
normal form, and a failure names the pass. The test compiles that way four
regions whose cadence is a recursion, each one built for a transformation that
used to leave a clock as it found it (an operation on numbers folded where it
is propagated, a recursion revealed as an IIR or as a recursive mix, a member
of a recursive group dissolved into a delay of another one): a recursion is
renamed by each rewriting, so that a clock left as it was is no longer the
clock of its region. A last program, forty recursions in a row in a region,
checks that the rules judge each signal once (their first writing took a time
that doubled with each recursion).

```sh
python3 tests/compile-tests/clock-propagation.py --faust build/bin/faust
```

### The cut of the time into blocks

`block-partition.py` checks that the samples do not depend on the lengths of the blocks the
host gives to `compute`. The controls are read once per block : they change at the same frames
in every cut, and between two changes the blocks have 64 frames, 1, 127, all of them, or a
random number. Each program (the impulse suite, the examples of the clock regions, of
`spectral` and of `convolve`, random programs that nest them) is compared with itself, bit
for bit, in `cpp` and `ocpp`, single and double precision. The only programs left out read the
length of the block. `--plant` clears the state at each block, to see the script fail ;
`--random N`, `--dsp` and `--options` choose other programs and options.

```sh
python3 tests/compile-tests/block-partition.py --faust build/bin/faust
```

### Limits of the slow recursions

`float-limits.py` checks the bounds of slowly contracting recursions, for all time : a
smoother held by a max, a min or a flush to zero (`-ftz 1`) has bounds that do not move, in
single precision as in double, and the counter modulo a period read from it stays below the
largest period ; a counter of samples still moves. The metronome of smoothed tempo compiles
under `-ftz 1` and counts.

```sh
python3 tests/compile-tests/float-limits.py --faust build/bin/faust
```

### Empty letrec

`empty-letrec.py` is the regression test of issue #416: `e letrec { }` is `e`,
as `e with { }` is, with or without a `where` part (its definitions are only
visible inside the recursive bodies). The compiler used to crash on such a
program; a symbol the letrec does not define is an `undefined symbol` error.

```sh
python3 tests/compile-tests/empty-letrec.py --faust build/bin/faust
```

### Parallel modes of ocpp

`ocpp-parallel-modes.py` checks that `-lang ocpp` refuses `-omp` and `-sch`
with a message, and keeps `-vec` (routed to `-ls`); the `cpp` backend keeps
both modes. The OpenMP emission of ocpp declared the block buffers inside an
`omp single` block and used them after it: its C++ did not compile.

```sh
python3 tests/compile-tests/ocpp-parallel-modes.py --faust build/bin/faust
```

### Foreign functions of the LLVM backend

`llvm-foreign-functions.py` compiles, with `-lang llvm` in single and double
precision, programs that declare foreign functions. libfaust links them by name
among the symbols of the host process, and used to accept any function declared
with the header `<math.h>`, `<cmath>` or `<stdlib.h>`, which the program writes
itself: `ffunction(int _exit(int), <stdlib.h>, "")(42)` made the host exit. The
check is now on the name: `_exit`, `exit`, `abort`, `kill`, an unregistered
function and the functions with a pointer parameter (`frexp`, `modf`) must be
refused, whatever their header; the listed C library functions (`cbrt`, `hypot`,
`ldexp`, `j0`, `arc4random`, `random`), an internal math function and the library
functions built on foreign functions (`ma.cbrt`, `ma.erf`, `ma.hypot`,
`no.rnoise`) must be accepted, whatever their header. A foreign constant or
variable is never linked to the host (a global of the module, read as 0): it
must be refused, but the sample rate (`fSamplingFreq`, `ma.SR`) and the block
size (`count`, `ma.BS`). The C++ backend must keep accepting any foreign
function, constant and variable. With a faust built without the LLVM backend
(the default build), only these C++ cases run, and the script says so.

```sh
python3 tests/compile-tests/llvm-foreign-functions.py --faust build/bin/faust
```

### Random programs of nested clock regions

`backend-regions.py` runs the random programs of `random-regions.py`, and the files
given with `--files`, by the backends of the FIR, and compares their outputs with those
of `-lang ocpp` : `cpp`, `c` and `wasm` (by Node.js) by default, `interp` and `llvm`
with the static library given by `--libfaust`. `--single`, `--options` (more options of
the compiler) and `--first`, `--count` (the seeds) choose the run.

```bash
python3 tests/compile-tests/backend-regions.py --faust build/bin/faust --count 100
python3 tests/compile-tests/backend-regions.py --faust build/bin/faust --langs interp,llvm \
    --libfaust build/lib/libfaustwithllvm.a --libs "-lz -lcurses"
```

`random-regions.py` nests `ondemand`, `upsampling`, `downsampling`,
`interleaved`, `oneof` and `spectral` at random. Each program is written with
the primitives, and with definitions of the three last ones by `ondemand` and
delays : both must give the same values, but for the rounding. The code of
`-vec` and `-cut` and the values shown by `-sst` are compared too, and one
program out of five runs under the sanitizers. The default is 40 programs ;
`--count`, `--first` and `--single` run others. It found the samples that
`spectral(N, R, d, P)` added too early for some odd latencies d. Three written
programs run with the first ones : the loop on the bins of a spectral kept the
past of an expression that reads another past, and shifted the second before it
computed the first.

```sh
python3 tests/compile-tests/random-regions.py --faust build/bin/faust --count 200 --first 1000
```

### The diagrams of the clock regions

`region-diagrams.py` draws thirteen programs with `-svg`, `-ps` and `-sst 4`
and reads the svg files : the title and the labels of `ondemand`,
`upsampling` (`× rate`), `downsampling` (`÷ rate`), `interleaved` and
`oneof` ; the numbered cells of the frames up to 16 samples, the
multiplexers, the bundles and the file of the circuit beyond ; the
multiplexers of `oneof`, whose size does not depend on its circuits ; the
output wire, that goes beyond the frame. One program folds a diagram inside
a region, which used to crash `-sst`.

```sh
python3 tests/compile-tests/region-diagrams.py --faust build/bin/faust
```

### The diagrams of spectral and convolve

`spectral-diagrams.py` draws three programs with `spectral` and one with
`convolve`, with `-ps`, `-sst 4` and `-svg`, and reads the svg files : an FFT
per input, an IFFT per output, the bundles of N + 2 wires, the bundle of the R
overlapping frames (none when R = 1), the link to the file of the circuit ;
the block of `convolve`, without the metadata of its label.

```sh
python3 tests/compile-tests/spectral-diagrams.py --faust build/bin/faust
```

### The values of the steppable diagrams

`step-regions.py` draws programs with `-sst 60` and compares the values of the
diagrams with those of the compiled programs : the outputs, for plain
recursions and for every clock region, alone, nested, in a recursion, with a
waveform, a prefix, a table ; the wires inside a region, whose values are the
last ones computed there ; the number of runs of each region at each sample ;
the file of the circuit of a spectral processing. The step mode used to show
1, 1, 1... for `+(1) ~ _`, and wrong values after a region.

```sh
python3 tests/compile-tests/step-regions.py --faust build/bin/faust
```

### The diagram of a program that calls an inner process

`svg-inner-process.py` draws, with `-svg -f 1`, a program that calls the
`process` of an environment (`synth.process : *(0.5)`), and one that chains
the `process` of two environments. `process.svg` must be the diagram of the
program (the `0.5` included), with one link per inner process to its own
file `process-<serial>.svg`, which links back to `process.svg` : an inner
`process` used to be written to `process.svg` too, over the program's
diagram.

```sh
python3 tests/compile-tests/svg-inner-process.py --faust build/bin/faust
```

### Root of an -svg drawing

`svg-root-name.py` checks that `-svg` writes the root diagram to
`process.svg`, the file that faustgen~, `faust2firefox`, `faust2svgviewer`,
`faust2feh` and `faust2mathdoc` open, whatever the name of the entry point:
without `-pn`, with `-pn p2`, with `-pn test` where `test` uses `process`,
and with a component whose `process` is redefined. The root must be the only
file without a back link and carry the name of the entry point; every other
file is `<name>-<serial>.svg`, an inner `process` included, with a back link
to a file that links to it; every link names an existing file and every file
is reachable from the root; a second run writes the same bytes. It also
checks the `-ps` file names (`process-1.ps` for the root) and the figures of
`-mdoc`, which include the `process.svg` of each diagram directory. The
checks must first reject corrupted drawings (a missing link target, an inner
diagram as root, no `process.svg`, a changed file).

```sh
python3 tests/compile-tests/svg-root-name.py --faust build/bin/faust
```
