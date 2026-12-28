# Spectral processing in `interleaved`

A spectral processing in Faust is a circuit of frames: an FFT of the frame
(`an.fft` of `analyzers.lib`), a processing of the bins, an inverse FFT
(`an.ifft`), the whole circuit made a frame circuit by
`interleaved(1, 1, C)`. `interleaved(1, 1, C)` gives to `C`, once per frame of
`N` instants, the `N` samples of the frame in the order of time, and unrolls
its `N` results over the `N` instants that follow: the result `j` of the frame
`f` (the samples `fN .. fN+N-1`) is the output at the instant `fN + N - 1 + j`,
a latency of `N - 1`, and the output is 0 before the first frame is complete.

## The check

`spectral-check.py` compiles each program with `-lang ocpp`, runs it on a
pseudo-random input (integers of 24 bits over 2^23, exact in float and in
double), in blocks of several sizes so that a frame crosses the limits of the
blocks, and compares its samples with a model: the same calculation, frame by
frame, by numpy in double. The error is the largest difference over the run,
in dB relative to the largest sample of the model.

The programs, for each size `N` of the frame (8, 32 and 128 by default):

| program | what it checks |
| :--- | :--- |
| analysis | the power spectrum of each frame, `|X(m)|^2`, unrolled: the FFT alone |
| frames, identity | `ifft(fft(x))`: the input delayed by `N - 1` |
| frames, complex filter | a complex gain per bin without symmetry: an inversion of the bins, or a conjugation, changes the result |
| frames, gain of a control | the bins below `N/4` times a slider |
| frames, gate | a bin kept when `|X(m)|^2` is above a slider: a nonlinear processing (the margin of the threshold over the run is printed) |
| overlap-add, identity | two regions, the second on the input delayed by `N/2`, square-root Hann windows: also compared with the input itself, delayed by `3N/2 - 1` |
| overlap-add, complex filter | the same, with the complex filter |

A program passes when its error is below -260 dB in double, -115 dB in float.
`--plant` adds a fault (a sample of the output changed by 1e-9 of the largest
one, 1e-3 in float; the output delayed by one instant; a twiddle factor of the
FFT changed by 1e-9, 1e-3 in float): every program must then fail.

```sh
make -C tests/spectral-tests check check-single check-plant FAUST=<faust> CXX=<c++>
```

The script needs numpy. The library path is `libraries/` of the tree unless
`FAUST_LIB_PATH` is set.

## The costs

`spectral-bench.py` reports, for each size and each processing, the time of
faust, the number of arithmetic operations in the code of a frame, the time of
the C++ compiler, and the cost of a run: nanoseconds per sample, and the cost
of the worst and of the median block. The whole frame is computed at one
instant, so one block in `N / block` carries all the work. The same costs are
given for two references of the same semantics: a radix-2 FFT written in C++,
and vDSP on macOS. The references are first checked against the Faust code.

`--no-norm` runs faust with `FAUST_OPT=FAUST_SIG_NO_NORM`, without the normal
form: a diagnosis, not a mode of use. `--barrier` takes the FFT of
`barrier-fft.lib`: the radix-2 FFT of `analyzers.lib` with `attach(_, 0)` after
each stage of butterflies, which the normal form does not distribute a sum
through. The normal form writes each output of a linear circuit as a flat sum
of its inputs: an FFT becomes the dense matrix of the transform, whose
butterflies `shareSums` finds again within its budget and only while the
coefficients keep their magnitudes; with the barriers each stage stays a stage.

## The distribution of a frame

`spread-prototype.py` rewrites the code of a frame (the body of
`if (iGuard0)`) into `N` slices of about the same number of operations; the
slice `p` runs at the instant `p` of the next frame, on a copy of the samples
of the frame. Its output is that of `interleaved(1, 1, C : par(i, N, mem))`:
the code of one frame delayed by `N`, sample for sample. It is a measurement
of what the compiler could do, not its implementation.

`spread-bench.py` checks that the spread code gives the samples of the code of
faust delayed by `N`, bit for bit, and measures both: the mean cost per sample,
and the worst block (the largest, over the blocks, of the smallest time of the
block over the runs).

## The schedule by phase

