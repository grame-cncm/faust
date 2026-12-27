#!/bin/bash
# The command line, on small programs whose outputs are known: every expected
# value here comes from the program's definition, not from a recording.
#
#   ./tests/run.sh                    run from tools/faustprobe
#   FAUSTPROBE=path ./tests/run.sh    test another binary

cd "$(dirname "$0")/.." || exit 2
PROBE=${FAUSTPROBE:-./faustprobe}
DSP=tests/dsp
OUT=tests/out
mkdir -p $OUT
failures=0
checks=0

# check NAME STATUS TEXT ARGS...: the exit status is STATUS and TEXT is printed.
check() {
    local name=$1 status=$2 text=$3
    shift 3
    local output got
    output=$("$PROBE" "$@" 2>&1)
    got=$?
    checks=$((checks + 1))
    if [ "$got" != "$status" ] || ! grep -qF -- "$text" <<<"$output"; then
        echo "FAIL $name: exit $got (expected $status), looking for \`$text\` in:"
        head -12 <<<"$output" | cut -c1-160
        failures=$((failures + 1))
    fi
}

# Rendering
check plain 0 "3,0.5" --double -n 4 --in dc $DSP/gain.dsp
check set 0 "0,0.25" --double -n 1 --in dc --set gain=0.25 $DSP/gain.dsp
check single_text 0 "0,0.3" -n 1 --in dc --set gain=0.3 $DSP/gain.dsp
check at_exact_frame 0 "6,1.0" --double -n 8 --in dc --at 6 gain=1 $DSP/gain.dsp
check not_before_it 0 "5,0.5" --double -n 8 --in dc --at 6 gain=1 $DSP/gain.dsp
check statistics 0 "peak=0.5 rms=0.5 dc=0.5 finite=yes peak_at=0" --double --quiet -n 64 --in dc $DSP/gain.dsp
check skip 0 "window=8..16 (8 frames)" --double --quiet -n 16 --skip 8 --in dc $DSP/gain.dsp
check bargraph 0 "# bargraph /filt/level=0.5" --double --quiet -n 1 $DSP/filt.dsp
check bargraph_column 0 "frame,out0,out1,/filt/level" --double -n 1 --bargraphs $DSP/filt.dsp
# the grid of blocks stays: the write at frame 4 cuts the block of 8, which is
# read once whole, its peak 0.5 decayed by 0.999 seven times
check bargraph_grid 0 "0,0.5,1.0,0.4965104825174895" --double -n 8 --block 8 --in impulse --bargraphs --at 4 pole=0 $DSP/filt.dsp
check time_grid 0 "(256 frames in 4 blocks)" --double -n 256 --quiet --time --at 100 gain=1 $DSP/gain.dsp
check repeat 0 "# time: 3 passes: compute min" --double -n 256 --quiet --time --repeat 3 $DSP/gain.dsp
check repeat_samples 0 "peak=0.5 rms=0.5 dc=0.5" --double -n 256 --quiet --in dc --time --repeat 3 $DSP/gain.dsp
check repeat_json 0 '"count": 3' --double -n 256 --format json --time --repeat 3 $DSP/gain.dsp
check repeat_without_time 2 "--time" --repeat 3 $DSP/gain.dsp
check repeat_zero 1 "--repeat takes a number of passes, at least 1" --time --repeat 0 $DSP/gain.dsp
check repeat_sweep 1 "--repeat cannot be combined with --sweep" --time --repeat 2 --sweep gain=0.1,0.2 $DSP/gain.dsp
check list 0 "/filt/level" --list-params $DSP/filt.dsp
check list_json 0 '"kind": "bargraph"' --list-params --format json $DSP/filt.dsp
check list_json_step 0 '"step": 0.01' --list-params --format json $DSP/nan_sqrt.dsp
check list_json_poly 0 '"voice_inputs": 0' --nvoices 4 --list-params --format json $DSP/synth.dsp
check provenance 0 '"implementation": "c++"' --double --format json -n 8 $DSP/gain.dsp
check version_json 0 '"engine": "llvm"' -v --format json
check version_json_after 0 '"libfaust": "' --format=json --version
check impulse_channel 0 "0,0.5" --double -n 1 --in impulse:1 $DSP/twice.dsp
check silence_note 0 "every output is exactly zero" --double --quiet -n 8 --in zero $DSP/gain.dsp
check ir 0 "     1 :  0.500000" --double --format ir -n 2 --in dc $DSP/gain.dsp
check protocol 0 "number_of_frames  :  15000" --protocol impulse-test $DSP/gain.dsp
check json 0 '"schema_version": 1' --double --format json -n 8 $DSP/gain.dsp
check determinism 0 "# check determinism out0: identical" --double --quiet -n 256 --check determinism $DSP/filt.dsp
check block_sizes 0 "# check block=7 out1: identical" --double --quiet -n 256 --check block $DSP/filt.dsp
check reset 0 "# check reset out0: identical" --double --quiet -n 256 --check reset $DSP/filt.dsp
# an rwtable is filled in instanceConstants, not in instanceClear: the last point must
# not read what the one before it wrote
check reset_table 0 "# check reset out0: identical" --double --quiet -n 400 --in white:1 --check reset $DSP/table.dsp
check sweep_table 0 "$("$PROBE" --double --quiet -n 400 --in white:1 --sweep delay=100 --reduce rms $DSP/table.dsp)" \
    --double --quiet -n 400 --in white:1 --sweep delay=200,100 --reduce rms $DSP/table.dsp
check vector_mode 0 "# check block=7 out0: identical" --double -vec -vs 16 --quiet -n 256 --check block=7 $DSP/filt.dsp

# The optimiser does not change what a length truncates to: pow(53, 1) is 53
for level in 0 1 3 -1; do
    check pow_exact_$level 0 "0,53.0,53.0" --double --opt-level $level -n 1 --in zero $DSP/powint.dsp
done

