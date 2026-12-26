/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// What is computed from samples, whoever rendered them: renders compared,
// reductions, descriptors of a sound, a frequency response, the cost of a
// render. Nothing here knows a DSP, so all of it can be tested without one.

#ifndef __faustprobe_analysis__
#define __faustprobe_analysis__

#include <string>
#include <utility>
#include <vector>

#include "audio.h"
#include "text.h"

// ---------------------------------------------------------------- comparison

// The samples of one render: channels[ch][k] is output ch at the k-th frame of
// the window, whose first frame is 'start'.
struct Samples {
    size_t   start = 0;  // absolute frame of the window's first sample (--skip)
    Channels channels;
    size_t   frames() const { return channels.empty() ? 0 : channels[0].size(); }
};

// A pair agrees when |a - b| <= abs + rel * peak, peak being the largest
// magnitude of the reference on that output. With both at zero, agreement is
// bit equality. A non-finite sample agrees only with the very same bits.
struct Tolerance {
    // absolute part, and the part relative to the reference's peak
    double abs = 0.0;
    double rel = 0.0;
};

// A pair of samples that does not agree, and where.
struct Disagreement {
    size_t frame = 0;
    double value = 0.0;
    double reference = 0.0;
};

// One output of a comparison.
struct ChannelDiff {
    bool                   identical = true;  // every pair has the same bits
    double                 maxAbs    = 0.0;  // largest |a - b| over the finite pairs
    Optional<size_t>       maxAbsAt;  // first frame at that distance
    double                 maxRel = 0.0;  // maxAbs over the reference's peak, infinite if it is silent
    double                 rmsRel = 0.0;  // the RMS of a - b over the reference's, both over the finite pairs
    Optional<Disagreement> firstBeyond;  // the first pair beyond the tolerance
};

// A render compared with a reference, output by output.
struct Comparison {
    std::vector<std::pair<size_t, ChannelDiff>> channels;  // with the index of the output

    // Whether every compared output is within the tolerance, and has the very same bits.
    bool agrees() const;
    bool identical() const;
    // The earliest disagreement and its output; the lowest output wins a tie.
    Optional<std::pair<size_t, Disagreement>> firstBeyond() const;
};

// Compares 'outputs' (every output when null). Renders of different shapes are
// refused: a comparison of what the two have in common would call them equal.
Comparison compare(const Samples& render, const Samples& reference, const Tolerance& tolerance,
                   const std::vector<size_t>* outputs);

// ---------------------------------------------------------------- reductions

// What --reduce makes of a render: one number per output.
enum class Reduction { Rms, Peak, Energy, Dc, F0, Sfdr, Thd };
const char* reductionName(Reduction reduction);
Reduction   parseReduction(const std::string& name);

// In-place radix-2 FFT: both vectors have the same power-of-two length.
void   fft(std::vector<double>& re, std::vector<double>& im);
// Frequency of the strongest non-DC bin.
double dominantFrequency(const std::vector<double>& samples, double sampleRate);
// dB from the fundamental down to the loudest component off its harmonic grid, and
// dB of the harmonics against the fundamental. f0 <= 0 estimates the fundamental.
double sfdrDb(const std::vector<double>& samples, double sampleRate, double f0);
double thdDb(const std::vector<double>& samples, double sampleRate, double f0);

// ---------------------------------------------------------------- --describe

// The parameters the descriptors share.
struct DescribeSettings {
    double hopSeconds = 0.01;  // envelope frame, --describe-hop
    size_t fft        = 2048;  // transform length of centroid, --describe-fft
    // The BS.1770 weight of each output, --lufs-weights; absent is 1 for each of 1 to 3
    // outputs.
    Optional<std::vector<double>> weights;
    // The sound pressure level of an RMS of 1, dB, --describe-spl, which roughness and
    // sharpness hear the render at; absent is 94.
    Optional<double> spl;
};

// A stretch of the window, in seconds from its first frame.
struct DescribeRange {
    double from = 0.0;
    double to   = 0.0;
    std::pair<size_t, size_t> samples(double sr) const;
    std::string               text() const;
};

