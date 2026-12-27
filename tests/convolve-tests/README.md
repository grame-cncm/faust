# convolve-tests

The checks of `convolve("label", N, M)`, the partitioned convolution (faust-migration,
LA-CONVOLUTION-PARTITIONNEE.md), of `-lang ocpp`, or of the FIR with `--lang cpp`. The other
backends are compared with `-lang ocpp` by `tests/compile-tests/backend-regions.py --convolve`.

`convolve-check.py` compiles programs of `convolve` elements: `process = convolve("e0", N, M)`
for several lengths M and numbers of channels N, and two programs of two elements of different
lengths. The architecture of the check prepares K responses per element with `dsp::prepare`, on a
clone seen through a `decorator_dsp`, and changes the number of the response every SW instants,
before the blocks of the host. The inputs are integers of 24 bits over 2^23, the coefficients
integers of 11 bits over 2^10: the exact output, an integer over 2^33, is computed by the script.

| judge | what it asks |
| :--- | :--- |
| exact, switching | the error against the exact output, relative to its largest value, below -280 dB in double, -120 dB in float, with the blocks of sizes 1, 7, 32, 64, 512, 8192 |
| exact, one response | the same, with blocks of 64 and the response 0 |
| blocks | the same samples, bit for bit, with blocks of 64 and with the blocks of varying sizes |
| schedule | the same samples, bit for bit, as the code compiled with `FAUST_OPT=FAUST_CONV_ONE_BLOCK` (every unit of a frame at the end of its block) |
| cleared | the same samples, bit for bit, in a second run after `instanceClear` |
| compiler | with `--reference-faust`, the same samples, bit for bit, as the code of the reference compiler, with one response and switching |
| bounds | a number K + 4 gives the samples of K - 1, a number -3 those of 0 |
| silence | without data (`fCount = 0`), every sample is +0 |
| run | `prepare` recognizes each zone, and returns false without writing for a zone that is not one of the DSP |
| poly, polyvoices | through `mydsp_poly` (4 voices, all computed, with grouped controls or the UI of each voice): one zone per element, the voices sharing theirs, prepared once; the output is the sum of 4 instances in the order of the mix, bit for bit |
| par | through `dsp_parallelizer`: two instances side by side give the output of one, bit for bit |
| glue | a C glue built from a C++ UI reaches its `addConvolve` |

The compositions judges run for M up to 4096 and for the programs of several elements.

`--plant` mutates the generated code of the programs of one element with M >= 1000 and requires
each fault to be caught by a judge: a part of the response dropped, the number of the frame
before, the head not advanced or not rebuilt, the last slot of a frame skipped, the number bounded
one below, the clock not cleared by `instanceClear`, a foreign zone accepted by `prepare`.

`--plant-architecture` mutates a copy of the architecture and requires each fault to be caught
by a compositions judge: the zones of the voices not updated, the zone of a voice published
instead of its group's, the UI of each voice not filtered, a combiner forwarding `prepare` to one
DSP only, the slot of `addConvolve` misplaced in the C glue.

```sh
python3 convolve-check.py --plant --plant-architecture   # double
python3 convolve-check.py --options '' --plant    # float
python3 convolve-check.py --cxx g++-15            # another judge
```

The C++ arithmetic is pinned (`-O2 -ffp-contract=off`): the bit-for-bit judges compare two
orders of the same operations.

`convolve-arch-check.py` checks the test architecture, `ConvolveUI` and `convolve_dsp`
(`architecture/faust/gui/ConvolveUI.h`), which read the responses from files with the soundfile
reader of the configuration (libsndfile), resample them to the rate of the host, multiply them by
f_file / f_host, bring them to M coefficients and N channels, prepare them and present one menu
per element. It writes its own files (32-bit PCM).