# Refusals
check unknown_control 1 "no control matching" --set nope=1 $DSP/gain.dsp
check out_of_range 1 "outside the range [0, 1]" --set gain=2 $DSP/gain.dsp
check clamp 0 "# clamped /gain/gain: 2 -> 1" --double --quiet -n 1 --clamp --set gain=2 $DSP/gain.dsp
check bargraph_write 1 "is a bargraph" --set level=1 $DSP/filt.dsp
check no_input 1 "the program has one input, channel 0" --in impulse:3 $DSP/gain.dsp
check compile_error 1 "ERROR" $DSP/broken.dsp
check missing_file 1 "cannot read" $DSP/absent.dsp
check usage 2 "unexpected argument" --nope $DSP/gain.dsp
check no_file 2 "<FILE>" -n 1
check protocol_conflict 1 "remove --sr" --protocol impulse-test --sr 48000 $DSP/gain.dsp
check memory_manager 1 "-mem0 needs a memory manager" -mem0 $DSP/gain.dsp
check non_finite 1 "render produced non-finite samples" --double --quiet -n 5000 --in dc --set fb=4 $DSP/runaway.dsp
check fail_above 1 "a sample exceeds --fail-above 100" --double --quiet -n 500 --in dc --fail-above 100 --set fb=2 $DSP/runaway.dsp

# --non-finite report: a non-finite render is a result, and the exit status says there was one
check report_frame 1 "# non-finite: frame 10, out1 (NaN); 54 of 64 frames affected" --double --quiet -n 64 --in dc --at 10 g=1 --non-finite report $DSP/nan_sqrt.dsp
check report_write 1 "# non-finite: last scheduled write before it: frame 10, /nan_sqrt/g=1" --double --quiet -n 64 --in dc --at 10 g=1 --non-finite report $DSP/nan_sqrt.dsp
check report_exit 1 "faustprobe: render produced non-finite samples" --double --quiet -n 64 --in dc --set g=1 --non-finite report $DSP/nan_sqrt.dsp
check report_finite 0 "finite=yes" --double --quiet -n 8 --in dc --non-finite report $DSP/nan_sqrt.dsp
check report_sweep_rows 1 "0.25,1.0,1.5,," --double -n 8 --in dc --sweep g=0,1,0.25 --reduce peak --non-finite report $DSP/nan_sqrt.dsp
check report_sweep_row 1 "1,1.0,0.0,0,1" --double -n 8 --in dc --sweep g=0,1,0.25 --reduce peak --non-finite report $DSP/nan_sqrt.dsp
check report_sweep_line 1 "# non-finite: row 2: frame 0, out1 (NaN)" --double -n 8 --in dc --sweep g=0,1,0.25 --reduce peak --non-finite report $DSP/nan_sqrt.dsp
check report_sweep_exit 1 "1 of 3 renders produced non-finite samples" --double -n 8 --in dc --sweep g=0,1,0.25 --reduce peak --non-finite report $DSP/nan_sqrt.dsp
check report_json 1 '"non_finite": null' --double -n 8 --in dc --sweep g=0,1 --format json --non-finite report $DSP/nan_sqrt.dsp
check report_json_object 1 '"value": "NaN"' --double -n 8 --in dc --sweep g=0,1 --format json --non-finite report $DSP/nan_sqrt.dsp
check report_runaway 1 "a sample exceeds --fail-above 0.1" --double --quiet -n 8 --in dc --set g=1 --fail-above 0.1 --non-finite report $DSP/nan_sqrt.dsp
check report_nvoices 1 "--non-finite report cannot be combined with --nvoices" --nvoices 2 --non-finite report $DSP/nan_sqrt.dsp
check report_ir 1 "--non-finite report cannot be combined with --format ir" --format ir --non-finite report $DSP/nan_sqrt.dsp
check report_protocol 1 "remove --non-finite" --protocol impulse-test --non-finite report $DSP/nan_sqrt.dsp
check report_unknown 2 "invalid value 'skip'" --non-finite skip $DSP/nan_sqrt.dsp

# Comparison
check compare_same 0 "# compare out0: identical" --double --quiet -n 64 --compare $DSP/gain.dsp $DSP/gain.dsp
check compare_set 1 "first: frame 0, out0: 0.25 vs 0.5" --double --quiet -n 64 --in dc --set-a gain=0.25 --compare $DSP/gain.dsp $DSP/gain.dsp
"$PROBE" --double -n 64 --out $OUT/ref.npy $DSP/filt.dsp >/dev/null
check ref_same 0 "# compare out1: identical" --double --quiet -n 64 --ref $OUT/ref.npy $DSP/filt.dsp
check ref_differs 1 "beyond the tolerance" --double --quiet -n 64 --set pole=0.4 --ref $OUT/ref.npy $DSP/filt.dsp
check in_file 0 "1,0.125" --double -n 2 --in file:$OUT/ref.npy:0 $DSP/gain.dsp

