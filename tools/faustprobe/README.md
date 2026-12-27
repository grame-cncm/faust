# faustprobe

`faustprobe` compiles a Faust program with the LLVM JIT, sets its controls from
the command line, renders it offline, and prints numbers. It answers what
reading a program does not: does it compile, what does it output, is it finite,
how does it move with this control.

It is the C++ port of the `faustprobe` of faust-rs (`crates/cranelift-ffi`), with the same flags, the same output and the same exit
statuses, except for the differences listed below.

## Building

It needs a libfaust that holds the LLVM backend, `libfaustwithllvm.a`, and its
headers; `faust -libdir` and `faust -includedir` say where they are.

```sh
make            # FAUST=path/to/faust to use another installation
make test
make install    # PREFIX=/usr/local and DESTDIR= as elsewhere
```

At the root of the repository, `make benchmark` builds it with the rest of the
benchmark tools, against the library of the build tree, and `make devinstall`
installs it.

`make test` runs `tests/unit` (the text of numbers, JSON, audio files, the
analyses, the EBU loudness test signals, the roughness and the sharpness against
published values, the pitch of tones of known pitch) and `tests/run.sh` (the command line, on small programs in
`tests/dsp` whose outputs are known). Neither needs the Faust standard libraries.

## Using it

```sh
# does it compile, and is it finite?
faustprobe --double -n 1 --in zero --quiet file.dsp

# what controls does it have? (a JSON document with --format json)
faustprobe --list-params file.dsp
faustprobe --list-params --format json file.dsp

# render, with statistics only
faustprobe --double --in sine:440 -n 8192 --skip 2048 --quiet --set cutoff=500 file.dsp

# a sweep, one number per point
faustprobe --double --in sine:440 -n 8192 --skip 2048 --sweep cutoff=200,440,2000 --reduce rms file.dsp

# an expression evaluated in the scope of a file, a library included
faustprobe --double -n 6 --eval 'fi.lowpass(2, 1000)' /usr/local/share/faust/stdfaust.lib

# the frequency response of a filter, refused if it is not linear
faustprobe --double --eval 'fi.lowpass(4, 1000)' --freqresp 16 /usr/local/share/faust/stdfaust.lib

# did this change a sample?
faustprobe --double -n 8192 --quiet --compare new.dsp old.dsp
faustprobe --double -n 8192 --quiet --check all file.dsp

# do two programs agree at 24 random settings, and when they change while sounding?
faustprobe --double --in white:1 -n 8192 --random 24:1 --change-at 4096 --tolerance-db -60 --compare new.dsp old.dsp

# a polyphonic instrument
faustprobe --double --nvoices 8 --note 60:100@0..22050 -n 44100 --quiet file.dsp

# BS.1770 / EBU R 128 loudness, loudness range and true peak of a stereo render
faustprobe --double --in sine:1000 -n 441000 --quiet --describe lufs,lufs-short,lra,true-peak file.dsp

# how rough (asper) and how sharp (acum) does it sound, played at 74 dB SPL for -20 dBFS?
faustprobe --double --sr 48000 -n 48000 --quiet --describe roughness,sharpness --describe-spl 94 file.dsp

# does it play the pitch it is asked, and when not? every 50 ms of the note
faustprobe --double --sr 48000 -n 48000 --in zero --quiet --describe pitch,clarity --describe-pitch key --describe-every 0.05 tests/dsp/tone.dsp

# where is the sound, how long does each band ring, is there a click and when?
faustprobe --double --sr 48000 -n 96000 --quiet --describe bands,t60,t60:1000,click,click-at file.dsp

# breath or aliasing beside the partials, and the vibrato
faustprobe --double --sr 48000 -n 96000 --in zero --quiet --describe noise,noise-band:4000,vibrato,vibrato-rate --describe-pitch key tests/dsp/tone.dsp

# fit controls by descent: a program whose outputs are a loss and its gradients
faustprobe --double --in white:1 --block 256 --train g1,g2 --fd-check=both tests/dsp/gain_fit.dsp

# where does a sweep turn non-finite? every point rendered, the broken ones said
faustprobe --double --in dc -n 4096 --sweep g=0,1,0.25 --reduce peak --non-finite report file.dsp

# what does it cost? the fastest of 5 passes, and their spread
faustprobe --double --quiet --time --repeat 5 -n 44100 file.dsp

# does init() at a new rate give what a fresh instance gives? (a host that changes rate)
faustprobe --quiet -n 44100 --sr 48000 --check reinit=44100,192000 file.dsp

# within -60 dB of a saved render, the gap printed in decibels
faustprobe --double --quiet -n 44100 --ref old.f64 --tolerance-db -60 file.dsp

# a long render measured second by second: level, drift, subnormals, first NaN
faustprobe --quiet -n 441000 --segment 1 --non-finite report file.dsp

# which tool, which build, which libfaust?
faustprobe -v --format json

# give up on a program that takes more than a minute to compile
faustprobe --timeout 60 -n 1 --quiet file.dsp

# many runs of one program: compiled by the first, read back by the others
faustprobe --cache /tmp/probe --quiet --set cutoff=500 file.dsp

# block diagrams, into a directory of their own
faustprobe --svg figures --fold 3 file.dsp
```