`phase-schedule.py` reads the code of a frame and gives, for each assignment,
its release (the last sample of the frame it depends on) and its deadline (the
first output that needs it). The work released and due at the last instant of
the frame is forced there: no schedule at the latency of `interleaved` computes
less at that instant. The script gives this forced work, and the peak of a list
schedule by earliest deadline at the latency of `interleaved`, and with `d`
more instants of latency (`interleaved(1, 1, C) : @(d)`, the same samples
delayed): `d` = `N/16`, `N/8`, `N/4`.

```sh
python3 tests/spectral-tests/phase-schedule.py <generated.cpp>...
```

## The progressive FFT

`fft-schedules.py` builds the graph of the butterflies of a frame for the four
radix-2 forms (decimation in time or in frequency, forward and inverse), with a
gate on each bin between the two FFTs, and gives the forced work and the peak
of a schedule by earliest deadline, in times the flat level, for `d` = 0 to `N`.

```sh
python3 tests/spectral-tests/fft-schedules.py 64,256,1024
```

`progressive-fft.py` emits the C++ code a compiler would emit for one frame:
a forward FFT in decimation in frequency (input in natural order, bins in
bit-reversed order), the gate, an inverse FFT in decimation in time (input
bit-reversed, output in natural order), no permutation. Its butterflies are
scheduled over the instants of the frame by earliest deadline, then stage,
then position in the stage; the smallest capacity that meets every deadline
is found by bisection. `--emit ranges` (the default) runs, at each instant, one
loop per stage over a contiguous range of butterflies; `--emit tables` lists
the operations of each instant. `--grain Q` runs the work once every `Q`
instants. The progressive code is compared bit for bit with the same
operations run at the end of the frame (the burst code), and with numpy. It
reports the mean cost per sample and the worst block of the progressive code,
the burst code, a radix-2 FFT in C++ and vDSP (macOS) or FFTW 3 (Linux, the
shared library of the system, declared without its headers), and the worst
block once the first 1/32 of the run is left out.

```sh
python3 tests/spectral-tests/progressive-fft.py --grain 16 --sizes 256,1024,4096 --delays 0,4,1 --work <dir>
```

`--delays` gives the denominators of `d`: 0, then `N/4`, `N`.

`--overlap R` starts a frame every `N/R` instants, with square-root Hann
windows in analysis and synthesis (times `sqrt(2/R)`, so that their products
add up to 1), and adds the results of the frames in flight. The schedule then
folds the load of a frame on the hop: the load of an instant is the sum of the
frames in flight. The references compute a whole frame every `N/R` instants
the same way, and the model is the same overlap-add by numpy.

`--weights calibrate` weighs each operation by the cost of its stage, measured
on the machine: the emitted code runs each stage alone over all its positions,
in the three frame buffers; `--weights kind` (the default) gives one cost to a
butterfly, another to the gate. An operation never runs before the one before
it in its stage, so that each stage still runs as ranges. `--pad` puts doubles
after each frame buffer (64 by default): buffers a multiple of 4 KiB apart make
the loads of one alias the stores of another on x86, and the stages of spans
128 to 512 then cost several times more. `--gate select` (the default) writes
the gate without a branch, as Faust emits `select2`; `--gate branch` with an
`if`, whose mispredictions dominate the block where the gate runs.

## The kernel against FFTW

`fft-kernel.py` computes the frame in one block, without distribution, to
measure the arithmetic alone: the progressive code costs on average what its
burst version costs. The variants go from the code of `progressive-fft.py`
(`scalar`) to a real FFT through a complex radix-4 FFT of `N/2` points with
the permutations at the ends (`real4b`), against FFTW, complex and real, or
vDSP on macOS. Each is checked against numpy.

```sh
python3 tests/spectral-tests/fft-kernel.py --sizes 256,1024,4096 --work <dir>
```