# Sweeps and measures
check sweep 0 "0.25,0.25,0.25,0.25" --double -n 8 --in dc --sweep gain=0.25,0.5 $DSP/gain.dsp
check reduce 0 "0.5,0.5" --double -n 8 --in dc --sweep gain=0.5 --reduce rms $DSP/gain.dsp
printf 'gain\n0.25\n0.75\n' >$OUT/points.csv
check points 0 "0.75,0.75" --double -n 8 --in dc --points $OUT/points.csv --reduce peak $DSP/gain.dsp
check describe 0 "# describe loudness=-6.0205999132796" --double --quiet -n 4410 --in dc --describe loudness $DSP/gain.dsp
# BS.1770: a -20 dBFS sine in one output is -20 - 3.01 dB of mean square, K-weighting adds
# 0.007 dB at 1 kHz; a sample falls on its peak at 48 kHz (48 samples per period)
check lufs 0 "# describe lufs=-23.00" --double --quiet --sr 48000 -n 19200 --in sine:1000 --set gain=0.1 --describe lufs $DSP/gain.dsp
check true_peak 0 "true-peak=-20.0" --double --quiet --sr 48000 -n 19200 --in sine:1000 --set gain=0.1 --describe sample-peak,true-peak $DSP/gain.dsp
check lufs_weights 0 "lufs=-3.00" --double --quiet --sr 48000 -n 19200 --in sine:1000 --describe lufs --lufs-weights 1,0,0,0 $DSP/quad.dsp
check lufs_silent 0 "# note: lufs is -inf: every 400 ms block is below the absolute gate" --double --quiet -n 132300 --in zero --describe lufs,lra $DSP/gain.dsp
check lra_silent 0 "# note: lra is NaN: no 3 s block is above its gates" --double --quiet -n 132300 --in zero --describe lufs,lra $DSP/gain.dsp
check lufs_quad 1 "give one weight per output with --lufs-weights" --double --describe lufs $DSP/quad.dsp
check lufs_quad_weights 0 "# describe lufs=" --double --quiet -n 17640 --in sine:1000 --describe lufs --lufs-weights 1,1,1,1.41 $DSP/quad.dsp
check lufs_short_window 1 "needs a window of at least 3 s (132300 frames at 44100 Hz)" --double -n 44100 --describe lufs-short $DSP/gain.dsp
check lufs_weights_count 1 "--lufs-weights gives 2 weight(s); this program has 1 output(s)" --double --describe lufs --lufs-weights 1,1 $DSP/gain.dsp
check lufs_weights_negative 1 "\`-1\` is not a finite non-negative weight" --double --describe lufs --lufs-weights 1,-1,1,1 $DSP/quad.dsp
check lufs_weights_no_loudness 1 "none is asked" --double --describe true-peak --lufs-weights 1 $DSP/gain.dsp
check lufs_weights_needs_describe 2 "--describe <LIST>" --double --lufs-weights 1 $DSP/gain.dsp
# Roughness and sharpness: the tone that defines the asper (1 kHz at 60 dB SPL, 70 Hz of
# modulation) also heard 20 dB louder, and what is refused or has no value
AM="--double --quiet --sr 48000 -n 9600 --in zero"
check roughness 0 "# describe roughness=1.0000" $AM --describe roughness $DSP/am.dsp
check roughness_slow 0 "4,2.387" --double --sr 48000 -n 9600 --in zero --sweep fm=4,70 --describe roughness $DSP/am.dsp
check roughness_spl 0 "# describe roughness=1.3596" $AM --describe roughness --describe-spl 114 $DSP/am.dsp
check sharpness 0 "sharpness:0..0.2=1.0007" $AM --describe roughness,sharpness:0..0.2 $DSP/am.dsp
check roughness_silent 0 "# note: roughness is NaN: nothing in its stretch is above the threshold of hearing (see --describe-spl)" $AM --describe roughness $DSP/gain.dsp
check sharpness_silent 0 "# note: sharpness is NaN: its stretch has no loudness (see --describe-spl)" $AM --describe sharpness $DSP/gain.dsp
check roughness_short 1 "\`roughness\` covers 9599 samples, fewer than one frame of 0.2 s (9600)" --double --sr 48000 -n 9599 --describe roughness $DSP/am.dsp
check describe_spl_alone 1 "neither is asked" --double --describe loudness --describe-spl 80 $DSP/am.dsp
check describe_spl_nan 1 "--describe-spl NaN is not a number of dB" $AM --describe roughness --describe-spl NaN $DSP/am.dsp
check describe_spl_needs_describe 2 "--describe <LIST>" --describe-spl 80 $DSP/am.dsp

# Pitch, and descriptors in time: a tone 60 cents flat from 0.2 to 0.3 s, an octave above the
# pitch asked, a noise, a silence, a stretch without its value, and what is refused
TONE="--double --quiet --sr 48000 -n 24000 --in zero --describe-pitch key"
FLAT="$TONE --at 9600 cents=-60 --at 14400 cents=0 --describe-every 0.1"
check pitch_flat 0 "# every pitch: min=-60.0" $FLAT --describe pitch $DSP/tone.dsp
check pitch_flat_at 0 " at 0.2, max=" $FLAT --describe pitch $DSP/tone.dsp
check pitch_range 0 "# every 2 0.2..0.3 pitch:0.2..0.3=-60.0" $FLAT --describe pitch:0.2..0.3 $DSP/tone.dsp
check pitch_octave 0 "pitch=1200.0" $TONE --set cents=1200 --describe pitch $DSP/tone.dsp
check pitch_key_at 0 "clarity=0.99" $TONE --at 12000 key=60 --describe clarity $DSP/tone.dsp
check pitch_noise 0 "# note: pitch is NaN: no clear pitch within 120 cents of the one asked" --double --quiet -n 8192 --in white:1 --describe pitch --describe-pitch 440 $DSP/gain.dsp
check clarity_silent 0 "# note: clarity is NaN: its stretch is silent, or asks no steady pitch" --double --quiet -n 8192 --in zero --describe clarity --describe-pitch 440 $DSP/gain.dsp
check every_level 0 "# every 1 0.05..0.1 sample-peak=0.0" --double --quiet -n 4410 --in dc --at 2205 gain=1 --describe sample-peak --describe-every 0.05 $DSP/gain.dsp
check every_columns 0 "sample-peak_min,sample-peak_min_at,sample-peak_max,sample-peak_max_at,sample-peak_missing" --double -n 4410 --in dc --sweep gain=1 --describe sample-peak --describe-every 0.05 $DSP/gain.dsp
check every_row 0 "1,0.0,0.0,0.0,0.0,0.0,0" --double -n 4410 --in dc --sweep gain=1 --describe sample-peak --describe-every 0.05 $DSP/gain.dsp
check every_json 0 '"describe_every": {' --double -n 4410 --format json --describe loudness --describe-every 0.05 $DSP/gain.dsp
check every_missing 0 "is NaN on 1 of 2 stretch(es)" --double --quiet --sr 48000 -n 9600 --in white:1 --set gain=0 --at 4800 gain=1 --describe centroid --describe-every 0.1 $DSP/gain.dsp
check pitch_alone 1 "compares the render with the pitch asked: give it with --describe-pitch" --double --describe pitch $DSP/gain.dsp
check pitch_unknown 1 "--describe-pitch: " --double --describe pitch --describe-pitch frequency $DSP/gain.dsp
check pitch_short 1 "the lowest pitch asked needs" --double -n 1000 --describe pitch --describe-pitch 41 $DSP/gain.dsp
check pitch_low_later 0 "# describe pitch:0..0.05=0.0" --double --quiet --sr 48000 -n 9600 --in zero --at 4800 key=20 --at 20000 key=10 --describe pitch:0..0.05 --describe-pitch key $DSP/tone.dsp
check every_whole 1 "no other is asked" --double --describe attack --describe-every 0.05 $DSP/gain.dsp
check every_long 1 "is longer than the window" --double --describe loudness --describe-every 9 $DSP/gain.dsp
check every_needs_describe 2 "--describe <LIST>" --describe-every 0.05 $DSP/gain.dsp