`faustprobe --help` lists every flag. What the tool says is meant to be read:

- **The exit status is the verdict**: 0, 1 on any failure (a compile error, an
  unknown control, a value outside its range, non-finite samples, a comparison
  that fails), 2 on a command line that was not understood.
- **The default output is one row per frame**: `--quiet` keeps the statistics.
- **Numbers are the shortest text that parses back to the same float**, at the
  width the program was compiled in. `--precision 9` gives fixed decimals.
- **Measure in `-double`.**
- **A value outside its control's range is an error**; `--clamp` accepts it and
  says so.
- A `# note:` line is a fact the statistics do not show: read it.
- **Blocks are a host's.** The render calls `compute` on a grid of `--block`
  frames: an `--at` write, a note or a chord cuts the block it falls in into
  slices, so it lands on its exact frame, and the block is handed over whole
  (bargraphs read at its end, `--time` timing it); the last block has the
  frames left. faust-rs's tool and the TypeScript one (through faustwasm's
  offline renderers) render the same way.
- **Every JSON document says which tool wrote it**: `provenance` has
  `implementation` (`"c++"`), `version` (the Faust version of the root
  `Makefile`), `commit` (the checkout's) and `modified` (whether
  `tools/faustprobe` differed from it), both read at build time and `null`
  outside a checkout, `engine` (`"llvm"`) and `libfaust`
  (`getCLibFaustVersion()`). `-v --format json` prints it alone.
- **Polyphony is `poly-dsp.h`'s**: one allocation clock for the instrument
  (the oldest voice is stolen), a stolen voice crossfading over the next
  block (faded out, then in, each half on its half of the inputs), a
  releasing voice freed at the end of a block on the loudest of its slices,
  `--voice-stop-level` in ]0, 0.01].

## A compilation that does not end

A recursion that ends only after an exponential number of calls is compiled for
ever. `--timeout SECONDS` (or `-timeout`) limits the compilation; beyond it the
command fails as on any program that does not compile, with exit status 1 and
nothing on stdout:

```
$ faustprobe -n 1 --timeout 1 tests/dsp/endless.dsp
error [FRS-COMP-0008] compilation timeout (1s limit exceeded)
  = note: program: `tests/dsp/endless.dsp`
  = help: raise `--timeout`, or set it to 0 to disable it; a recursion whose argument never becomes a constant can also run until the limit
```

- Only compilations are limited, never a render.
- Each program has the whole limit: FILE, the OTHER of `--compare`, an effect, the
  second compilation of `--check width` and `--check determinism`, the small program
  that counts the outputs of several `--eval`. The note names the one that exceeded
  it (`faustprobe-effect` for the `effect` of the file itself).
- Every phase is covered, from the parser to the JIT; with `--svg`, the evaluation
  and the drawing, and a DIR the command made is removed.
- The default is no limit: a large program can take minutes to compile.

The text and its code are those of faust-rs, so that a script reads one message
whichever tool runs. The limit is the tool's own (`limit.cpp`), a thread that ends the
process: libfaust has one (`-t`, 120 s), but applies it with an alarm that is an empty
function in the library, so it limits nothing here.

## Many runs of one program: `--cache`

Compiling is most of the time of a short render: 1.3 s of the 1.4 s of a DX7 voice. A
script that runs the tool many times on one program gives it a directory:

```
$ time faustprobe --cache /tmp/probe --quiet -n 48000 dx7.dsp      # 1.4 s, compiles
$ time faustprobe --cache /tmp/probe --quiet -n 48000 dx7.dsp      # 0.03 s
```

`--cache DIR` keeps the machine code of every program compiled (FILE, the OTHER of
`--compare`, the effect, the other width of `--check width`...) and reads it back in the
runs that would compile it again the same way. What is printed is the same, to the last bit.

