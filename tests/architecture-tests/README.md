
# FAUST architecture tests #

## The faust2xxx scripts ##

We test here that `faust2xx` scripts correctly work:

- `testfailure`: tests that all `faust2xxx` scripts correctly fails and report error when there 
  is an error either in the Faust code, or in the generated C++ code. For that purpose we
  use 'badfaust.dsp' and 'badcpp.dsp' (correct Faust code but bad generate c++ code).
- `testsuccess`: tests that `faust2xxx` scripts correctly compile 'good.dsp' or 'sound.dsp', running on macOS and Linux
- `testsuccessrenamed`: tests that `faust2xxx` scripts correctly compile 'good.dsp' or 'sound.dsp' with renamed class and superclass, running on macOS and Linux
- `testserver`: tests that some `faust2xxx` scripts correctly compile 'good.dsp' on the Faust server
- `testtravis`: tests that some `faust2xxx` scripts correctly compile 'good.dsp' using Travis CI tool (not yet in production)

## Blocks of any length and the empty block ##

Every object that computes in blocks must compute a block of any length, an
empty one included, and give the same samples as in other blocks (see the
contracts of `compute` in `dsp.h`).

The contract of every object that computes in blocks runs with:

```sh
make -C tests/architecture-tests check-block-contract
```

`block-contract.cpp` lists the combiners, `dsp_adapter`, `dsp_sample_adapter`,
`createChannelAdapter`, the sample-rate adapters, `mydsp_poly` alone, followed
by an effect and with a note released, `timed_dsp` and `smoothing_dsp`, each
around DSPs with a state. For blocks of 1, B - 1, B, B + 1, 2B + 1 and 10000
frames (B being the buffer of the object), two blocks in a row must leave the
inputs unchanged and write no frame past the outputs, give exactly the samples
of the same frames computed in short blocks, and never give a DSP more than B
frames at once. With an empty block, plain or dated, before each block, the
samples must be the same, and the empty block must read no input and write no
output. A new object is checked by adding one line to the list; `./test
<name>` checks only the objects whose name contains `<name>`. Float and
double, with and without the `<windows.h>` macros; run it also under
AddressSanitizer (`CXXFLAGS="-O1 -g -fsanitize=address,undefined
-fno-sanitize-recover=all"`).

The stacks the architectures build around the DSP run with:

```sh
make -C tests/architecture-tests check-architecture-stacks
```

Above a sample adapter the buffers hold samples of the host, below it
FAUSTFLOAT samples; an object that gives the DSP buffers of its own must be
below it. `architecture-stacks.cpp` builds each stack as its architecture
does, with the real classes: the `dsp_adapter` of `juce-dsp.h`,
`portaudio-dsp.h`, `rtaudio-dsp.h` and `bela.cpp` (float only, as those
drivers), `FaustHostAdapter` for hosts of float and double samples, the sample
adapter and `createChannelAdapter<double>` of `max-msp64.cpp`, and the stack
of faustgen~ (double only, a DSP of float samples in a sample adapter, a
`dsp_adapter` above it). Each one decorates a DSP with a state, the polyphonic
instrument followed by an effect of the `-nvoices -effect` architectures, and
the instrument alone in a `decorator_dsp`, with a note released, as the
`-nvoices` architectures without `-effect` and without MIDI timestamps. The
stacks have fewer, as many and more host channels than the DSP, and compute
host blocks of 1 to 10000 frames: every sample must equal the DSP computed
directly, and no frame past the host buffers may be written. Each stack runs
again with an empty block before each block, given as its architecture gives
blocks: the samples must be the same, and the empty block must read no input
and write no output. Run it under AddressSanitizer (`CXXFLAGS="-O1 -g
-fsanitize=address,undefined -fno-sanitize-recover=all"`): the buffers read
with the wrong sample type hold zeros, inputs the host does not have, so only
their end is seen. The target runs in float and double, with and without the
`<windows.h>` macros.

The combiner block length regression runs with:

```sh
make -C tests/architecture-tests check-combiner-long-block
```

The sequencer, splitter, merger and crossfader combiners use intermediate
buffers of 4096 frames. A block of 10000 frames of a running counter must go
through each of them, in float and double, sample-exact across the slices
they are computed in, including the dated `compute` of the sequencer. The
outputs are filled with a sentinel first, so that a slice left uncomputed is
seen. Each case is also compiled after the `min` and `max` macros of
`<windows.h>`: faustgen~ includes the Max SDK before `poly-dsp.h` and its
`dsp-combiner.h`.

`check-sequencer-timestamp` checks the date of each slice of the dated
sequencer: the first slice keeps the caller's date, the next ones add their
offset at the sample rate of the DSP, a date of -1 (timestamps in frames) is
passed unchanged, and a buffer size of 0 is taken as 1 frame.