# Bands, decays, clicks, noise beside the partials, slow modulations: a tone switched at 0.25 s,
# noise alone, silence, and what is refused
check band 0 "band:315=" $TONE --set key=63 --describe band:315,pitch $DSP/tone.dsp
check bands 0 "gain,band:100,band:125,band:160," --double -n 44100 --in white:1 --sweep gain=1 --describe bands $DSP/gain.dsp
check t60_missing 0 "# note: t60:500 is NaN: it does not fall by 50 dB, or still rings when its stretch ends (or is silent)" --double --quiet -n 44100 --in white:1 --describe t60:500 $DSP/gain.dsp
check click_at 0 "# every 2 0.2..0.3 click-at=0.2494" --double --quiet -n 22050 --in sine:440 --set gain=1 --at 11000 gain=0.1 --describe click-at --describe-every 0.1 $DSP/gain.dsp
check click_none 0 "# note: click-at is NaN: no jump is 6 dB above those around it: there is no click" --double --quiet -n 22050 --in sine:440 --describe click-at $DSP/gain.dsp
check noise_alone 0 "noise=-0." --double --quiet -n 44100 --in white:1 --describe noise --describe-pitch 440 $DSP/gain.dsp
check noise_silent 0 "# describe noise=NaN noise-band:1000=-inf" --double --quiet -n 44100 --in zero --describe noise,noise-band:1000 --describe-pitch 440 $DSP/gain.dsp
check vibrato_none 0 "# note: vibrato-rate is NaN: there is no vibrato of 1 cent or more to time" --double --quiet --sr 48000 -n 48000 --in zero --describe vibrato-rate --describe-pitch key $DSP/tone.dsp
check tremolo_silent 0 "# note: tremolo is NaN: its stretch is silent, or nothing moves from 0.5 to 20 Hz" --double --quiet -n 44100 --in zero --describe tremolo $DSP/gain.dsp
check band_unknown 1 "is not a third-octave band in \`band:1100\`; they are 20, 25, 31.5, 40," --double --describe band:1100 $DSP/gain.dsp
check band_high 1 "the band ends at 17783 Hz, above half the sample rate (32000 Hz)" --double --sr 32000 -n 32000 --describe band:16000 $DSP/gain.dsp
check band_short 1 "\`band:100\` covers 4096 samples; it needs 8192 at 44100 Hz" --double -n 4096 --describe band:100 $DSP/gain.dsp
check click_short 1 "it needs a window of 4410 samples at 44100 Hz; it has 4096" --double -n 4096 --describe click $DSP/gain.dsp
check vibrato_short 1 "the lowest pitch asked needs 23115" --double -n 22050 --describe vibrato --describe-pitch 440 $DSP/gain.dsp

# --eval: a geometric impulse response, read in a library that has no process
check eval 0 "3,0.125" --double -n 4 --eval 'onepole(0.5)' $DSP/small.lib
check eval_library_import 0 "0,2.0" --double -n 1 --in zero --eval 'two' $DSP/small.lib
check eval_columns 0 'frame,pair[0],pair[1]' --double -n 1 --in zero --eval pair $DSP/small.lib
check eval_two 0 '0,1.5,1.0,2.0' --double -n 1 --in zero --eval 'half(3)' --eval pair $DSP/small.lib
check eval_label_quoted 0 '"max(1, 2)"' --double -n 1 --in zero --eval 'max(1, 2)' $DSP/small.lib
check eval_error 1 "<eval 0>:1 : ERROR" --double --eval 'nope' $DSP/small.lib
check eval_note 1 "is \`--eval 'nope'\`" --double --eval 'nope' $DSP/small.lib

# --freqresp: y[n] = 0.5 x[n] + 0.5 y[n-1] at Nyquist is 0.5 / 1.5
check freqresp 0 "22050.0,-9.54242509439" --double --freqresp 1:22050:22050 --eval '*(0.5) : onepole(0.5)' $DSP/small.lib
check not_homogeneous 1 "homogeneity" --double --freqresp 8 $DSP/nonlin.dsp
check not_invariant 1 "time invariance" --double --freqresp 8 $DSP/lfo.dsp
# a 0.5 Hz LFO on a one-pole: at its crest after 24000 frames, where 37 frames do not see it move
check slow_lfo 1 "a shift of 37 frames did not see it change" --sr 48000 -n 48000 --settle 24000 --freqresp 4 $DSP/slow_lfo.dsp

# --check reinit=SR0: initialized at SR0 and run, then initialized again at --sr, the
# instance gives what a fresh one gives: the phase step 440 / SR is the second rate's
check reinit 0 "# check reinit=192000 out0: identical" --double --quiet -n 512 --sr 48000 --check reinit=44100,192000 $DSP/rate.dsp
check reinit_line 0 "# check reinit=44100: 512 frames at 44100 Hz, then init(48000) on the same instance" --double --quiet -n 512 --sr 48000 --check reinit=44100 $DSP/rate.dsp
check reinit_not_a_rate 1 "\`--check reinit=0\`: \`0\` is not a sample rate" --quiet --check reinit=0 $DSP/rate.dsp