- A program is compiled again when something it is made of has changed: its text, a library
  it imports, a new library that would now be found first, the import directories, the
  compiler options, a `FAUST*` variable of the environment, the processor, this executable.
- Several runs may share DIR at the same time. A damaged entry is compiled again.
- DIR is created if needed and never cleaned (20 to 200 kB for most programs): remove it
  when you are done. What it holds is run: keep it yours.
- `--time` and `--svg` need a compilation, and refuse it. The second compilation of
  `--check determinism` is always a real one. A compile error is not kept, nor a program
  that links an LLVM module (`ffunction(..., "code.ll")`), whose changes would go unseen.

It is the cache of `faustgen~` (`embedded/faustgen/src/faustgen_cache.h`), in a directory
of your choice.

## Differences from the faust-rs tool

| What | Here | Why |
|---|---|---|
| Compiler | the C++ compiler, LLVM JIT | `--opt-level` is LLVM's, -1 by default |
| `rad`, `ondemand`, `upsampling`... | what this compiler's language has | `--train` works on any program that outputs a loss and its gradients |
| Compile errors | libfaust's text | no codes, no fixes, no columns: `<eval k>:1 : ERROR : ...` |
| `--error-format json` | refused, with `--timeout` too | libfaust has no diagnostics report |
| `--color` | absent | libfaust's text has no colors |
| `--cache DIR` | here and in the TypeScript port only | the Cranelift JIT cannot give its code back |
| `-bra-tape`, `-table-init` | not options | they are faust-rs's |
| `-ftz N` | accepted | |
| `--list-params` | the kind column is aligned; in double precision the bounds are exact | |
| `--svg` | the compiler's drawing, moved into DIR and renamed | a file is named after its definition; the title of a sub-diagram is its definition's name |
| Usage errors | same exit status, not the same wording | no argument-parsing library |
| `--check determinism` | the program key is `getSHAKey()` | |
| `provenance` | `implementation` `"c++"`, `engine` `"llvm"`, `libfaust` the linked library's version | faust-rs is its own compiler: `libfaust` is `null` there |

The soundfile a program reads is the in-memory fixture of the impulse tests, as
in faust-rs: the tool does not load audio files for `soundfile`.

### Fast math is off

By default libfaust marks the floating-point operations of its LLVM IR with
fast-math flags, which let LLVM change a result in its last digits. The tool sets
`FAUST_OPT=FAUST_LLVM_NO_FM`, whatever the libfaust it is linked with: what it owes
is the samples of the program, and every `--opt-level` gives the reference of all
99 programs of the impulse-test corpus. What a libfaust host with default settings
gets is what an empty value shows, a `FAUST_OPT` set by the user being left alone:

```sh
FAUST_OPT= faustprobe --opt-level -1 ...
```

With a libfaust older than commit `78de467cb`, this also avoids a wrong result.
Those versions leave the `afn` flag on, and from `-O1` up LLVM then computes
`pow(C, x)` as `exp2(log2(C) * x)`, which is not exact: `pow(53, 1)` gives
52.999999999999986 where `-O0` gives 53, and a length made from it by truncation
loses a sample. Of the powers of the first 16 primes up to the 8th, 51 of 144 end
up one short that way. `reverb_designer.dsp`, whose delay lengths are
`int(pow(prime, floor(...)) - 1)`, departs from its reference by 0.03 at frame 2195.

### The module is reloaded before the JIT

The tool sets `FAUST_LLVM_RELOAD`, which makes libfaust reload its LLVM module from
bitcode before the JIT. On AArch64 the JIT at `-O0` miscompiles some programs:
in `process = d, max(-1, d);` with an integer `d` that depends on a recursion, the
second output folds to -1, though the IR is correct and the reloaded module gives
the right samples. Why the reload avoids it is not known. Five `*_jump_test`
definitions of the Faust libraries depart from faust-rs without it, by up to 28 %.

Any value of the variable turns the reload on, so the tool has no way to turn it
off. A libfaust older than the commit that added the variable ignores it.

`--opt-level` defaults to -1, LLVM's `O3` pipeline, as the LLVM engine of faust-rs
(0 is the default of its Cranelift engine). `--opt-level 0` skips the IR
optimisation: it saves about 20 ms of compilation on a 4-operator FM voice, and
renders 2.5 times (that voice) to eight times (a small filter) slower, so a
`--time` figure at 0 says little about the program.

## Loudness: ITU-R BS.1770 and EBU R 128