`progressive-real.py` schedules the operations of a real FFT (`real4`) over the
instants of the frames as `progressive-fft.py` does: a radix-4 butterfly, the
separation or the merge of a pair of bins, the gate of one bin is one
operation. The forward FFT is in decimation in frequency and the inverse in
decimation in time, so that the input and the output stay in natural order and
the butterflies of a stage are released and due by `k`, in every block at once.
The separation, the gate and the merge work in place, on the bins at
bit-reversed places: the bins `k` and `M - k` are then at mirror places within
each octave of places, read and written at contiguous places. The operations of
a stage are ranked at the resolution of the grain, block before `k`, and placed
in chunks of `--chunk` (32 by default) consecutive ranks, so that the loops stay
long. The operations of a stage at an instant are emitted as rectangles
(consecutive blocks times consecutive `k`), loops that the C++ compiler
vectorizes, from tables computed in advance.
A block of samples is cut in segments that end at the instants of work: for
each frame in flight, one loop for the inputs, the work, one loop for the
outputs. The progressive code is compared bit for bit with the burst code (with
`-ffp-contract=fast` and FMA, a rectangle cut in the middle of a run may
contract otherwise; the comparison is then made again with `-ffp-contract=off`),
both with numpy, and timed against FFTW real with the same overlap-add.

```sh
python3 tests/spectral-tests/progressive-real.py --grain 64 --sizes 1024,4096 --delays 4,2 --overlap 2 --work <dir>
```

## Overlapping frames

`overlap-bound.py N` gives, for frames that overlap (one frame every `h = N/R`
instants, `R` = 1, 2, 4, 8) and an added latency `d`, the peak of the best
possible schedule of their FFTs, gates and inverse FFTs taken together, in
multiples of the flat level (`R` frames of work per `N` instants): the largest
density, over a window of instants, of the work released in the window and due
in it. No schedule does better; earliest deadline first reaches it up to
rounding.

```sh
python3 tests/spectral-tests/overlap-bound.py 256
```

All the C++ code of the measures is compiled under the execution contract of
the measures: no `-ffast-math`, `-ffp-contract=fast`, `-fno-math-errno`, and
denormals flushed to zero (`ftz.h`, included by `-include`).

## The construction spectral(N, R, d, P)

`spectral(N, R, d, P)` is a construction of the language (see
LA-FFT-PROGRESSIVE.md in faust-migration): the compiler adds the windows, the
real FFT, the inverse FFT and the overlap-add around `P`, a processing of the
bins, and spreads the work of the transforms over the instants of the frames.
Only the scalar code of `-lang ocpp` emits it.

`spectral-construct-check.py` compiles programs written with the construction
(the identity, a complex filter, a gain of a control, a gate, the previous
frame by `mem`, a count of the frames, a smoothed magnitude, a hold of the bins, a
control changed at each block, the product of two inputs, two outputs)
for sizes, overlaps and delays, runs them in blocks of several sizes and
compares them with a numpy model of the definition: below -250 dB in double,
-100 dB in float. `--plant sample|shift|late` adds a fault that every check
must see. `P` reads its controls at the end of its frame : the control changed
at each block tells the two readings apart only when `P` computes after the end
of its frame (dp > 0 : h >= 128 and d >= 128, the sizes 128 and 256 with d = N).

`spectral-schedule-check.py` compiles each program twice, the transforms
spread over the frame and the transforms in one piece at the instant of `P`
(`FAUST_OPT=FAUST_SPECTRAL_ONE_BLOCK`), and compares the samples bit for bit.
`--plant` changes one sample by one unit in the last place: every comparison
must then fail.

The bins 1 .. N/2 - 1 of an output of `P` computed the same way are written as
one loop over their places, their states in arrays; the bins 0 and N/2, whose
imaginary parts are 0, stay apart. `FAUST_OPT=FAUST_SPECTRAL_NO_LOOP` writes
every bin apart, and `--reference FAUST_SPECTRAL_NO_LOOP` compares the two
codes bit for bit (`make check-loop`). `FAUST_SPECTRAL_LOOP_TRACE=1` tells, for
each output, whether its bins have a loop, or why not.

The bins may differ by their numbers (`random * c(k)`), which the loop reads
in a table, or in arrays written when the sampling rate is known. Less than half
of them may have another form (`k * x` is `x` when `k` is 1) : they are
computed apart, at the instant of P. The programs "numbers", "frequencies", "ranks",
"integers", "delays" and "smoother of the bins" check these cases, and
`spectral-construct-check.py` fails when a program that should have its loop
does not, or when the loop is computed at the instant of P (`LEFT` names the
others). The backends of the FIR (`--options="-double -lang cpp"`) have the same
loops, spread by the same schedule.