# --tolerance-db: -60 dB is 1e-3 of the reference's peak; 0.5 against 0.5005 is 0.000999 of it
check tolerance_db 0 "max_rel=0.000999000999000889, max_db=-60.01, rms_db=-60.01, within tolerance" --double --quiet -n 4 --in dc --compare $DSP/gain.dsp --set-a gain=0.5 --set-b gain=0.5005 --tolerance-db -60 $DSP/gain.dsp
check tolerance_db_beyond 1 "max_db=-58.43, rms_db=-58.43, first beyond tolerance: frame 0" --double --quiet -n 4 --in dc --compare $DSP/gain.dsp --set-a gain=0.5 --set-b gain=0.5006 --tolerance-db=-60 $DSP/gain.dsp
check tolerance_db_line 0 "# compare: against tests/dsp/gain.dsp, tolerance abs=0 db=-60" --double --quiet -n 4 --in dc --set-b gain=0.5005 --compare $DSP/gain.dsp --tolerance-db -60 $DSP/gain.dsp
check tolerance_db_json 1 '"max_db": -58.43' --double --format json -n 4 --in dc --compare $DSP/gain.dsp --set-b gain=0.5006 --tolerance-db -60 $DSP/gain.dsp
check tolerance_db_and_rel 1 "--rel-tolerance and --tolerance-db both give the relative tolerance: give one" --compare $DSP/gain.dsp --tolerance-db -60 --rel-tolerance 1e-3 $DSP/gain.dsp

# --compare at the points of a sweep. knobs_latch.dsp cuts the pan at 0.9: on out1, 1.9
# against 2 is 1/19 of the reference, -25.58 dB, as a peak and as an RMS. It also reads its
# gain at the first sample only, which shows when the gain changes: 0.2 to 0.8 at frame 4
# is 0.6 over 0.2, 9.54 dB, on half of the frames, 3 dB less as an RMS.
KNOBS="--double -n 8 --in dc --compare $DSP/knobs_latch.dsp"
check compare_sweep 1 "1,0.2,0.0,-inf,-inf,,0.020000000000000018,-25.58,-25.58,0" $KNOBS --sweep pan=0,1 --sweep gain=0.2,0.8 $DSP/knobs.dsp
check compare_sweep_agrees 1 "0,0.8,0.0,-inf,-inf,,0.0,-inf,-inf," $KNOBS --sweep pan=0,1 --sweep gain=0.2,0.8 $DSP/knobs.dsp
check compare_sweep_header 1 "pan,max_abs_out0,max_db_out0,rms_db_out0,first_beyond_out0,max_abs_out1" $KNOBS --sweep pan=0,1 $DSP/knobs.dsp
check compare_sweep_count 1 "2 of 4 points: the render differs from \`tests/dsp/knobs_latch.dsp\` beyond the tolerance" $KNOBS --sweep pan=0,1 --sweep gain=0.2,0.8 $DSP/knobs.dsp
check compare_sweep_first 1 "first: row 3, frame 0, out1: 0.4 vs 0.38" $KNOBS --sweep pan=0,1 --sweep gain=0.2,0.8 $DSP/knobs.dsp
check compare_sweep_within 0 "# compare: largest max_db=-25.58 at row 2, out1; largest rms_db=-25.58 at row 2, out1" $KNOBS --tolerance-db -25 --sweep pan=0,1 $DSP/knobs.dsp
check compare_points 1 "0.8,1,0.0,1.6,0.08000000000000007,-25.58,-25.58,0" $KNOBS --compare-outputs 1 --points $DSP/knobs_points.csv --reduce peak $DSP/knobs.dsp
check compare_identical 0 "# compare: identical at every point" --double -n 8 --sweep gain=0.2,0.8 --compare $DSP/gain.dsp $DSP/gain.dsp
check compare_change_at 1 "0.2,0.6000000000000001,9.54,6.53,4,0.6000000000000001,9.54,6.53,4" $KNOBS --sweep gain=0.2,0.8 --change-at 4 $DSP/knobs.dsp
check compare_change_at_json 1 '"rms_db": 6.53' $KNOBS --format json --sweep gain=0.2,0.8 --change-at 4 $DSP/knobs.dsp
check compare_other_nan 1 "controls written by then: /nan_sqrt/g=1 /nan_sqrt/h=0.5" --double -n 8 --compare $DSP/nan_sqrt.dsp --set-b g=1 --sweep h=0.5,1 $DSP/nan_sqrt.dsp
check compare_ref_sweep 1 "--sweep cannot be combined with --ref, which looks at one render" --quiet --ref none.f64 --sweep gain=0.1,0.2 $DSP/gain.dsp
check compare_check_points 1 "--points cannot be combined with --check, which looks at one render" --quiet --check reset --points $DSP/knobs_points.csv $DSP/knobs.dsp
# --change-at: 4 frames at 0.2 then 4 at 0.8, whose mean is 0.5; the last point goes to the first
check change_at 0 "0.2,0.8,0.5830951894845301,0.5" --double -n 8 --in dc --sweep gain=0.2,0.8 --change-at 4 $DSP/gain.dsp
check change_at_last 0 "0.8,0.8,0.5830951894845301,0.5000000000000001" --double -n 8 --in dc --sweep gain=0.2,0.8 --change-at 4 $DSP/gain.dsp
check change_at_context 1 "last scheduled write before it: frame 20, /nan_sqrt/g=1" --double --quiet -n 64 --in dc --sweep g=0,1 --change-at 20 $DSP/nan_sqrt.dsp
check change_at_alone 1 "it needs two points or more, of --points, --sweep or --random" --change-at 4 $DSP/gain.dsp
check change_at_end 1 "--change-at 8: it takes a frame of the render after the first, 1 to 7" -n 8 --change-at 8 --sweep gain=0.2,0.3 $DSP/gain.dsp
check change_at_pitch 1 "--change-at cannot be combined with a control as --describe-pitch: give a frequency" --change-at 4 --sweep key=60,61 --describe pitch --describe-pitch key $DSP/tone.dsp
# --random: the rows of faust-rs, on the steps of each range
check random 0 "0.4,0,1,0.0,0.8" --double -n 8 --in dc --random 5 --reduce peak $DSP/knobs.dsp
check random_header 0 "gain,mute,pan,peak_out0,peak_out1" --double -n 8 --in dc --random 5 --reduce peak $DSP/knobs.dsp
check random_set 0 "mute,pan,peak_out0" --double -n 8 --in dc --random 2 --set gain=0.5 --reduce peak $DSP/knobs.dsp
check random_nothing 1 "--random: the program has no control left to draw" --random 3 --set gain=0.5 $DSP/gain.dsp
check random_zero 1 "--random 0:4: \`0\` is not a number of points" --random 0:4 $DSP/gain.dsp
check random_seed 1 "--random 4:x: \`x\` is not a seed" --random 4:x $DSP/gain.dsp
check random_sweep 2 "the argument '--random <N[:SEED]>' cannot be used with '--sweep <PATH=V1,V2,...>'" --random 4 --sweep gain=0.1 $DSP/gain.dsp
check random_poly 1 "--random operates on the scalar Probe only; use --nvoices 0" --random 4 --nvoices 2 $DSP/synth.dsp