`--describe` takes, besides `loudness` (unweighted, on the mid), the measures of
ITU-R BS.1770-5 and EBU Tech 3341/3342. They read every output, K-weighted from
the window's first frame, summed with the weights of `--lufs-weights` (1 for each
of 1 to 3 outputs by default; a program of more outputs must give them, 5.1 as
L,R,C,LFE,Ls,Rs being `1,1,1,0,1.41,1.41`):

- `lufs`: integrated loudness, 400 ms blocks every 100 ms, gates -70 LUFS and
  -10 LU; `-inf` when no block passes, with a note;
- `lufs-momentary`, `lufs-short`: the largest 400 ms and 3 s loudness at any
  frame, ungated;
- `lra`: the loudness range of Tech 3342, LU, percentiles by nearest rank;
- `sample-peak`, `true-peak`: the largest sample of any output, dBFS, and the same
  oversampled 4x below 96 kHz, 2x below 192 kHz, dBTP.

Two equal outputs read 3.01 LU above one: `--lufs-weights 1,0` measures the first
alone. The module is `bs1770.cpp`, a port of `probe::bs1770` of faust-rs; on the
same samples the two tools give the same values to the bit (`bs1770.cpp` turns off
the contraction to fused multiply-adds, which Rust never does). `tests/unit`
synthesizes the test signals of Tech 3341 (cases 1 to 6, 9, 10, 12, 13, 15 to 23)
and Tech 3342 (cases 1 to 4).

## Roughness and sharpness

Two other descriptors of `--describe` say how a sound is heard, in the units of
psychoacoustics:

- `roughness[:A..B]`, asper: the sensation of beats of about 20 to 250 Hz, too
  fast to be followed. The definition is the published one of P. Daniel and
  R. Weber, *Psychoacoustical roughness: implementation of an optimized model*,
  Acustica united with Acta Acustica 83 (1997) 113-123. One asper is a 1 kHz
  tone at 60 dB SPL, fully modulated in amplitude at 70 Hz;
- `sharpness[:A..B]`, acum: how much of the loudness lies high. DIN 45692:2009 on
  the loudness of ISO 532-1:2017. One acum is a critical band of noise around
  1 kHz at 60 dB SPL.

Both read the mid in frames of 200 ms every 100 ms, whatever the sample rate, and
depend on the level the sound is heard at: `--describe-spl DB` is the sound
pressure level of an RMS of 1, 94 by default, so that a render at -20 dB of
`loudness` is heard at 74 dB. A stretch shorter than a frame is refused; one in
which nothing is heard gives `NaN` and a note.

```
$ faustprobe --double --sr 48000 -n 48000 --in zero --sweep fm=4,70,500 --describe roughness,sharpness tests/dsp/am.dsp
fm,roughness,sharpness
4,0.00013531988983719688,1.0097178294046476
70,1.0000839281220244,1.0007947771326464
500,0.00038472843545893354,0.9992231482519467
```

`roughness.cpp`, `sharpness.cpp` and `psychoacoustics.cpp` are ports of the
modules of the same names of faust-rs's `probe`, whose user guide gives more
values and the limits of the model (the roughness of a low note depends on the
phases of its partials). `tests/unit` checks the reference tone at four sample
rates, steady sines, the measurements of Fastl & Zwicker for modulated tones
(within 0.12 asper up to 1 kHz and at 8 kHz, 0.2 at 2 and 4 kHz) and the 41 sounds
of DIN 45692 (within 4 %, for the 5 % it allows).

## Pitch, and descriptors in time

Two descriptors compare the mid with the pitch it is asked, given by
`--describe-pitch`: a frequency in Hz, or the control that asks for it, whose value
is then followed through `--set`, a sweep and `--at` (a MIDI key when the control is
named `key`, `note` or `midi`, a frequency otherwise; `midi:PATH` and `hz:PATH` say
it). With `--nvoices`, a frequency only.

- `pitch[:A..B]`: cents from the pitch asked to the pitch played, the median of the
  windows that have a clear one within 120 cents; +1200 for an octave above. `NaN`
  and a note when none has;
- `clarity[:A..B]`: how clear that pitch is, 1 for a periodic sound; a noise N dB
  under one gives 1 - 1 / (1 + 10^(N/10)).

Both come from the normalised square difference of P. McLeod and G. Wyvill, *A
smarter way to find pitch*, ICMC 2005, in windows of 18 ms or 2.2 periods every 5 ms
(`pitch.h`).

