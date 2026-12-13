
# FAUST architecture tests #

We test here that `faust2xx` scripts correctly work:

- `testfailure`: tests that all `faust2xxx` scripts correctly fails and report error when there 
  is an error either in the Faust code, or in the generated C++ code. For that purpose we
  use 'badfaust.dsp' and 'badcpp.dsp' (correct Faust code but bad generate c++ code).
- `testsuccess`: tests that `faust2xxx` scripts correctly compile 'good.dsp' or 'sound.dsp', running on macOS and Linux
- `testsuccessrenamed`: tests that `faust2xxx` scripts correctly compile 'good.dsp' or 'sound.dsp' with renamed class and superclass, running on macOS and Linux
- `testserver`: tests that some `faust2xxx` scripts correctly compile 'good.dsp' on the Faust server
- `testtravis`: tests that some `faust2xxx` scripts correctly compile 'good.dsp' using Travis CI tool (not yet in production)

The headless sample-rate adapter lifecycle regression runs with:

```sh
make -C tests/architecture-tests check-sr-adapter-reset -k -j2
```

It checks float and double adapters in both sampling directions, with all
five filter choices and factors 2, 3, 4, 8, 16, and 32. Each case repeats
three times on the same instance. After processing nonzero input, `instanceClear`,
`instanceInit`, and `init` must restore silence for zero input. It also checks
wrapped DSP reset calls, control preservation, and internal sample rates.
`ARCH` can select another checkout's architecture headers for baseline testing;
`CXX` and `CXXFLAGS` select the host compiler and optional sanitizer flags.

The `timed_dsp` scheduling regression runs with:

```sh
make -C tests/architecture-tests check-timed-controls
```

It queues timestamped control changes ahead of the current block and checks,
in float and double, that each one is applied at its own sample in a later
block, that events at a block boundary wait for the next callback, and that
frame-relative timestamps still slice the block. On macOS the target links
CoreAudio, which `timed-dsp.h` uses to read the clock (`TIMED_LDLIBS`).

The JSON of infinite widget values runs with:

```sh
make -C tests/architecture-tests check-jsonui-nonfinite
```

JSON has no literal for the infinities, and the parser of the architectures
stops on `inf`. A slider and a bargraph with infinite bounds (in single
precision, any bound beyond the range of float) are written by `JSONUIReal`
in float and double, plain and extended, and read back with `parseJson`: the
bounds must be finite and extreme (exactly `-max` and `max` in the extended
JSON), the finite values unchanged.

Each case is also compiled after the `min` and `max` macros that `<windows.h>`
defines without `NOMINMAX` (`windows-minmax.h`, forced with `-include`): the
Max SDK includes it before `JSONUI.h` in faustgen~, whose Windows build broke
on `std::min(...)` and `std::numeric_limits<T>::max()`. The header writes
`(std::min)(...)` and `(std::numeric_limits<T>::max)()`.

The combiner block length regression runs with:

```sh
make -C tests/architecture-tests check-combiner-long-block
```

The sequencer, splitter, merger and crossfader combiners use intermediate
buffers of 4096 frames. A block of 10000 frames of a running counter must go
through each of them, in float and double, sample-exact across the slices
they are computed in, including the dated `compute` of the sequencer.
