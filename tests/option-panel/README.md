# The option panel

Every option of the compiler, on a panel of programs. The default compilation is tested by the
impulse suite. This panel tests the other compilations: one variant per line of
[variants.tsv](variants.tsv), compared with the default compilation of the same backend and
precision.

## What it checks

**The inventory** (always). Every option of `faust -h` and of the parser of
`compiler/global.cpp` must be covered by a variant or listed in [excluded.tsv](excluded.tsv) with
its reason. A new option without a line fails the panel.

**The crash stage** (`--stage crash`, the default). The compiler runs alone on every program, for
every variant, backend (`cpp`, `ocpp`) and precision (`double`, `single`). Each compilation gets
one of these classes:

- `OK`;
- `REFUSED`: an error message;
- `ASSERT`;
- `MEMORY`: beyond `--memory` GB of address space;
- `SIGNAL`;
- `TIMEOUT`: `--timeout` seconds, or the compiler's own `-t` limit.

A defect is an `ASSERT`, `MEMORY`, `SIGNAL` or `TIMEOUT` that the default compilation does not
have, or a refusal of a program that the default compilation accepts. A refusal by a backend
outside the variant's scope (third column of variants.tsv) is the expected answer and is counted
apart.

**The values stage** (`--stage values`). For the variants marked `=`, `~` or `≠`, the program is
compiled with the impulse driver and run for `--samples` samples: 60000 by default, as in the
impulse suite, in four passes, the second on random inputs and the last two polyphonic. The driver
prints in `%a` and does not normalize. The C++ compiler runs at `--cxx-opt` (`-O1` by default) with
`-ffp-contract=off`; `-O0` compiles faster, and the default and the variants are compiled alike.
When a variant produces the default code, it passes without running; the lines that spell the
options are ignored in that comparison. Otherwise the response is judged as follows:

- `=`: it must equal the default response to the bit;
- `~`: at the first sample where the two responses differ, they must agree within 8 units in the
  last place of the peak of the response: a value near zero is judged against the peak, not
  against itself. What follows a legal first divergence is not judged, since a recursion
  amplifies it;
- `≠`: the first divergence and the largest difference are recorded.

A `~` divergence beyond 8 units is `SUSPECT`, unless [examined.tsv](examined.tsv) explains it for
its variant, program and precision. It is then `EXAMINED`, up to the ceiling of that line, and
`SUSPECT` again beyond it. The output can show a divergence late, when a delayed path reaches it:
the internal state differed earlier without being visible. The list keeps the 8-unit threshold
for every other program.

An exception of the harness itself is the verdict `HARNESS-ERROR` of its case, with its type, its
message and its line: it neither stops the stage nor hides the other cases.

## The programs

The panel compiles three sets of programs:

- the impulse suite (`tests/impulse-tests/dsp`);
- the examples, taken by `git ls-files`;
- 140 synthetic programs: sums of 4 or 8 members of one form, fed by one source, the shapes that
  the sum families of ocpp plan.

`--corpus <file>` replaces the first two sets, `--no-synthetic` removes the third, and
`--only <regex>` restricts the run to the programs whose path matches.

## Telling the new from the old

With `--ref <faust>`, a trusted compiler (master-dev) compiles every defect and every refusal
again. A case is:

- `old` when the reference does not accept it either;
- `new` when the reference accepts it;
- `unknown option` when the reference does not know the option.

Only the new defects fail the panel. `<out>/crash-ref.tsv` lists the verdicts.

## Running it

```sh
python3 tests/option-panel/panel.py --faust build/bin/faust \
    --ref <master-dev>/build/bin/faust --lib <libraries> --jobs 16 --out panel-out
python3 tests/option-panel/panel.py --stage values --faust build/bin/faust \
    --lib <libraries> --jobs 16 --out panel-out
```

The full crash stage is about 295 000 compilations: 523 programs, 141 compilations each, 4 legs.
It takes about 3 h 30 on 16 cores. `--variants <regex>` and `--only <regex>` run a part.

The compiler's error channel goes to a file, of which only the head and the tail are read. Its
standard output is discarded. Its address space is bounded (`--memory`, 8 GB by default; some
passes reserve a 2 GB stack). This keeps one compilation from taking the machine: `-d`, `-norm`
and `-tg` print a great deal on a large program.

## Results

- `<out>/crash.tsv`: one line per compilation;
- `<out>/crash-ref.tsv`: the verdicts of the reference;
- `<out>/values.tsv`: one line per judged response;
- `<out>/values-partial.tsv`: the same lines, written as the programs complete, so that a stage
  that is stopped keeps what it judged;
- a summary on the standard output.

The exit status is 0 when the panel finds no defect, or no new defect with `--ref`. It is 1 when
it finds one, and 2 when it could not judge: no program, a default compilation that fails
everywhere, or a harness error.