`--describe-every SECONDS` gives the descriptors also on consecutive stretches of the
window, with the smallest and the largest value of each and the start of the stretch
that has it: a mean over a note hides an attack that starts flat. A value is the
descriptor's own definition on that stretch alone; one that needs more (`centroid` a
transform, `pitch` a window at that pitch, `lufs-momentary` 400 ms, ...) is read over
its shortest, centred on the stretch. `attack`, `decay`, `t60`, `sustain`, `lufs`, `lra` and
`true-peak` describe a whole note or programme and are not followed. A sweep gets the
columns `NAME_min`, `NAME_min_at`, `NAME_max`, `NAME_max_at` and `NAME_missing` (the
stretches without a value), a JSON document the object `describe_every`.

```
$ faustprobe --double --sr 48000 -n 24000 --in zero --quiet --at 9600 cents=-60 --at 14400 cents=0 \
    --describe pitch,clarity --describe-pitch key --describe-every 0.1 tests/dsp/tone.dsp
# describe pitch=0.008384030776668614 clarity=0.9956521982729044
# every 0 0..0.1 pitch=0.008868904428216954 clarity=0.9999956580767512
# every 1 0.1..0.2 pitch=0.008868904427448135 clarity=0.9999956580767517
# every 2 0.2..0.3 pitch=-60.00543121758274 clarity=0.9999967388301796
# every 3 0.3..0.4 pitch=0.008950485314019279 clarity=0.9999928931412656
# every 4 0.4..0.5 pitch=0.008950485314019279 clarity=0.9999928931412652
# every pitch: min=-60.00543121758274 at 0.2, max=0.008950485314019279 at 0.3
# every clarity: min=0.9999928931412652 at 0.3, max=0.9999967388301796 at 0.2
```

`pitch.cpp` is a port of the module of the same name of faust-rs's `probe`, whose user
guide gives the limits of the measure.

## Bands, decays, clicks, noise, modulations

Each takes a stretch `[:A..B]`, and all but `t60` are followed by `--describe-every`. The
bands are the third octaves of IEC 61260-1, by their nominal frequency from 20 to
20000 Hz; `bands`, `t60-bands` and `noise-bands` stand for the 21 from 100 Hz to 10 kHz.

- `band:HZ`: the level of the mid in a band, dB; a full-scale sine reads -3.01 in its
  band (`bands.h`);
- `t60`, `t60:HZ`: the time the mid, or a band of it, takes to fall by 60 dB, s: the
  T30 of ISO 3382, by Schroeder's backward integration. `NaN` when the end is not
  50 dB below the loudest frame;
- `click`: the largest second difference of an output against those from 2 to 50 ms
  around it, dB: about 0 for what repeats, tens of dB for a cut or a step in a smooth
  sound. A step no sharper than the edges of the sound itself is not seen. `click-at`:
  when it is, s; `NaN` under 6 dB (`clicks.h`);
- `noise`: what is beside the harmonics of the pitch played, near the one of
  `--describe-pitch`, dB against the whole: breath, hiss, aliasing, and what a vibrato
  spreads. `noise-band:HZ`: its level in a band, to compare with `band:HZ` (`noise.h`);
- `vibrato` (cents) and `vibrato-rate` (Hz), `tremolo` (dB) and `tremolo-rate`: the
  sinusoid from 0.5 to 20 Hz that explains the most of the pitch, or of the level, on
  half a second at least; the depth is half of what it moves from end to end
  (`modulation.h`).

They are ports of the modules of the same names of faust-rs's `probe`, whose user guide
gives examples and the limits of each measure. `tests/unit` checks them on sounds of
known answer: tones, noise, falls, cuts and modulations.

## How it was checked

- the 306 hand-written commands of the faust-rs snapshot test, run through both
  tools, `rad` programs replaced by `tests/dsp/gain_fit.dsp`: the same exit status
  but for the two that pass `-bra-tape`, and the same text and numbers but for the
  differences above and what two compilers leave in the last digits (samples
  apart by 1e-16 in double precision, a level of -334 dB on a null);
- `--protocol impulse-test --double` against the C++ references of
  `tests/impulse-tests/reference`, compared on the 15000 frames of the scalar pass
  with an absolute tolerance of 1e-3: 99 programs of 99, at `--opt-level` 0 and 3;