`spectral-nesting-check.py` checks the construction nested with the other
clock regions. The regions compose: a region is a circuit of the clock where
it is placed, and the model of a nesting composes the model of the
construction with the model of each region (ondemand runs at the demanded
instants and holds its outputs, upsampling runs n times per instant on its
input held and gives the last value, downsampling runs at the instants 0, n,
2n... and holds). Two families of programs: a spectral in a region (ondemand,
upsampling by 4, downsampling by 4, both, interleaved, beside the same
spectral on the base clock, two spectrals in series, a recursion through a
spectral), and a region in `P`, on the clock of the frames (ondemand, with and
without a control, upsampling, downsampling, interleaved, a spectral, a table,
a delay of 20 frames, `ma.SR`). `ma.SR` in `P` is the rate of the clock where
the spectral is placed: the rate of the host bounded to [50, 192000], then
multiplied by 4 in an upsampling by 4 and divided by 4 in a downsampling by
4; five cases run at other host rates (96000, 50 and 384000 Hz) to check that
the bounds apply to the rate of the host only. Each program runs under four partitions of its samples in blocks (mixed
sizes, blocks of one sample, odd sizes with empty blocks, one block); its
samples must match the model in each one, a program without control must give
the same samples bit for bit in every partition, and a second pass after
`instanceClear` must give the samples of the first one, bit for bit.

`spectral-selection-check.py` checks `spectral` nested with `oneof`, the selection
of circuits: a selection in the bins of `P`, with and without states, spectral
processings among the circuits of a selection, a selection before and after
one. Each program must give, bit for bit, the samples of the definition of
`oneof`: one `ondemand` per circuit, and the selection of their outputs.

`spectral-processes.py` writes well-known processes with the construction
(a gate, a brickwall band, a denoiser by spectral subtraction, robotization, a
compressor, a freeze, a blur, a cross synthesis), and the same processes in C++
around FFTW (Linux) or vDSP (macOS), one whole frame at the end of each hop. It
checks that both give the same samples, then measures them in alternation: the
mean time per sample, the worst block, the worst block once every buffer has
been touched, and this worst block over the mean block. `--channels 2` measures
`par(c, 2, spectral(N, R, d, P))` against two references; `--block` sets the
blocks of the host. Where the Faust program has a `select2`, the reference
computes P without a branch; `gate-branch` keeps a branch in its reference.

`spectral-comeasure.py` runs, in alternation on the same core, the distributed
FFT alone (the prototype of `progressive-real.py`, with the grain of the
construction), the construction with the gate as P, and the reference: the
ratio of the construction to the prototype is what the construction adds
around the transforms.

```sh
make -C tests/spectral-tests check-construct check-construct-plant check-schedule check-loop check-nesting FAUST=<faust> CXX=<c++>
python3 tests/spectral-tests/spectral-processes.py --work <dir> --cxxflags "-O3 -march=native -ffp-contract=fast -fno-math-errno" --cpus 2
python3 tests/spectral-tests/spectral-comeasure.py --work <dir> --cxx g++ --cxxflags "-O3 -march=native -ffp-contract=fast -fno-math-errno" --cpus 2
```

## The parts of the cost

`spectral-decompose.py` compiles the spread form, the one-block form and the
FFTW reference of one process into one binary, and measures each whole and
with one part of its work switched off at run time (the units of one stage,
the loop of P, the windowed copies into the frames, the overlap-add): the cost
of a part is the difference with the whole, in the same session. It then runs
each stage of the one-block table alone, hot, against FFTW r2c and c2r.
`--paced` sleeps between blocks, as under an audio driver. The spread form is
checked bit for bit against the one-block form before any measure.

`spectral-variants.py` measures several generated codes of the same program
(`name=generated.cpp`, for example the code of two binaries of faust) and the
FFTW reference in one binary, in alternation. Every variant is checked bit for
bit against the first one, and the first one against FFTW, before any measure;
a difference stops the run with the exit code 1. `--cold` sweeps the caches
before each block.

```sh
python3 tests/spectral-tests/spectral-decompose.py --repo . --faust <faust> --work <dir> --N 4096 --rounds 5
python3 tests/spectral-tests/spectral-variants.py --repo . --work <dir> --N 4096 --rounds 7 --cxxflags "-O3 -ffp-contract=off -fno-math-errno" old=<old>.cpp new=<new>.cpp
```