# --segment: per segment of the window, its statistics; 0.004 s at 1 kHz is 4 frames
check segment 0 "# segment 2 8..10 out0: peak=0.5 rms=0.5 dc=0.5 finite=yes peak_at=8" --double --quiet -n 10 --sr 1000 --in dc --segment 0.004 $DSP/gain.dsp
check segment_skip 0 "# segment 0 3..7 out0: peak=0.5 rms=0.5 dc=0.5 finite=yes peak_at=3" --double --quiet -n 10 --skip 3 --sr 1000 --in dc --segment 0.004 $DSP/gain.dsp
# out1 is 1 until g = 1 at frame 5, then NaN: in frames 4..8, one 1 and three NaN
check segment_non_finite 1 "# segment 1 4..8 out1: peak=1.0 rms=0.5 dc=0.25 finite=no peak_at=4 non_finite_at=5" --double --quiet -n 8 --sr 1000 --in dc --at 5 g=1 --non-finite report --segment 0.004 $DSP/nan_sqrt.dsp
check segment_json 1 '"non_finite_frames": 3' --double --format json -n 8 --sr 1000 --in dc --at 5 g=1 --non-finite report --segment 0.004 $DSP/nan_sqrt.dsp
check segment_zero 1 "--segment takes a positive number of seconds" --quiet --segment 0 $DSP/gain.dsp
check segment_sweep 1 "--segment cannot be combined with --sweep: it measures one render" --quiet --segment 1 --sweep gain=0.1,0.2 $DSP/gain.dsp
check segment_protocol 1 "remove --segment" --protocol impulse-test --segment 1 $DSP/gain.dsp

# Polyphony: the outputs are what the note wrote
check poly_note 0 "0,440.0,1.0,1.0" --double --nvoices 1 -n 1 --note 69:127@0 $DSP/synth.dsp
check poly_key_off 0 "4,440.0,1.0,0.0" --double --nvoices 1 -n 5 --note 69:127@0..4 $DSP/synth.dsp
check poly_two 0 "active_voices=2" --double --nvoices 2 --quiet -n 8 --chord 60,64@0 $DSP/synth.dsp
check poly_silent 0 "no --note or --chord" --double --nvoices 2 --quiet -n 8 $DSP/synth.dsp
# two notes take slot 0 in turn, then a chord overflows the two voices: 67
# steals the oldest note, 60, and the voices hold 64 + 67 (one allocation clock)
check poly_steal_oldest 0 "1023,131.0" --double --nvoices 2 --block 64 -n 1024 --note 50@0..64 --note 52@128..192 --chord 60,64,67:100@512 $DSP/key.dsp
check poly_stop_level 1 "the voice stop level must be in ]0, 0.01] (up to -40 dB), not 0.5" --nvoices 2 --voice-stop-level 0.5 -n 16 $DSP/synth.dsp
check poly_broadcast 0 "peak=0.25" --double --nvoices 1 --quiet -n 8 --in dc --note 60:127@0 --set gain=0.25 --effect $DSP/gain.dsp $DSP/gain.dsp
check jit_max 0 "12,16.0,16.0" --double -n 14 --every 1 $DSP/jit_max.dsp

# --train: the two gains of gain_fit.dsp come out at 0.5 and -0.25
check fd_check 0 "worst relative error" --double --in white:1 --block 256 --train g1,g2 --fd-check --blocks 0 $DSP/gain_fit.dsp
check train 0 "# trained /gain_fit/g1=0.5000000" --double --in white:1 --block 256 --train g1,g2 --lr 0.02 --blocks 300 --every 300 $DSP/gain_fit.dsp
check train_bound 0 "a control that ends on a bound is stopped" --double --in white:1 --block 256 --train g1 --grad-lane 1 --lr 1 --blocks 3 $DSP/runaway_train.dsp
check train_lanes 1 "do not fit" --double --train g1,g2 --grad-lane 2 --blocks 1 $DSP/gain_fit.dsp

# --svg: one file per diagram, in DIR alone, and the same names on every run
rm -rf $OUT/svg $OUT/svg2
check svg 0 "process.svg,process" --svg $OUT/svg $DSP/filt.dsp
check svg_refuses_render 2 "cannot be used with" --svg $OUT/svg -n 8 $DSP/filt.dsp
check svg_eval 0 "process.svg,onepole(0.5)" --svg $OUT/svg2 --fold 0 --eval 'onepole(0.5)' $DSP/small.lib
if ! [ -f $OUT/svg/process.svg ] || ls $OUT/svg | grep -qE -- '-[0-9]{3,}\.svg|^\.'; then
    echo "FAIL svg_files: $(ls -a $OUT/svg | tr '\n' ' ')"
    failures=$((failures + 1))
fi