| judge | what it asks |
| :--- | :--- |
| file | at the rate of the file, the output is the convolution by its samples, below -280 dB |
| channels | a mono file serves the N channels, a stereo file its own two |
| menu | the menu lists the files, and the number chosen gives the response of that file |
| fade | a response longer than M is cut to M, its last 1 ms under a raised cosine |
| missing | a file that cannot be read gives a silent response |
| level | one file played at 48 and at 96 kHz gives the same level, within 0.05 dB, for 64 tones from 100 Hz to 10 kHz, for a file at 48 kHz and a file at 96 kHz |
| duration | the duration covered is M / f_host |
| region | in `upsampling(2)` at 24 kHz and in `downsampling(2)` at 96 kHz, a file at 48 kHz gives its own samples as coefficients: the convolution at the rate of the region, below -280 dB |
| interface | `convolve_dsp` around a polyphony: each menu is in the group of its element, with the metadata of the label, no `convolve` element reaches the user interface, and an interface that brings the MIDI events is still recognized by the polyphony |
| ratio | the metadata `clock_ratio` reaches `ConvolveUI` through a DSP, a polyphony (grouped voices or one UI per voice), two instances side by side and the description JSON, for its element only |

`--plant` mutates `ConvolveUI.h` on a copy: no amplitude correction, no resampling, channel 0 for
every channel, no fade, the rate of the region ignored, the menus put in every interface, the metadata
of the label lost, the choice not written.

```sh
python3 convolve-arch-check.py --plant
```

`convolve-regions.py` checks `convolve` in the clock regions and in the recursions. It is a FIR whose
coefficients are given at run time: in a region, it counts the instants of the region, and in a loop
the sample of delay of `~` is enough. The definition writes it as a sum of delays, or beyond 40
coefficients as a loop on the coefficients.

| judge | what it asks |
| :--- | :--- |
| witness | the two writings of the definition give the values of `convolve`, and a definition whose coefficients are shifted by one does not |
| cases | a convolution in each region, in nested ones, in and around a loop, on a constant and on a signal of the outside, an element shared by several regions: the values of the definition, under the address and undefined behaviour sanitizers, for `convolve` and for `-fftfir` |
| ratios | the rate of the region declared for an element, `clock_ratio`, in the code and in the JSON; an element used at two rates is refused |
| switching | in `ondemand` and in `upsampling`, the response changes from a block to another: bit for bit, the output of the convolution alone on the signal of the region |
| definition, -cut, one block | the random programs of `tests/compile-tests/random-regions.py`, where some functions are convolutions, against the definition |
| -fftfir | the sums of delays of the definition, up to 200 coefficients, computed by the construction; the FIRs so computed are counted |

```sh
python3 convolve-regions.py                              # 40 random programs, in double
python3 convolve-regions.py --single --first 1000 --count 200
```

`fftfir-check.py` checks `-fftfir <n>`: a FIR of constant coefficients written by `fi.conv`, of more
than 128 coefficients (the head), out of the cone of the decisions, computed by the construction of
`convolve` with one response, a table of the class prepared by the first `classInit`. The programs
are compiled under `FAUST_OPT=FAUST_FFTFIR_NOMODEL` (the threshold alone, `-fftfir 1`): M from 129 to
8192 after d leading zeros (d = 0, 1, 64, M).

| judge | what it asks |
| :--- | :--- |
| replaced | the code holds the construction |
| exact | the error against the exact output below -280 dB in double, -120 dB in float; the direct form beside it up to 1000 coefficients |
| blocks, cleared | the same samples, bit for bit, with blocks of varying sizes and after `instanceClear` |
| kept | the code under `-fftfir 1` is the code without it, for a FIR of 128 coefficients, a sparse FIR (under the model), a FIR read by an integer conversion, a table index, a delay amount or a comparison, and a FIR with a coefficient of `ma.SR` |
| judge 7 | `_ <: convolve("a", 1, M), fi.conv(h)`: the two outputs are the same bits, and the blocks prepared by `prepare` and by `classInit` are equal, byte for byte |
| both, direct | in a program of several FIRs, one is computed by the construction and another by columns (`-fircol`): the code holds the two, and the output is the one of the direct forms |

`--plant` mutates the code: the response not prepared, its last coefficient dropped, its first one.
The longest FIR is 8192 coefficients: the normal form of `fi.conv`, a chain of M additions, costs
about M^2 in faust (73 s at 8192 on a Mac M1), with or without `-fftfir`.

```sh
python3 fftfir-check.py --plant                # double
python3 fftfir-check.py --options '' --plant   # float
```
