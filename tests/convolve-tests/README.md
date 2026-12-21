# convolve-tests

The checks of `convolve("label", N, M)`, the partitioned convolution of `-lang ocpp`
(faust-migration, LA-CONVOLUTION-PARTITIONNEE.md).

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

`--plant` mutates `ConvolveUI.h` on a copy: no amplitude correction, no resampling, channel 0 for
every channel, no fade, the choice not written.

```sh
python3 convolve-arch-check.py --plant
```