# a library found in several places: the last -I directory first, then the others, then
# beside the program, as for faust
mkdir -p $OUT/order/first $OUT/order/last
echo 'g = 1;' >$OUT/order/first/level.lib
echo 'g = 2;' >$OUT/order/last/level.lib
echo 'g = 3;' >$OUT/order/level.lib
echo 'process = library("level.lib").g;' >$OUT/order/prog.dsp
order="-I $OUT/order/first -I $OUT/order/last"
check order_last 0 "0,2.0" -n 1 $order $OUT/order/prog.dsp
check order_one 0 "0,1.0" -n 1 -I $OUT/order/first $OUT/order/prog.dsp
check order_beside 0 "0,3.0" -n 1 $OUT/order/prog.dsp
check order_eval 0 "0,2.0,4.0" -n 1 $order --eval process --eval 'process * 2' $OUT/order/prog.dsp
check order_poly 0 "peak=2.0" --quiet -n 64 --nvoices 1 --note 60:100@0..64 $order $OUT/order/prog.dsp
check order_svg 0 "process.svg" --svg $OUT/order/svg $order $OUT/order/prog.dsp
checks=$((checks + 1))
if ! grep -q '>2<' $OUT/order/svg/process.svg; then
    echo "FAIL order_svg_drawn: $(grep -o '<text[^/]*' $OUT/order/svg/process.svg | tr '\n' ' ')"
    failures=$((failures + 1))
fi

# --timeout: a compilation that does not end is a compile error, wherever it is in the
# compiler and whichever program of the command it is
# stopped NAME PROGRAM ARGS...: the three lines on stderr, naming PROGRAM, nothing on
# stdout, exit status 1. In the background: `wait`, then `verdict NAME`.
stopped() {
    local name=$1 program=$2
    shift 2
    {
        echo "error [FRS-COMP-0008] compilation timeout (1s limit exceeded)"
        echo "  = note: program: \`$program\`"
        echo "  = help: raise \`--timeout\`, or set it to 0 to disable it; a recursion whose argument never becomes a constant can also run until the limit"
        echo "exit 1"
    } >$OUT/$name.expected
    "$PROBE" "$@" >$OUT/$name.stdout 2>$OUT/$name.stderr
    echo "exit $?" >>$OUT/$name.stderr
}
verdict() {
    checks=$((checks + 1))
    if [ -s $OUT/$1.stdout ] || ! cmp -s $OUT/$1.expected $OUT/$1.stderr; then
        echo "FAIL $1:"
        head -5 $OUT/$1.stdout $OUT/$1.stderr | cut -c1-160
        failures=$((failures + 1))
    fi
}
stopped timeout_evaluation $DSP/endless.dsp -n 1 --timeout 1 $DSP/endless.dsp &
stopped timeout_dash $DSP/endless.dsp -n 1 -timeout 1 $DSP/endless.dsp &
stopped timeout_propagation $DSP/endless_propagation.dsp -n 1 --timeout 1 $DSP/endless_propagation.dsp &
stopped timeout_worker $DSP/endless.dsp --determinism-worker --timeout=1 $DSP/endless.dsp &
wait
stopped timeout_other $DSP/endless.dsp --timeout 1 --compare $DSP/endless.dsp $DSP/gain.dsp &
stopped timeout_effect $DSP/endless.dsp --timeout 1 --nvoices 1 --effect $DSP/endless.dsp $DSP/gain.dsp &
stopped timeout_inline_effect faustprobe-effect --timeout 1 --nvoices 1 $DSP/endless_effect.dsp &
stopped timeout_eval $DSP/endless.dsp --timeout 1 -n 1 --eval 'f(1, 1)' --eval 'f(60, 1)' $DSP/endless.dsp &
stopped timeout_svg $DSP/endless.dsp --timeout 1 --svg $OUT/endless/svg $DSP/endless.dsp &
wait
for name in evaluation dash propagation worker other effect inline_effect eval svg; do
    verdict timeout_$name
done
if [ -e $OUT/endless ]; then
    echo "FAIL timeout_svg_directory: $(find $OUT/endless | head -5 | tr '\n' ' ')"
    failures=$((failures + 1))
fi
check timeout_zero 0 "0,0.5" -n 1 --timeout 0 $DSP/gain.dsp
check timeout_dash_zero 0 "0,0.5" -n 1 -timeout 0 $DSP/gain.dsp
check timeout_largest 0 "0,0.5" -n 1 --timeout 18446744073709551615 $DSP/gain.dsp
check timeout_determinism 0 "# check determinism out0: identical" --quiet -n 64 --timeout 60 --check determinism $DSP/gain.dsp
check timeout_not_seconds 2 "invalid value '1.5' for '--timeout <SECONDS>'" --timeout 1.5 $DSP/gain.dsp
# a render is not limited: one that takes more than twice the limit, its compilation a
# small part of it
frames=4000000
while [ $frames -lt 100000000000 ]; do
    SECONDS=0
    check timeout_render 0 "finite=yes" --quiet --timeout 1 -n $frames $DSP/filt.dsp
    [ $SECONDS -gt 2 ] && break
    frames=$((frames * 4))
done