// One descriptor of --describe. loudness is not BS.1770 loudness: it is unweighted and
// reads the mid. The kinds from Lufs on are, and are defined in bs1770.h: they read every
// output, K-weighted from the window's first frame, summed with --lufs-weights. Roughness and
// Sharpness, defined in roughness.h and sharpness.h, read the mid at the level of
// --describe-spl. Pitch and Clarity, defined in pitch.h, Noise and NoiseBand, in noise.h, and
// Vibrato and VibratoRate, in modulation.h, compare the mid with the pitch of
// --describe-pitch. Band and T60 are defined in bands.h, Click and ClickAt in clicks.h,
// Tremolo and TremoloRate in modulation.h.
struct Descriptor {
    enum class Kind {
        Loudness,
        Attack,
        Decay,
        Sustain,
        Centroid,
        Width,
        Roughness,      // of Daniel & Weber (1997), asper; NaN when nothing is audible
        Sharpness,      // of DIN 45692, acum; NaN without loudness
        Pitch,          // from the pitch asked to the pitch played, cents; NaN without a clear one
        Clarity,        // how clear that pitch is, 0 to 1; NaN when nothing can be compared
        Band,           // level in a third-octave band, dB
        T60,            // time to fall by 60 dB, in a band or not, seconds; NaN when it still rings
        Click,          // largest jump of an output against those around it, dB
        ClickAt,        // when it is, seconds from the window's start; NaN under 6 dB
        Noise,          // what is beside the partials against the whole, dB
        NoiseBand,      // the level of it in a band, dB
        Vibrato,        // depth of the modulation of the pitch, cents
        VibratoRate,    // its rate, Hz
        Tremolo,        // depth of the modulation of the level, dB
        TremoloRate,    // its rate, Hz
        Lufs,           // integrated loudness, LUFS; -inf when no block passes the gates
        LufsMomentary,  // largest 400 ms loudness at any frame, LUFS
        LufsShort,      // the same over 3 s
        Lra,            // loudness range of EBU Tech 3342, LU
        SamplePeak,     // largest sample of any output, dBFS
        TruePeak        // the same oversampled, dBTP
    };
    Kind                    kind = Kind::Loudness;
    double                  db   = 30.0;  // the fall of Decay
    Optional<double>        band;         // nominal frequency of Band, NoiseBand and maybe T60, Hz
    Optional<DescribeRange> range;

    // The canonical spelling, which heads the descriptor's column.
    std::string name() const;
    bool        operator==(const Descriptor& other) const;
    // Whether --lufs-weights weights it.
    bool        isBs1770Loudness() const;
    // Whether it depends on the level the render is heard at, --describe-spl.
    bool        isPsychoacoustic() const;
    // Whether it compares the render with the pitch asked, --describe-pitch.
    bool        needsPitch() const;
    // Whether follow() gives it in time.
    bool        isFollowed() const;
};

// Parses --describe: bands, t60-bands and noise-bands stand for the descriptors of the
// 21 bands from 100 Hz to 10 kHz. checkDescriptors() refuses, before any render, what cannot be
// measured on that window; describe() then assumes what it verified.
std::vector<Descriptor> parseDescriptors(const std::string& text);
void                    checkDescriptors(const std::vector<Descriptor>& descriptors, const DescribeSettings& settings,
                                         size_t outputs, size_t window, double sr);
// A pitch asked, Hz, for the frames [from, to) of the window.
struct AskedPitch {
    size_t from;
    size_t to;
    double hz;
};
// The pitches 'asked' over a run against the descriptors that follow them: a Failure when
// none within a descriptor's stretch is from 20 Hz to 5 kHz, or the stretch is too short to
// compare one of them.
void                    checkPitch(const std::vector<Descriptor>& descriptors, const std::vector<AskedPitch>& asked,
                                   size_t window, double sr);
// 'asked' is the pitch asked at each frame of the window, Hz, empty when none is needed.
std::vector<double>     describe(const Channels& channels, double sr, const std::vector<Descriptor>& descriptors,
                                 const DescribeSettings& settings, const std::vector<double>& asked);

// In time, --describe-every: a descriptor on the consecutive stretches of the window. A
// value is the descriptor's own definition on that stretch alone; one that needs more is read
// over its shortest, centred on the stretch and moved within the window, or within its own
// A..B, at the ends. (A click alone is compared with what is around it, in the stretch or
// not.) attack, decay, t60, sustain, lufs and lra describe a whole note or
// programme, and true-peak reads across stretches: they are not followed.
struct Followed {
    Descriptor                    descriptor;
    std::vector<Optional<double>> values;  // absent outside the A..B it is given

    // The smallest and the largest value, each with the first stretch that has it within
    // 1e-6 (what a constant sound differs by is rounding); false when none is a number.
    bool   extremes(std::pair<size_t, double>& least, std::pair<size_t, double>& most) const;
    // On how many of its stretches it has no value.
    size_t missing() const;
};
// How many whole stretches of 'every' seconds the window holds.
size_t                stretches(size_t window, double every, double sr);
// Refuses, before any render, a duration that cannot be followed.
void                  checkEvery(const std::vector<Descriptor>& descriptors, double every, size_t window, double sr);
// Those of the descriptors that can be followed, on each stretch.
std::vector<Followed> follow(const Channels& channels, double sr, const std::vector<Descriptor>& descriptors,
                             const DescribeSettings& settings, const std::vector<double>& asked, double every);