The adapters with fixed buffers run with:

```sh
make -C tests/architecture-tests check-adapter-long-block
```

`dsp_sample_adapter` (buffers of 4096 frames in the precision of the DSP),
`dsp_adapter` when the DSP has more channels than the host (the extra channels
are buffers of the adapter) and `mydsp_poly` (mix buffers of 4096 frames),
alone or followed by an effect, must compute a block of 10000 frames in
slices: every sample is checked against an input that changes with the
frame, the DSP must never receive more frames at once than the buffers
hold, and the dated slices carry the dates of the sequencer. A `dsp_adapter`
without channels in its buffers passes the block whole. The target runs in
float and double, with and without the `<windows.h>` macros.

The sample-rate adapters on long blocks run with:

```sh
make -C tests/architecture-tests check-sr-adapter-long-block
```

In both directions, with the five filters and factors 2, 3, 4, 8, 16 and 32,
a block of 1 to 40000 frames, after an empty block, must give exactly the
output of the same signal computed in short blocks (a multiple of the factor
when down-sampling), with separate buffers, on a clone, and with outputs
that share the buffers of the inputs. The wrapped DSP, two inputs and three
outputs with a state each, must never receive more than 4096 frames at
once; the adapter must not allocate while it computes, nor change the
inputs of the caller. The cases run on a thread with a stack of 256 KB, which
buffers of a long block on the stack overflow. The target runs in float and
double, with and without the `<windows.h>` macros.

An empty block of `mydsp_poly` runs with:

```sh
make -C tests/architecture-tests check-poly-empty-block
```

A call of `compute` with `count = 0`, plain or dated, must leave the
instrument as it was. Computed, such a block measures a level of 0 for every
voice: a voice in release is freed and its tail cut, and a legato note starts
without its crossfade. Each sequence of notes and blocks (a release,
a release under way, a legato on one voice, two voices playing) is played
with and without its empty blocks, and the two outputs must be equal sample
for sample. The state of every voice (note, next note, level, date) and the
output buffer must not change across an empty block. Each sequence is played
by the instrument alone and followed by an effect, in float and double, with
and without the `<windows.h>` macros.

## Adapters ##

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

The adapter chain of the JUCE architectures runs with:

```sh
make -C tests/architecture-tests check-host-adapter-chain
```

`FaustHostAdapter` (`juce-dsp-adapter.h`) is compiled in C++17, as JUCE
requires, with the stand-in of `juce-stub/JuceLibraryCode/JuceHeader.h`, which
only has what the header uses. A DSP of 2 inputs and 3 outputs computes in
place in buffers of float and double samples, alternately, so that the
adapters are rebuilt at each block, with fewer, as many and more channels
than it has, in blocks of 1 to 10000 frames: inputs the host does not have
must be zero, outputs it does not have cleared, and every other sample exact.
Run it under AddressSanitizer as well (`CXXFLAGS="-O1 -g
-fsanitize=address,undefined"`): the channel adapter allocates samples of the
DSP, so above the sample adapter it was given buffers half the size it wrote
and read, with float samples in the DSP and double in the host; and the sample
adapter reads the channel adapter when it is deleted. The target runs in float
and double, with and without the `<windows.h>` macros.

The channel adapter of the multichannel Max external runs with:

```sh
make -C tests/architecture-tests check-channel-adapter-chain
```

`createChannelAdapter` (`dsp-adapter.h`) puts the channel adapter next to the
DSP and converts the samples of the host around it; `max-msp64.cpp` calls it
with double, the samples of Max, when compiled with `MC_VERSION`. A DSP of
2 inputs and 3 outputs computes FAUSTFLOAT samples for hosts of float and
double samples, with fewer, as many and more channels than it has, through
buffers of 1, 64 and 4096 frames, in blocks of 1 to 10000 frames, dated or
not: inputs the host does not have must be zero, outputs of the host the DSP
does not have keep their content (zero when the samples are converted), and
every other sample exact. The DSP is kept by the adapter, as in Max, or
deleted with it, and the target counts the DSP objects left. Run it under
AddressSanitizer as well: below the sample adapter, the channel adapter gives
the DSP buffers of FAUSTFLOAT samples that the sample adapter reads and writes
as samples of the host, past their end with float in the DSP and double in
the host. The target runs in float and double, in C++11, with and without the
`<windows.h>` macros.

## Controls timestamped ##

The `timed_dsp` scheduling regression runs with:

```sh
make -C tests/architecture-tests check-timed-controls
```

It queues timestamped control changes ahead of the current block and checks,
in float and double, that each one is applied at its own sample in a later
block, that events at a block boundary wait for the next callback, and that
frame-relative timestamps still slice the block. On macOS the target links
CoreAudio, which `timed-dsp.h` uses to read the clock (`TIMED_LDLIBS`).