# --cache: a program is compiled once, and again as soon as something it is made of
# has changed
CACHE=$OUT/cache/entries
mkdir -p $OUT/cache/lib $OUT/cache/before
# cached NAME WHAT TEXT ARGS...: exit status 0, TEXT printed, and the entries of the
# cache unchanged (WHAT is `kept`) or not (`compiled`). An entry written again is
# another file.
cached() {
    local name=$1 what=$2 text=$3 before
    shift 3
    before=$(ls -i $CACHE 2>/dev/null)
    check $name 0 "$text" --cache $CACHE "$@"
    checks=$((checks + 1))
    if { [ "$before" = "$(ls -i $CACHE)" ] && [ $what != kept ]; } ||
        { [ "$before" != "$(ls -i $CACHE)" ] && [ $what != compiled ]; }; then
        echo "FAIL $name: not $what"
        failures=$((failures + 1))
    fi
}
echo 'g = 2;' >$OUT/cache/lib/level.lib
echo 'process = *(library("level.lib").g * hslider("k", 1, 0, 4, 0.1));' >$OUT/cache/prog.dsp
prog="-n 1 --in dc -I $OUT/cache/lib -I $OUT/cache/before $OUT/cache/prog.dsp"
cached cache_first compiled "0,2.0" $prog
cached cache_again kept "0,2.0" $prog
cached cache_set kept "0,6.0" --set k=3 $prog
cached cache_list kept "/prog/k" --list-params $prog
cached cache_sweep kept "3,6.0" --sweep k=1,3 --reduce peak $prog
cached cache_double compiled "0,2.0" --double $prog
cached cache_option compiled "0,2.0" -vec $prog
cached cache_opt_level compiled "0,2.0" --opt-level 0 $prog
FAUST_OPT=FAUST_LLVM_NO_FM,x cached cache_environment compiled "0,2.0" $prog
cached cache_eval compiled "0,2.0,4.0" --eval 'process' --eval 'process * 2' $prog
cached cache_eval_again kept "0,2.0,4.0" --eval 'process' --eval 'process * 2' $prog
cached cache_eval_other compiled "0,2.0,6.0" --eval 'process' --eval 'process * 3' $prog
echo 'g = 3;' >$OUT/cache/lib/level.lib
cached cache_library compiled "0,3.0" $prog
cached cache_library_again kept "0,3.0" $prog
# a library that is now found before the one it was compiled with
echo 'g = 5;' >$OUT/cache/before/level.lib
cached cache_before compiled "0,5.0" $prog
cached cache_before_again kept "0,5.0" $prog
rm $OUT/cache/before/level.lib
cached cache_removed compiled "0,3.0" $prog
# one that is found after it changes nothing: beside the program
echo 'g = 6;' >$OUT/cache/level.lib
cached cache_after kept "0,3.0" $prog
rm $OUT/cache/level.lib
echo 'process = *(library("level.lib").g * 4);' >$OUT/cache/prog.dsp
cached cache_source compiled "0,12.0" $prog
# the current directory does not count, unless a library was found under it
PROBE_PATH=$(cd "$(dirname "$PROBE")" && pwd)/$(basename "$PROBE")
HERE=$PWD
mkdir -p $OUT/cache/one $OUT/cache/two $OUT/cache/three
echo 'process = library("near.lib").g;' >$OUT/cache/near.dsp
echo 'g = 7;' >$OUT/cache/one/near.lib
echo 'g = 8;' >$OUT/cache/two/near.lib
# from_dir DIR NAME WHAT TEXT ARGS...: `cached`, run from DIR
from_dir() {
    local dir=$1 PROBE=$PROBE_PATH CACHE=$HERE/$CACHE
    shift
    cd $dir && cached "$@"
    cd $HERE
}
from_dir $OUT/cache/one cache_no_longer_under compiled "0,12.0" -n 1 --in dc -I ../lib ../prog.dsp
from_dir $OUT/cache/two cache_from_elsewhere kept "0,12.0" -n 1 --in dc -I ../lib ../prog.dsp
from_dir $OUT/cache/one cache_near compiled "0,7.0" -n 1 ../near.dsp
from_dir $OUT/cache/one cache_near_again kept "0,7.0" -n 1 ../near.dsp
from_dir $OUT/cache/two cache_near_other compiled "0,8.0" -n 1 ../near.dsp
from_dir $OUT/cache/three cache_near_lib compiled "0,8.0" -n 1 -I ../two ../near.dsp
echo 'g = 9;' >$OUT/cache/three/near.lib
from_dir $OUT/cache/three cache_near_new compiled "0,9.0" -n 1 -I ../two ../near.dsp
# damaged entries: a byte of the code changed, the end missing, nothing left
cached cache_whole compiled "0,0.5" -n 1 --in dc $DSP/gain.dsp
for damage in 's/.$/!/' '$d' 'd'; do
    for entry in $CACHE/*; do
        LC_ALL=C sed "$damage" "$entry" >$OUT/cache/damaged && cat $OUT/cache/damaged >"$entry"
    done
    cached "cache_damaged_$damage" compiled "0,0.5" -n 1 --in dc $DSP/gain.dsp
    cached "cache_repaired_$damage" kept "0,0.5" -n 1 --in dc $DSP/gain.dsp
done
cached cache_compare compiled "# compare out0: max_abs=0.5 at frame 0" --quiet -n 64 --tolerance 1 --compare $DSP/gain.dsp $DSP/key.dsp
cached cache_poly compiled "finite=yes" --quiet -n 64 --nvoices 2 --note 60:100@0..32 $DSP/synth.dsp
cached cache_poly_again kept "finite=yes" --quiet -n 64 --nvoices 2 --note 60:100@0..32 $DSP/synth.dsp
# the second compilation is a real one, and has the key of the first
cached cache_determinism kept "a second compilation gives the same program key" --quiet -n 64 --check determinism -n 1 $DSP/gain.dsp
entries=$(ls -i $CACHE)
check cache_error 1 "broken" --cache $CACHE $DSP/broken.dsp
check cache_error_again 1 "broken" --cache $CACHE $DSP/broken.dsp
check cache_time 1 "--cache cannot be combined with --time" --cache $CACHE --time $DSP/gain.dsp
check cache_svg 1 "--cache cannot be combined with --svg" --cache $CACHE --svg $OUT/cache/svg $DSP/gain.dsp
check cache_file 1 "is not a directory" --cache $DSP/gain.dsp $DSP/gain.dsp
if [ "$entries" != "$(ls -i $CACHE)" ]; then
    echo "FAIL cache_error: an entry was written"
    failures=$((failures + 1))
fi
# a directory that cannot be written: said, and the result is there
chmod a-w $CACHE
check cache_read_only 0 "0,0.25" --cache $CACHE -n 1 --in dc --set gain=0.25 $DSP/gain.dsp
if ! [ -w $CACHE ]; then
    check cache_warning 0 "warning: --cache: cannot write" --cache $CACHE -mcd 7 -n 1 $DSP/gain.dsp
fi
chmod u+w $CACHE

rm -rf $OUT
if [ $failures -eq 0 ]; then
    echo "run: $checks checks passed"
else
    echo "run: $failures of $checks checks failed"
    exit 1
fi