// ---------------------------------------------------------------- --freqresp

constexpr double kRinging = 1e-6;  // above this share of the energy, a response still rings

// The frequencies of a response: log-spaced, the two ends included.
struct FreqGrid {
    size_t points = 0;
    double fmin   = 0.0;
    double fmax   = 0.0;
    // Parses N or N:FMIN:FMAX; without a range, 20 Hz to half the sample rate.
    static FreqGrid     parse(const std::string& spec, double sampleRate);
    std::vector<double> frequencies() const;
};

// One point of a response: 20 log10 |H|, and the argument of H in (-pi, pi].
struct FreqPoint {
    double magnitudeDb = 0.0;
    double phase       = 0.0;
};

// The transform of the samples at each frequency, by direct summation: no bin grid
// decides where the response is known.
std::vector<FreqPoint> frequencyResponse(const std::vector<double>& samples, double sampleRate,
                                         const std::vector<double>& hz);
// The share of the energy in the last tenth, absent for a response that is all zero.
Optional<double>       tailEnergyFraction(const std::vector<double>& samples);
// Rounding in a linear filter stays far below it, a real nonlinearity far above.
double                 defaultLinearityTolerance(bool isDouble);
// The delay of the time-invariance check: 37, or a quarter of a short window.
size_t                 shiftFor(size_t frames);
// The delays of its second pass, for a slow modulation that 37 frames do not see
// move: 23.71 % and 41.29 % of the window, the ones longer than shiftFor().
std::vector<size_t>    longShiftsFor(size_t frames);

// One of the three properties checked before a response is transformed.
enum class Property { Homogeneity, TimeInvariance, Superposition };
// In the order they are checked: the first failure names the defect.
const std::vector<Property>&             allProperties();
const char*                              propertyName(Property property);
// The excitation of the check, (frame, amplitude), and what a linear time-invariant
// program answers to it given its response h to the unit impulse.
std::vector<std::pair<size_t, double>>   propertyTaps(Property property, size_t shift);
Samples                                  propertyExpected(Property property, const Samples& h, size_t shift);
// What the check found false, at for the frame of the unit impulse, and what usually
// explains it.
std::string                              propertyViolation(Property property, size_t at, size_t shift);
const char*                              propertyUsualCause(Property property);

// ---------------------------------------------------------------- --time

// The block that came closest to its deadline.
struct WorstBlock {
    size_t frame   = 0;
    size_t frames  = 0;
    double seconds = 0.0;
};

// The cost of the compute calls of one render, or of several added up.
struct Timing {
    double               sampleRate = 0.0;
    size_t               frames     = 0;
    size_t               blocks     = 0;
    double               computeSeconds = 0.0;
    Optional<WorstBlock> worst;

    // The duration of what was computed; how many times faster than real time; the time
    // a host leaves a block of that many frames.
    double           audioSeconds() const { return double(frames) / sampleRate; }
    double           realtimeFactor() const { return audioSeconds() / computeSeconds; }
    double           budgetSeconds(size_t count) const { return double(count) / sampleRate; }
    // The worst block's time against its own budget.
    Optional<double> worstBudgetFraction() const;
    // Adds another render of the same program: the next point of a sweep.
    void             absorb(const Timing& other);
};

// The compute times of the passes of one render (--time --repeat N): one run's time
// is the cost and noise that only adds, so the least is the estimate, and the spread
// says how much to trust it.
struct Passes {
    size_t count  = 0;
    double min    = 0.0;
    double median = 0.0;  // the mean of the two middle times for an even count
    double max    = 0.0;

    // (max - min) / min
    double spread() const { return (max - min) / min; }
    // The passes of these timings, and the index of the fastest, the first of two equal
    // ones; nothing when there are none.
    static Optional<Passes> of(const std::vector<Timing>& timings, size_t& fastest);
};

// Accumulates the blocks of a render. The worst block is measured against its own
// budget: a block of one frame that takes as long as one of sixty-four is closer to
// its deadline. The first of two equally bad blocks is kept.
class BlockTimer {
   public:
    // A timer for a program running at this rate.
    explicit BlockTimer(double sampleRate);
    void   record(size_t frame, size_t frames, double seconds);
    Timing finish() const { return fTiming; }

   private:
    Timing fTiming;
    double fWorstFraction;
};

#endif