The MIDI controls of the JUCE architectures, in the blocks of
`FaustHostAdapter`, run with:

```sh
make -C tests/architecture-tests check-host-frame-controls
```

The JUCE architectures put a `timed_dsp` at the top of the DSP, and
`FaustHostAdapter` dates each block -1: the controls of the block are
timestamped in frames. Controls are dated before, in and after blocks of 1 to
20000 frames, around the multiples of 4096 frames and at random; each one must
change the output from its frame on. Without an adapter, `FaustHostAdapter`
computes the whole block in a single call, so that `timed_dsp` places every
control, also beyond 4096 frames, alone and above the `dsp_sequencer` of
`-effect`: with a host adapter that computed in slices of 4096 frames, each
dated -1, the controls dated beyond the first slice were applied at its end.
Under a sample or a channel adapter, which still computes in such slices, only
blocks of at most 4096 frames are checked. The target runs in float and
double, with and without the `<windows.h>` macros.

## Drivers and plugin architectures ##

The polyphony of `vst.cpp` (faust2vst, faust2vsti) runs with:

```sh
make -C tests/architecture-tests check-vst-voices
```

`vst.cpp` is compiled with the instrument of `vst-voices-dsp.h` in place of
the generated class, and with `vst-stub/audioeffectx.h` in place of the VST
SDK. The test sends MIDI notes and host blocks of 1 to 40000 frames, longer
than the 1024 frames of the voice buffers; every output frame must equal the
sum of one independent voice per note, and no frame past the host buffers may
be written. A note on the first frame of a block and a chord, during the
release of another note, give empty slices between the events: the released
voice must keep its tail. It also runs after the `<windows.h>` macros.

The OSC audio input and output run with:

```sh
make -C tests/architecture-tests check-osc-dsp-receive
```

`oscdsp` must be instantiable, and a message of 10000 frames (with 2 inputs,
or without inputs) must be computed in slices of its 4096-frame buffers, each
slice sent as its own output messages. `OSCIO::send` is replaced by a
recorder; `OSCIO.h` comes from `architecture/osclib/faust/faust`.

The openFrameworks driver runs with:

```sh
make -C tests/architecture-tests check-ofaudio
```

`ofaudio-dsp.h` is compiled with the headers of `of-stub` in place of
openFrameworks, and the test calls its `audioIn` and `audioOut` itself. Every
sample of interleaved blocks of 1 to 10000 frames must go through the DSP and
back, with 2, 1 or no inputs, and the DSP must never receive more than the
4096 frames of the deinterleaved buffers at once. Float, with and without the
`<windows.h>` macros.

The multi controls of the Max externals run with:

```sh
make -C tests/architecture-tests check-mspui-multi
```

`mspUI::setMultiValues` gives each sample of the multi signal to the control
declared `[multi:n]`, n being the place of the sample modulo 256.
`max-msp64.cpp` passes it the samples of Max, which are double whatever
FAUSTFLOAT is: read as float samples, the controls got halves of doubles.
Controls of indexes 0 to 3, 100 and 255, and one that is not a multi control,
are given double and float signals in blocks within the 256 indexes, across
their end, longer than them, and empty: after each block every control must
hold the last sample of its index, exactly. The target runs in float and
double, with and without the `<windows.h>` macros.

## JSON and the min and max macros of Windows ##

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

The other architecture files are checked against the same macros with:

```sh
make -C tests/architecture-tests check-minmax-lint check-headers-minmax
```

`<windows.h>` defines `min` and `max` as macros unless `NOMINMAX` is
defined, and the macros rewrite `std::min(a, b)`, `std::max(a, b)` and
`std::numeric_limits<T>::max()`. The host may include it first, and so do
several Faust headers on Windows (`timed-dsp.h`, `JSONUIDecoder.h`,
`RtMidi.h`, `miniaudio.h`): every header included after them is exposed,
whatever the host does. The architecture files therefore write
`(std::min)(a, b)` and `(std::numeric_limits<T>::max)()`, which keep the
types the call deduces; `std::min<int>(a, b)` also escapes the macro, but
converts both arguments to the type written.

- `check-minmax-lint` searches every C, C++ and Objective-C file of
  `architecture/` that git knows (submodules aside) for the forms the macros
  rewrite. The third-party code kept as distributed (`MINMAX_THIRD_PARTY`,
  the Signalsmith plots of svgplot) is not checked.
- `check-headers-minmax` compiles each header of `minmax-headers.txt` alone
  after the macros (`windows-minmax.h`), in float and double: the headers
  that compile alone without an SDK. A header that does not compile alone on
  the machine without the macros is reported as skipped, with its first
  error, not as a failure.