- the same commands under AddressSanitizer and UndefinedBehaviorSanitizer;
- `--non-finite report`, `--list-params --format json`, the provenance and
  `--time --repeat` (the short batch of the audit of the test harnesses):
  29 commands run by the three implementations (faust-rs, this one,
  `@grame/faustprobe`), the same text, JSON and exit status but for the
  provenance, the durations, the wording of usage errors and the last digits
  of two compilers; `tests/run.sh` checks each option;
- `--check reinit=SR0`, `--tolerance-db` and `--segment` (step 4 of the audit):
  the 31 commands of their faust-rs snapshots run by the three implementations,
  the same text, JSON and exit status but for the last digits of the compilers
  (the last digits of an RMS or a DC in 5 runs, and in one the gaps
  `--check width` measures in single precision); `tests/run.sh` checks each option;
- `roughness`, `sharpness` and `--describe-spl`: 37 commands run by the three
  implementations (tones modulated at 4 to 500 Hz, sines from 60 Hz to 9 kHz, white
  noise, at 8 to 192 kHz; silence, the refusals), the same values within 5e-10 and
  the same messages but for the `Usage:` lines; `tests/unit` also under
  AddressSanitizer and UndefinedBehaviorSanitizer;
- `pitch`, `clarity`, `--describe-pitch` and `--describe-every`: 93 commands run by
  the three implementations (tones at MIDI keys 28 to 108, sines, noise and an
  impulse, at 22.05 to 96 kHz, every descriptor in time, sweeps, JSON, `--nvoices`,
  the refusals), the same messages and the same values within 3e-11, but for a
  `sample-peak` under -6400 dB, where the compilers round subnormals differently;
- bands, decays, clicks, noise and modulations (72 more commands): the same messages,
  the same values within 3e-11, but for bands that hold nothing but rounding (2e-9 of a
  level under -196 dB) and one `peak_at`, of a peak reached twice;
- a point of a sweep does not read the `rwtable`s the one before it wrote (a reset is
  `instanceInit`: a program fills them in `instanceConstants`, `instanceClear` leaves them):
  `tests/dsp/table.dsp` under `--sweep`, `--points`, `--nvoices` and `--check reset`, the
  same values by the three implementations; two of these commands are in `tests/run.sh`.

- `--timeout`: 36 commands run by this tool and faust-rs's (every mode, both `--compare`
  programs, the two kinds of effect, `--eval`, `--svg`, `--check`, values that are not
  a limit), the same text, exit status and directories left but for the differences
  above, and for an option given twice, which faust-rs refuses and where the last one
  counts here; 14 exits in the middle of LLVM's code generation, all with status 1, the
  three lines and no crash report; the watchdog alone under ThreadSanitizer.
- `--compare` with `--sweep`, `--points` and `--random`, `--change-at`, `rms_db`: the 46
  commands of their faust-rs snapshots run by the three implementations, the same text,
  JSON and exit status but for the wording of usage errors and the last digits of the
  compilers; 432 draws of `--random` (200 points of 15 controls each), the same rows by the
  three, a control whose bounds are equal, which `faust` drops and faust-rs keeps, being
  drawn by none; `tests/run.sh` checks each option.

## Layout

| File | Holds |
|---|---|
| `faustprobe.cpp` | `main`, the choice of the mode |
| `cli` | the command line |
| `report` | what the modes share: setup, range checks, how a result is said, failures, measures |
| `engine` | excitation, statistics, schedule, sweep, controls, factory, instance |
| `poly` | the voices of `poly-dsp.h`, at a width chosen at run time |
| `train` | the descent, the grid, the finite differences |
| `eval` | `--eval` |
| `limit` | `--timeout`: the watchdog of a compilation |
| `cache` | `--cache`: the machine code kept from one run to the next |
| `analysis` | comparison, spectrum, descriptors, frequency response, timing: no DSP |
| `bs1770` | BS.1770 loudness, loudness range and true peak: no DSP |
| `roughness`, `sharpness` | the roughness of Daniel & Weber (1997), the sharpness of DIN 45692: no DSP |
| `psychoacoustics` | the frames, the listening level and the Bark scale they share |
| `pitch` | the pitch played against the pitch asked, and its clarity: no DSP |
| `bands` | third-octave levels and decays: no DSP |
| `clicks` | the largest jump of a sound and when it is: no DSP |
| `noise` | what a pitched sound holds beside its partials: no DSP |
| `modulation` | vibrato and tremolo, their depth and rate: no DSP |
| `audio` | `.wav`, `.npy`, raw samples |
| `text`, `json` | how a number and a document are written |
| `provenance` | the tool, the build and the libfaust a document names |
| `mode_*.cpp` | one mode each |
