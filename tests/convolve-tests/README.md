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

`--plant` mutates the generated code of the programs of one element with M >= 1000 and requires
each fault to be caught by a judge: a part of the response dropped, the number of the frame
before, the head not advanced or not rebuilt, the last slot of a frame skipped, the number bounded
one below, the clock not cleared by `instanceClear`, a foreign zone accepted by `prepare`.

```sh
python3 convolve-check.py --plant                 # double
python3 convolve-check.py --options '' --plant    # float
python3 convolve-check.py --cxx g++-15            # another judge
```

The C++ arithmetic is pinned (`-O2 -ffp-contract=off`): the bit-for-bit judges compare two
orders of the same operations.
