/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// What needs no DSP: the text of numbers, JSON, audio files, analysis.

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

#include "../analysis.h"
#include "../audio.h"
#include "../bands.h"
#include "../bs1770.h"
#include "../clicks.h"
#include "../json.h"
#include "../limit.h"
#include "../modulation.h"
#include "../noise.h"
#include "../pitch.h"
#include "../roughness.h"
#include "../sharpness.h"
#include "../text.h"

static int gFailures = 0;

// Compares two texts, and two numbers within a tolerance.
static void same(const std::string& got, const std::string& expected, const char* what)
{
    if (got != expected) {
        printf("FAIL %s: got `%s`, expected `%s`\n", what, got.c_str(), expected.c_str());
        gFailures++;
    }
}

// tolerance 0 is equality, which an infinity also satisfies.
static void near(double got, double expected, double tolerance, const char* what)
{
    if (!(got == expected || fabs(got - expected) <= tolerance)) {
        printf("FAIL %s: got %.17g, expected %.17g\n", what, got, expected);
        gFailures++;
    }
}

// The text of numbers: every form a script reads.
static void numbers()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    same(roundTrip(1.0), "1.0", "integer");
    same(roundTrip(0.0), "0.0", "zero");
    same(roundTrip(-0.0), "-0.0", "negative zero");
    same(roundTrip(0.1), "0.1", "decimal");
    same(roundTrip(0.0001), "0.0001", "smallest plain");
    same(roundTrip(0.00001), "1e-5", "first exponent");
    same(roundTrip(1.0e-7 / 3.0), "3.3333333333333334e-8", "small keeps its digits");
    same(roundTrip(1e16), "1e16", "large");
    same(roundTrip(123456789.0), "123456789.0", "large plain");
    same(roundTrip(nan), "NaN", "nan");
    same(roundTrip(-inf), "-inf", "inf");
    same(roundTrip(0.001f), "0.001", "a float is printed as a float");
    same(roundTrip(static_cast<double>(0.001f)), "0.0010000000474974513", "and its double as a double");
    same(plainNumber(1e-7), "0.0000001", "plain small");
    same(plainNumber(440.0), "440", "plain integer");
    same(plainNumber(0.7f), "0.7", "plain float");
    same(scientific(2.5e-4), "2.5e-4", "scientific");
    same(scientific(1.0), "1e0", "scientific one");
    same(scientific(2.388789544e-4, 2), "2.39e-4", "scientific decimals");
    same(scientific(0.5, 6), "5.000000e-1", "scientific six decimals");
    same(fixed(0.5, 9), "0.500000000", "fixed");
    same(threeDigits(27.63), "27.6", "three digits");
    same(threeDigits(1523.4), "1523", "three digits, large");
    same(humanSeconds(0.0123), "12.3 ms", "ms");
    same(humanSeconds(41.2e-6), "41.2 us", "us");
    same(csvField("a,b"), "\"a,b\"", "csv");
    // every text parses back to its value
    for (double value : {1.0 / 3.0, M_PI, -2.5e-300, 6.02e23, 5e-324, 1.7976931348623157e308}) {
        if (strtod(roundTrip(value).c_str(), nullptr) != value) {
            printf("FAIL round trip of %.17g\n", value);
            gFailures++;
        }
    }
}

// Keys sorted, numbers as a JSON reader expects, a NaN as null.
static void json()
{
    Json object = Json::object().set("b", 0.5).set("a", 1).set("c", Json::array().push(1e-6).push(NAN)).set("d", "x\"");
    same(object.pretty(), "{\n  \"a\": 1,\n  \"b\": 0.5,\n  \"c\": [\n    1e-6,\n    null\n  ],\n  \"d\": \"x\\\"\"\n}",
         "json");
    same(Json(1.0).pretty(), "1.0", "json float");
    same(Json(0.00001).pretty(), "0.00001", "json small plain");
    same(Json(1e16).pretty(), "1e16", "json large");
}

// What SampleWriter writes, read back by readChannels, independent code: bit for bit.
static void audio()
{
    for (const char* name : {"out/t.npy", "out/t.wav"}) {
        for (bool wide : {true, false}) {
            std::vector<double> frame = {1.0 / 3.0, -0.25};
            {
                SampleWriter writer(name, 2, 3, wide, 48000);
                for (int i = 0; i < 3; i++) {
                    writer.push(frame);
                }
                writer.finish();
            }
            AudioFile file     = readChannels(name);
            double    expected = wide ? 1.0 / 3.0 : static_cast<double>(static_cast<float>(1.0 / 3.0));
            near(file.channels[0][2], expected, 0.0, name);
            near(file.channels[1][0], -0.25, 0.0, name);
        }
    }
}

// Each measure against a value known from its definition.
static void analysis()
{
    const double sr = 48000.0;
    std::vector<double> sine(4096), both(8192);
    for (size_t i = 0; i < sine.size(); i++) {
        sine[i] = sin(2.0 * M_PI * 468.75 * double(i) / sr);
    }
    near(dominantFrequency(sine, sr), 468.75, 12.0, "dominant frequency");
    for (size_t i = 0; i < both.size(); i++) {
        double t = double(i) / sr;
        both[i]  = sin(2.0 * M_PI * 1000.0 * t) + 0.001 * sin(2.0 * M_PI * 1531.0 * t);
    }
    near(sfdrDb(both, sr, 1000.0), 60.0, 2.0, "sfdr of a planted spur");

    std::vector<double> decay(1200);
    for (size_t n = 0; n < decay.size(); n++) {
        decay[n] = pow(0.5, double(n));
    }
    // H = 1 / (1 - a exp(-jw)), which is 1 / 1.5 at half the sample rate
    FreqPoint point = frequencyResponse(decay, 44100.0, {22050.0})[0];
    near(point.magnitudeDb, 20.0 * log10(1.0 / 1.5), 1e-12, "transform of a geometric response");

    std::vector<double> hz = FreqGrid::parse("4:100:800", 44100.0).frequencies();
    near(hz[1], 200.0, 0.0, "log grid");

    Samples a, b;
    a.channels = {{1.0, 1.0, 1.001, 1.0, 1.5}};
    b.channels = {{1.0, 1.0, 1.0, 1.0, 1.0}};
    a.start = b.start = 10;
    Comparison comparison = compare(a, b, Tolerance(), nullptr);
    same(str(comparison.firstBeyond().value.second.frame), "12", "first differing frame");
    same(str(*comparison.channels[0].second.maxAbsAt), "14", "largest difference");

    // the same largest difference, on one sample of 100 and on all of them
    std::vector<double> ones(100, 1.0), click = ones, gain(100, 1.5);
    click[40]  = 1.5;
    a.channels = {click, gain, gain};
    b.channels = {ones, ones, std::vector<double>(100, 0.0)};
    comparison = compare(a, b, Tolerance(), nullptr);
    near(comparison.channels[0].second.maxRel, 0.5, 1e-15, "peak of a click");
    near(comparison.channels[1].second.maxRel, 0.5, 1e-15, "peak of a wrong gain");
    near(comparison.channels[0].second.rmsRel, 0.05, 1e-15, "RMS of a click");
    near(comparison.channels[1].second.rmsRel, 0.5, 1e-15, "RMS of a wrong gain");
    same(std::isinf(comparison.channels[2].second.rmsRel) ? "inf" : "finite", "inf", "RMS against silence");
}

// ---------------------------------------------------------------- BS.1770
// The minimum-requirements test signals of EBU Tech 3341 and 3342 (2023), synthesized:
// "stereo" is two equal outputs at weight 1, a level in dBFS is the peak of each
// channel's sine.

static const double kSr = 48000.0;

// Seconds and level of a segment; NAN for silence.
struct Segment {
    double seconds;
    double dbfs;
};

// Segments of a 1 kHz sine, phase continuous across segments.
static std::vector<double> tones(const std::vector<Segment>& segments, double sr)
{
    std::vector<double> x;
    for (const Segment& segment : segments) {
        size_t n     = size_t(round(segment.seconds * sr));
        double a     = std::isnan(segment.dbfs) ? 0.0 : pow(10.0, segment.dbfs / 20.0);
        size_t start = x.size();
        for (size_t i = start; i < start + n; i++) {
            x.push_back(a * sin(2.0 * M_PI * 1000.0 * double(i) / sr));
        }
    }
    return x;
}

static Channels stereo(const std::vector<double>& x)
{
    return Channels{x, x};
}

static std::vector<double> power(const std::vector<double>& x, double sr)
{
    return bs1770::weightedPower(stereo(x), sr, {1.0, 1.0});
}

static double momentary(const std::vector<double>& p, double sr)
{
    return bs1770::maxSliding(p, bs1770::kBlockSteps * bs1770::stepSamples(sr));
}

static double shortTerm(const std::vector<double>& p, double sr)
{
    return bs1770::maxSliding(p, bs1770::kShortTermSteps * bs1770::stepSamples(sr));
}

// A stereo sine at fs / divisor, amplitude of full scale, starting phase in degrees, 1 s
// with 10 ms fades (Tech 3341 cases 15 to 19).
static Channels peakedSine(double divisor, double amplitude, double degrees)
{
    size_t              n    = size_t(kSr);
    size_t              fade = size_t(0.01 * kSr);
    std::vector<double> x(n);
    for (size_t i = 0; i < n; i++) {
        double ramp  = std::min(double(std::min(i, n - 1 - i)) / double(fade), 1.0);
        double phase = 2.0 * M_PI * double(i) / divisor + degrees * M_PI / 180.0;
        x[i]         = ramp * amplitude * sin(phase);
    }
    return stereo(x);
}

// Tech 3341 cases 20 to 23: at 4 fs, a fs/6 sine at 0.5 holding one period of a fs/4 sine
// at 1.0, continuous in phase on both sides; low-passed and decimated to fs at offset.
static Channels burst(size_t offset)
{
    const size_t        up   = 4;
    double              rate = kSr * double(up);
    size_t              side = size_t(0.2 * rate) / 24 * 24;
    std::vector<double> x;
    for (size_t i = 0; i < side; i++) {
        x.push_back(0.5 * sin(2.0 * M_PI * double(i) / 24.0));
    }
    for (size_t i = 0; i < 16; i++) {
        x.push_back(sin(2.0 * M_PI * double(i) / 16.0));
    }
    for (size_t i = 0; i < side; i++) {
        x.push_back(0.5 * sin(2.0 * M_PI * double(i) / 24.0));
    }
    size_t fade = size_t(0.01 * rate), n = x.size();
    for (size_t i = 0; i < n; i++) {
        x[i] *= std::min(double(std::min(i, n - 1 - i)) / double(fade), 1.0);
    }
    // anti-aliasing low-pass at fs/2: Blackman-windowed sinc, 511 taps
    const size_t        taps   = 511;
    double              centre = double(taps / 2);
    std::vector<double> h(taps);
    for (size_t i = 0; i < taps; i++) {
        double k    = double(i);
        double t    = M_PI * (k - centre) / double(up);
        double sinc = t == 0.0 ? 1.0 : sin(t) / t;
        double w    = 0.42 - 0.5 * cos(2.0 * M_PI * k / double(taps - 1)) + 0.08 * cos(4.0 * M_PI * k / double(taps - 1));
        h[i]        = sinc * w / double(up);
    }
    std::vector<double> down;
    for (size_t q = offset; q < n; q += up) {
        double acc = 0.0;
        for (size_t k = 0; k < taps; k++) {
            if (q + taps / 2 >= k && q + taps / 2 - k < n) {
                acc += h[k] * x[q + taps / 2 - k];
            }
        }
        down.push_back(acc);
    }
    return stereo(down);
}

static void bs1770Tests()
{
    char what[160];
    // the 48 kHz coefficients are the published ones
    bs1770::KWeighting k(48000.0);
    near(k.shelf.b[0], 1.53512485958697, 1e-12, "shelf b0");
    near(k.shelf.b[1], -2.69169618940638, 1e-12, "shelf b1");
    near(k.shelf.b[2], 1.19839281085285, 1e-12, "shelf b2");
    near(k.shelf.a[1], -1.69065929318241, 1e-12, "shelf a1");
    near(k.shelf.a[2], 0.73248077421585, 1e-12, "shelf a2");
    near(k.highpass.a[1], -1.99004745483398, 1e-12, "high-pass a1");
    near(k.highpass.a[2], 0.99007225036621, 1e-12, "high-pass a2");

    // Tech 3341 cases 1 and 2 at every rate
    for (double sr : {32000.0, 44100.0, 48000.0, 88200.0, 96000.0}) {
        for (double level : {-23.0, -33.0}) {
            std::vector<double> p = power(tones({{20.0, level}}, sr), sr);
            snprintf(what, sizeof(what), "3341 cases 1-2, %g dBFS at %g Hz", level, sr);
            near(bs1770::integrated(p, sr), level, 0.1, what);
            near(momentary(p, sr), level, 0.1, what);
            near(shortTerm(p, sr), level, 0.1, what);
        }
    }
    // cases 3 to 5: the gates
    std::vector<std::vector<Segment>> gated = {
        {{10.0, -36.0}, {60.0, -23.0}, {10.0, -36.0}},
        {{10.0, -72.0}, {10.0, -36.0}, {60.0, -23.0}, {10.0, -36.0}, {10.0, -72.0}},
        {{20.0, -26.0}, {20.1, -20.0}, {20.0, -26.0}},
    };
    for (size_t i = 0; i < gated.size(); i++) {
        snprintf(what, sizeof(what), "3341 case %zu", i + 3);
        near(bs1770::integrated(power(tones(gated[i], kSr), kSr), kSr), -23.0, 0.1, what);
    }
    // case 6: the surrounds weighted, L, R, C, Ls, Rs
    Channels five;
    for (double level : {-28.0, -28.0, -24.0, -30.0, -30.0}) {
        five.push_back(tones({{20.0, level}}, kSr));
    }
    near(bs1770::integrated(bs1770::weightedPower(five, kSr, {1.0, 1.0, 1.0, 1.41, 1.41}), kSr), -23.0, 0.1,
         "3341 case 6");
    // cases 9 and 12: short-term and momentary constant
    std::vector<Segment> nine, twelve;
    for (int i = 0; i < 5; i++) {
        nine.push_back({1.34, -20.0});
        nine.push_back({1.66, -30.0});
    }
    for (int i = 0; i < 25; i++) {
        twelve.push_back({0.18, -20.0});
        twelve.push_back({0.22, -30.0});
    }
    near(shortTerm(power(tones(nine, kSr), kSr), kSr), -23.0, 0.1, "3341 case 9");
    near(momentary(power(tones(twelve, kSr), kSr), kSr), -23.0, 0.1, "3341 case 12");
    // cases 10 and 13: the largest at any offset
    for (int i = 0; i < 20; i++) {
        snprintf(what, sizeof(what), "3341 case 10, i = %d", i);
        near(shortTerm(power(tones({{i * 0.15, NAN}, {3.0, -23.0}, {1.0, NAN}}, kSr), kSr), kSr), -23.0, 0.1, what);
        snprintf(what, sizeof(what), "3341 case 13, i = %d", i);
        near(momentary(power(tones({{i * 0.02, NAN}, {0.4, -23.0}, {1.0, NAN}}, kSr), kSr), kSr), -23.0, 0.1, what);
    }
    // below the absolute gate, no integrated loudness; ungated, the momentary reads it
    std::vector<double> quiet = power(tones({{5.0, -80.0}}, kSr), kSr);
    near(bs1770::integrated(quiet, kSr), -INFINITY, 0.0, "integrated below the gate");
    near(momentary(quiet, kSr), -80.0, 0.1, "momentary below the gate");
    // silence and short windows
    std::vector<double> silence(48000, 0.0);
    near(bs1770::integrated(silence, kSr), -INFINITY, 0.0, "silent integrated");
    near(momentary(silence, kSr), -INFINITY, 0.0, "silent momentary");
    if (!std::isnan(bs1770::loudnessRange(silence, kSr))) {
        printf("FAIL silent lra is not NaN\n");
        gFailures++;
    }
    near(shortTerm(silence, kSr), -INFINITY, 0.0, "window shorter than 3 s");
    // the running sum matches a direct one after a loud passage
    std::vector<double> loud(30000, 1.0);
    for (int i = 0; i < 50000; i++) {
        loud.push_back(1e-10 * (1.0 + double(i % 7)));
    }
    std::vector<double> tail(loud.end() - 40000, loud.end());
    size_t              len    = 19200;
    double              direct = 0.0;
    for (size_t start = 0; start + len <= tail.size(); start++) {
        double sum = 0.0;
        for (size_t i = start; i < start + len; i++) {
            sum += tail[i];
        }
        direct = std::max(direct, sum);
    }
    near(bs1770::maxSliding(tail, len), bs1770::lufsOf(direct / double(len)), 1e-9, "running sum after a loud passage");

    // Tech 3342 cases 1 to 4
    std::vector<std::pair<std::vector<Segment>, double>> lra = {
        {{{20.0, -20.0}, {20.0, -30.0}}, 10.0},
        {{{20.0, -20.0}, {20.0, -15.0}}, 5.0},
        {{{20.0, -40.0}, {20.0, -20.0}}, 20.0},
        {{{20.0, -50.0}, {20.0, -35.0}, {20.0, -20.0}, {20.0, -35.0}, {20.0, -50.0}}, 15.0},
    };
    for (size_t i = 0; i < lra.size(); i++) {
        snprintf(what, sizeof(what), "3342 case %zu", i + 1);
        near(bs1770::loudnessRange(power(tones(lra[i].first, kSr), kSr), kSr), lra[i].second, 1.0, what);
    }

    // the percentiles by nearest rank, 1-based round((n - 1) p / 100 + 1) as the MATLAB
    // reference of Tech 3342: 40 steps of a rising level give 11 short-term values, all
    // distinct and within the gates, and (11 - 1) 95 / 100 = 9.5 rounds up to the last
    {
        size_t              step = bs1770::stepSamples(kSr);
        std::vector<double> ramp;
        for (size_t k = 0; k < 40; k++) {
            ramp.insert(ramp.end(), step, pow(10.0, (-30.0 + 0.5 * double(k)) / 10.0));
        }
        std::vector<double> levels;
        size_t              window = bs1770::kShortTermSteps * step;
        for (size_t start = 0; start + window <= ramp.size(); start += step) {
            double sum = 0.0;
            for (size_t i = start; i < start + window; i++) {
                sum += ramp[i];
            }
            levels.push_back(bs1770::lufsOf(sum / double(window)));
        }
        same(str(levels.size()), "11", "short-term values of the ramp");
        near(bs1770::loudnessRange(ramp, kSr), levels[10] - levels[1], 1e-9, "3342 percentiles by nearest rank");
    }

    // Tech 3341 cases 15 to 19, true peak; tolerance +0.2 / -0.4 dB
    struct Peaked {
        double divisor, amplitude, degrees, expected;
    };
    std::vector<Peaked> peaked = {
        {4.0, 0.5, 0.0, -6.0}, {4.0, 0.5, 45.0, -6.0}, {6.0, 0.5, 60.0, -6.0}, {8.0, 0.5, 67.5, -6.0}, {4.0, 1.41, 45.0, 3.0}};
    for (size_t i = 0; i < peaked.size(); i++) {
        snprintf(what, sizeof(what), "3341 case %zu", i + 15);
        const Peaked& c = peaked[i];
        near(bs1770::truePeak(peakedSine(c.divisor, c.amplitude, c.degrees), kSr), c.expected - 0.1, 0.3, what);
    }
    // cases 20 to 23, between samples
    for (size_t offset = 0; offset < 4; offset++) {
        snprintf(what, sizeof(what), "3341 case %zu", offset + 20);
        near(bs1770::truePeak(burst(offset), kSr), -0.1, 0.3, what);
    }
    // a window cut mid-signal does not ring: zero padding would read about -19.25 dBTP
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        std::vector<double> x;
        for (size_t i = 100; i < size_t(sr); i++) {
            x.push_back(0.1 * sin(2.0 * M_PI * 1000.0 * double(i) / sr));
        }
        snprintf(what, sizeof(what), "cut sine at %g Hz", sr);
        near(bs1770::truePeak({x}, sr), -20.0, 0.02, what);
    }
    // too short for any interpolated point: the sample peak
    Channels five05 = {std::vector<double>(5, 0.5)};
    near(bs1770::truePeak(five05, kSr), bs1770::samplePeak(five05), 0.0, "short window");
    near(bs1770::truePeak({std::vector<double>()}, kSr), -INFINITY, 0.0, "empty window");
    // never below the sample peak; above 192 kHz, no oversampling
    Channels x = peakedSine(4.0, 0.5, 45.0);
    if (!(bs1770::truePeak(x, kSr) >= bs1770::samplePeak(x))) {
        printf("FAIL true peak below sample peak\n");
        gFailures++;
    }
    near(bs1770::samplePeak(x), 20.0 * log10(0.5 * sqrt(0.5)), 1e-9, "sample peak");
    near(bs1770::truePeak(x, 192000.0), bs1770::samplePeak(x), 0.0, "no oversampling at 192 kHz");
}

// The BS.1770 descriptors through --describe: names, weights, refusals.
static void loudnessDescriptors()
{
    const double sr = 32000.0;  // 400 ms is 12800 frames
    std::vector<Descriptor> list = parseDescriptors("lufs,lufs-momentary,lufs-short,lra,sample-peak,true-peak");
    std::vector<std::string> names;
    for (const Descriptor& descriptor : list) {
        names.push_back(descriptor.name());
    }
    same(join(names, ","), "lufs,lufs-momentary,lufs-short,lra,sample-peak,true-peak", "loudness names");
    auto refused = [](const std::function<void()>& run, const char* what) {
        try {
            run();
        } catch (const Failure&) {
            return;
        }
        printf("FAIL not refused: %s\n", what);
        gFailures++;
    };
    refused([]() { parseDescriptors("lufs:3"); }, "lufs:3");
    refused([]() { parseDescriptors("lufs,lufs"); }, "lufs twice");

    // two equal outputs are 3 dB louder than one, and the mid would cancel x and -x
    std::vector<double> x(32000), opposite(32000);
    for (size_t i = 0; i < x.size(); i++) {
        x[i]        = 0.1 * sin(2.0 * M_PI * 1000.0 * double(i) / sr);
        opposite[i] = -x[i];
    }
    DescribeSettings        settings;
    std::vector<Descriptor> lufs  = parseDescriptors("lufs");
    double                  both  = describe({x, x}, sr, lufs, settings, {})[0];
    double                  alone = describe({x}, sr, lufs, settings, {})[0];
    near(both - alone, 10.0 * log10(2.0), 1e-9, "two equal outputs");
    near(describe({x, opposite}, sr, lufs, settings, {})[0], both, 1e-9, "opposite outputs");
    DescribeSettings first;
    first.weights = std::vector<double>{1.0, 0.0};
    checkDescriptors(lufs, first, 2, 32000, sr);
    near(describe({x, x}, sr, lufs, first, {})[0], alone, 1e-12, "weights 1,0");

    // what loudness cannot measure
    DescribeSettings s;
    auto             with = [](std::vector<double> weights) {
        DescribeSettings settings;
        settings.weights = weights;
        return settings;
    };
    refused([&]() { checkDescriptors(lufs, s, 2, 12000, sr); }, "lufs under 400 ms");
    checkDescriptors(lufs, s, 2, 12800, sr);
    refused([&]() { checkDescriptors(parseDescriptors("lufs-short"), s, 2, 32000, sr); }, "lufs-short under 3 s");
    checkDescriptors(parseDescriptors("lra"), s, 2, 96000, sr);
    refused([&]() { checkDescriptors(lufs, s, 4, 32000, sr); }, "4 outputs without weights");
    checkDescriptors(parseDescriptors("sample-peak"), s, 6, 32000, sr);
    checkDescriptors(lufs, with({1.0, 1.0, 1.0, 1.41}), 4, 32000, sr);
    refused([&]() { checkDescriptors(lufs, with({1.0}), 2, 32000, sr); }, "weight count");
    refused([&]() { checkDescriptors(lufs, with({1.0, -1.0}), 2, 32000, sr); }, "negative weight");
    refused([&]() { checkDescriptors(lufs, with({0.0, 0.0}), 2, 32000, sr); }, "zero weights");
    refused([&]() { checkDescriptors(lufs, with({1.0, NAN}), 2, 32000, sr); }, "NaN weight");
    refused([&]() { checkDescriptors(parseDescriptors("true-peak"), with({1.0, 1.0}), 2, 32000, sr); },
            "weights without a loudness");
    refused([&]() { checkDescriptors(lufs, s, 1, 32000, 3000.0); }, "shelf above Nyquist");
}

// The test signals of roughness and sharpness: a level is that of an RMS of 1 = 94 dB SPL.
static const double kSpl = psychoacoustics::kDefaultSpl;

// x brought to db dB SPL.
static std::vector<double> at(std::vector<double> x, double db)
{
    double sum = 0.0;
    for (double v : x) sum += v * v;
    double gain = pow(10.0, (db - kSpl) / 20.0) / sqrt(sum / double(x.size()));
    for (double& v : x) v *= gain;
    return x;
}

// A tone modulated in amplitude: 1 + depth sin at fm Hz.
static std::vector<double> am(double sr, double seconds, double fc, double fm, double depth, double db)
{
    std::vector<double> x(size_t(round(seconds * sr)));
    for (size_t i = 0; i < x.size(); i++) {
        double t = 2.0 * M_PI * double(i) / sr;
        x[i]     = sin(fc * t) * (1.0 + depth * sin(fm * t));
    }
    return at(x, db);
}

static double asper(const std::vector<double>& x, double sr = kSr)
{
    return roughness(x.data(), x.size(), sr, kSpl);
}

// Whether lo <= got <= hi.
static void between(double got, double lo, double hi, const char* what)
{
    if (!(lo <= got && got <= hi)) {
        printf("FAIL %s: got %.17g, expected %g to %g\n", what, got, lo, hi);
        gFailures++;
    }
}

// The model of Daniel & Weber (1997) against published values.
static void roughnessTests()
{
    // the unit, at every rate
    for (double sr : {32000.0, 44100.0, 48000.0, 96000.0}) {
        near(asper(am(sr, 0.2, 1000.0, 70.0, 1.0, 60.0), sr), 1.0, 0.005, "reference tone, asper");
    }
    // steady sines
    struct Sine {
        double hz, db;
    };
    for (const Sine& s : std::vector<Sine>{{50.0, 80.0}, {100.0, 70.0}, {440.0, 74.0}, {1003.7, 60.0}, {6000.0, 90.0}}) {
        between(asper(am(kSr, 0.2, s.hz, 0.0, 0.0, s.db)), 0.0, 0.005, "a steady sine, asper");
    }
    // slower than 15 Hz the ear follows the beats, much faster it hears three tones
    between(asper(am(kSr, 0.2, 1000.0, 4.0, 1.0, 60.0)), 0.0, 0.005, "modulated at 4 Hz, asper");
    between(asper(am(kSr, 0.2, 1000.0, 500.0, 1.0, 60.0)), 0.0, 0.005, "modulated at 500 Hz, asper");
    // Fastl & Zwicker, figure 11.2: carrier, modulation, asper measured, and how far the model is
    struct Measured {
        double fc, fm, asper, within;
    };
    for (const Measured& m : std::vector<Measured>{{125.0, 40.0, 0.33, 0.12},
                                                   {250.0, 40.0, 0.48, 0.12},
                                                   {500.0, 50.0, 0.67, 0.12},
                                                   {1000.0, 30.0, 0.43, 0.12},
                                                   {1000.0, 50.0, 0.85, 0.12},
                                                   {1000.0, 100.0, 0.75, 0.12},
                                                   {8000.0, 70.0, 0.44, 0.12},
                                                   {2000.0, 70.0, 0.84, 0.2},
                                                   {4000.0, 100.0, 0.49, 0.2}}) {
        near(asper(am(kSr, 0.2, m.fc, m.fm, 1.0, 60.0)), m.asper, m.within, "measured roughness");
    }
    // Daniel & Weber, figure 5, at 70 dB: 1.36 m^1.6; the smallest difference heard is 17 %
    for (double depth : {0.25, 0.5, 1.0}) {
        near(asper(am(kSr, 0.2, 1000.0, 70.0, depth, 70.0)), 1.36 * pow(depth, 1.6), 0.17, "depth of modulation");
    }
    // two compilers' last digits: a channel moved by rounding alone must not count
    for (double fm : {4.0, 30.0, 70.0}) {
        std::vector<double> x = am(kSr, 0.2, 1000.0, fm, 1.0, 60.0), rounded = x;
        for (size_t i = 0; i < x.size(); i++) rounded[i] *= 1.0 + 1e-14 * double((i * i) % 17);
        near(asper(x) / asper(rounded), 1.0, 1e-8, "last digits of the samples");
    }
    // nothing audible, and less than a frame
    if (!std::isnan(asper(std::vector<double>(9600))) || !std::isnan(asper(am(kSr, 0.2, 1000.0, 0.0, 0.0, -5.0))) ||
        !std::isnan(asper(am(kSr, 0.19, 1000.0, 70.0, 1.0, 60.0)))) {
        printf("FAIL roughness of what is not heard is not NaN\n");
        gFailures++;
    }
}

// Loudness and sharpness of a flat band, from its spectrum: what a long measure of the noise
// tends to.
struct FlatBand {
    double sone, acum;

    FlatBand(double from, double to, double db)
    {
        psychoacoustics::Spectrum spectrum;
        spectrum.binHz = 1.0;
        spectrum.first = 20;
        spectrum.re.assign(19981, 0.0);
        spectrum.im.assign(19981, 0.0);
        static const ThirdOctaves filters(spectrum);
        double                    power = pow(10.0, db / 10.0) * psychoacoustics::kNoiseBandwidth / (to - from);
        for (size_t hz = size_t(from); hz < size_t(to); hz++) spectrum.re[hz - 20] = sqrt(power);
        SpecificLoudness specific(filters.levels(spectrum));
        sone = specific.total;
        acum = SpecificLoudness::acum(specific.weightedMoment(), specific.total);
    }
};

// The sharpness of a flat band brought to 4 sone, as DIN 45692 asks, within 4 % of its value.
static void din45692(double from, double to, double expected)
{
    double low = 30.0, high = 90.0;
    for (int i = 0; i < 12; i++) {
        double middle = (low + high) / 2.0;
        (FlatBand(from, to, middle).sone < 4.0 ? low : high) = middle;
    }
    near(FlatBand(from, to, low).acum / expected, 1.0, 0.04, "a sound of DIN 45692");
}

static void sharpnessTests()
{
    // the definition of the sone: 1 at 40 dB, doubled every 10 dB
    near(FlatBand(1000.0, 1001.0, 40.0).sone, 1.0, 0.05, "1 kHz at 40 dB, sone");
    near(FlatBand(1000.0, 1001.0, 60.0).sone, 4.0, 0.2, "1 kHz at 60 dB, sone");
    near(FlatBand(1000.0, 1001.0, 80.0).sone, 16.0, 0.8, "1 kHz at 80 dB, sone");
    // tables A.2 and A.3: the critical bands from 2 to 23 Bark, then the bands from the centre
    // of each to 10 kHz
    const std::vector<double> edges = {200,  300,  400,  510,  630,  770,  920,  1080, 1270, 1480,  1720,
                                       2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000};
    const std::vector<double> narrow = {0.38, 0.49, 0.60, 0.71, 0.82, 0.93, 1.00, 1.13, 1.26, 1.35, 1.49,
                                        1.64, 1.78, 2.06, 2.40, 2.82, 3.48, 4.43, 5.52, 6.81, 8.55};
    const std::vector<double> centres = {250,  350,  450,  570,  700,  840,  1000, 1170, 1370, 1600,
                                         1850, 2150, 2500, 2900, 3400, 4000, 4800, 5800, 7000, 8500};
    const std::vector<double> wide    = {2.70, 2.74, 2.78, 2.85, 2.91, 2.96, 3.05, 3.12, 3.20, 3.30,
                                         3.42, 3.53, 3.69, 3.89, 4.12, 4.49, 5.04, 5.69, 6.47, 7.46};
    for (size_t i = 0; i < narrow.size(); i++) din45692(edges[i], edges[i + 1], narrow[i]);
    for (size_t i = 0; i < wide.size(); i++) din45692(centres[i], 10000.0, wide[i]);
    // a tone, at every rate; the silence after it does not count
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        std::vector<double> x     = am(sr, 0.4, 1000.0, 0.0, 0.0, 60.0);
        double              alone = sharpness(x.data(), x.size(), sr, kSpl);
        near(alone, 1.0, 0.02, "1 kHz, acum");
        size_t n = x.size();
        x.resize(3 * n);
        near(sharpness(x.data(), x.size(), sr, kSpl) / alone, 1.0, 0.02, "silence after a tone");
        if (!std::isnan(sharpness(x.data() + 2 * n, n, sr, kSpl))) {
            printf("FAIL the sharpness of silence is not NaN\n");
            gFailures++;
        }
    }
}

static void psychoacousticDescriptors()
{
    std::vector<Descriptor> list = parseDescriptors("roughness,sharpness:0.1..0.4");
    same(list[0].name() + "," + list[1].name(), "roughness,sharpness:0.1..0.4", "psychoacoustic names");
    // the level they hear is that of the samples plus --describe-spl
    std::vector<double> x = am(kSr, 0.4, 1000.0, 70.0, 1.0, 60.0), louder = at(x, 74.0);
    DescribeSettings    s, lower;
    lower.spl = 80.0;
    std::vector<double> reference = describe({x}, kSr, list, s, {});
    std::vector<double> shifted   = describe({louder}, kSr, list, lower, {});
    near(reference[0], 1.0, 0.005, "roughness of the reference tone");
    near(shifted[0], reference[0], 1e-9, "--describe-spl and roughness");
    near(shifted[1], reference[1], 1e-9, "--describe-spl and sharpness");
    auto refused = [](const std::function<void()>& run, const std::string& message) {
        try {
            run();
            same("nothing", message, "not refused");
        } catch (const Failure& failure) {
            same(failure.what(), message, "refusal");
        }
    };
    checkDescriptors(parseDescriptors("roughness,sharpness:0..0.2"), lower, 1, 9600, kSr);
    refused([&]() { checkDescriptors(parseDescriptors("roughness"), s, 1, 9599, kSr); },
            "`roughness` covers 9599 samples, fewer than one frame of 0.2 s (9600)");
    refused([&]() { checkDescriptors(parseDescriptors("sharpness:0.1..0.2"), s, 1, 9600, kSr); },
            "`sharpness:0.1..0.2` covers 4800 samples, fewer than one frame of 0.2 s (9600)");
    refused([&]() { checkDescriptors(parseDescriptors("loudness"), lower, 1, 9600, kSr); },
            "--describe-spl is the level `roughness` and `sharpness` are heard at; neither is asked");
}

static double cents(double value)
{
    return exp2(value / 1200.0);
}

// A band-limited tone of up to 20 harmonics, its frequency given at each second.
static std::vector<double> tone(const std::function<double(double)>& hz, double seconds, double sr)
{
    std::vector<double> x(size_t(seconds * sr));
    double              phase = 0.0;
    for (size_t i = 0; i < x.size(); i++) {
        double f = hz(double(i) / sr);
        phase    = fmod(phase + f / sr, 1.0);
        for (int k = 1; k <= 20 && double(k) * f < 0.45 * sr; k++) {
            x[i] += 0.2 * sin(2.0 * M_PI * double(k) * phase) / double(k);
        }
    }
    return x;
}

static std::vector<double> whiteNoise(size_t size)
{
    std::vector<double> x(size);
    uint32_t            state = 12345;
    for (double& value : x) {
        state = state * 1103515245u + 12345u;
        value = double(state) / 4294967295.0 * 2.0 - 1.0;
    }
    return x;
}

static std::vector<pitch::Frame> against(const std::vector<double>& x, double hz, double sr = kSr)
{
    return pitch::track(x.data(), std::vector<double>(x.size(), hz).data(), x.size(), sr);
}

static void nan(double got, const char* what)
{
    if (!std::isnan(got)) {
        printf("FAIL %s: got %.17g, expected NaN\n", what, got);
        gFailures++;
    }
}

static double power(const std::vector<double>& x)
{
    double sum = 0.0;
    for (double value : x) {
        sum += value * value;
    }
    return sum / double(x.size());
}

// The pitch played against the one asked, on sounds of known pitch.
static void pitchTests()
{
    for (double sr : {44100.0, 48000.0, 192000.0}) {
        for (double hz : {41.2, 110.0, 440.0, 1760.0, 4186.0}) {
            for (double off : {-94.0, -10.0, 0.0, 3.0, 60.0}) {
                std::vector<pitch::Frame> frames =
                    against(tone([&](double) { return hz * cents(off); }, 0.2, sr), hz, sr);
                near(pitch::cents(frames), off, 2.0, "a detuned tone, cents");
                // the parabola reads a dip of few samples a little high
                between(pitch::clarity(frames), sr / hz < 30.0 ? 0.95 : 0.99, 1.0, "its clarity");
            }
        }
    }
    auto steady = [](double hz, double seconds) { return tone([hz](double) { return hz; }, seconds, kSr); };
    near(pitch::cents(against(steady(440.0, 0.2), 220.0)), 1200.0, 2.0, "an octave above");
    nan(pitch::cents(against(steady(110.0, 0.2), 220.0)), "an octave below");

    std::vector<double> noise = whiteNoise(24000);
    nan(pitch::cents(against(noise, 440.0)), "the pitch of noise");
    between(pitch::clarity(against(noise, 440.0)), 0.0, 0.4, "the clarity of noise");
    for (double level : {0.0, 0.5}) {
        // a constant is a silence, not a period
        nan(pitch::cents(against(std::vector<double>(24000, level), 440.0)), "the pitch of silence");
        nan(pitch::clarity(against(std::vector<double>(24000, level), 440.0)), "the clarity of silence");
    }

    // clarity is the share of what repeats
    std::vector<double> x = steady(440.0, 0.5);
    for (double below : {5.0, 10.0, 20.0}) {
        double              ratio = pow(10.0, below / 10.0), gain = sqrt(power(x) / power(noise) / ratio);
        std::vector<double> mixed(x);
        for (size_t i = 0; i < x.size(); i++) {
            mixed[i] += gain * noise[i];
        }
        near(pitch::clarity(against(mixed, 440.0)), 1.0 - 1.0 / (1.0 + ratio), 0.03, "a tone in noise");
    }

    // two notes are not mixed, and what asks no pitch is not followed
    auto                asked = [](double t) { return t < 0.3 ? 220.0 : 330.0; };
    std::vector<double> two = tone(asked, 0.6, kSr), want(two.size());
    for (size_t i = 0; i < want.size(); i++) {
        want[i] = asked(double(i) / kSr);
    }
    for (const pitch::Frame& frame : pitch::track(two.data(), want.data(), two.size(), kSr)) {
        near(frame.cents, 0.0, 2.0, "a change of the pitch asked, cents");
        between(frame.clarity, 0.99, 1.0, "a change of the pitch asked, clarity");
    }
    near(double(against(two, 0.0).size()), 0.0, 0.0, "no pitch asked");
    near(double(pitch::shortest({0.0, std::nan("")}, kSr).has), 0.0, 0.0, "the shortest stretch of no pitch");
    for (double hz : {41.2, 440.0, 4186.0}) {
        std::vector<double> window = steady(hz, 0.2);
        window.resize(*pitch::shortest({hz}, kSr));
        near(double(against(window, hz).size()), 1.0, 0.0, "the shortest stretch");
        window.pop_back();
        near(double(against(window, hz).size()), 0.0, 0.0, "one sample less");
    }
}

// n samples of a function of the time.
static std::vector<double> made(size_t n, const std::function<double(double)>& f)
{
    std::vector<double> x(n);
    for (size_t i = 0; i < n; i++) {
        x[i] = f(double(i) / kSr);
    }
    return x;
}

// Third-octave levels and decays, on tones, a noise and falls made to measure.
static void bandTests()
{
    const std::vector<double>& names = bands::nominal();
    near(double(bands::usual().size()), 21, 0, "the usual bands");
    near(bands::usual().front() + bands::usual().back(), 10100, 0, "from 100 Hz to 10 kHz");
    for (size_t k = 0; k + 1 < names.size(); k++) {
        near(bands::edges(names[k]).second / bands::edges(names[k + 1]).first, 1.0, 1e-12, "the bands touch");
    }
    auto level = [](const std::vector<double>& x, double hz) {
        return 10.0 * log10(bands::power(x.data(), x.size(), kSr, hz));
    };
    for (size_t k : {4, 7, 17, 29}) {
        double              middle = sqrt(bands::edges(names[k]).first * bands::edges(names[k]).second);
        std::vector<double> x      = made(72000, [&](double t) { return sin(2.0 * M_PI * middle * t); });
        near(level(x, names[k]), -3.0103, 0.02, "a tone in its band");
        between(level(x, names[k - 1]), -400.0, -25.0, "the next band");
        between(level(x, names[k - 2]), -400.0, -60.0, "the one after");
    }
    std::vector<double> noise = whiteNoise(480000);
    for (double hz : {100.0, 1000.0, 10000.0}) {
        double wide = bands::edges(hz).second - bands::edges(hz).first;
        near(level(noise, hz), 10.0 * log10(power(noise) * wide / (kSr / 2.0)), 4.0 / sqrt(wide) + 0.05,
             "white noise in a band");
    }
    for (double seconds : {0.3, 1.0, 2.0}) {
        std::vector<double> x = whiteNoise(size_t(1.5 * seconds * kSr));
        for (size_t i = 0; i < x.size(); i++) {
            x[i] *= pow(10.0, -3.0 * double(i) / kSr / seconds);
        }
        near(bands::t60(x.data(), x.size(), kSr, 480) / seconds, 1.0, 0.03, "a decay");
        nan(bands::t60(x.data(), x.size() / 2, kSr, 480), "a decay cut short");
    }
    // two bands of one sound, each with its own time
    std::vector<double> x = made(96000, [](double t) {
        return sin(2.0 * M_PI * 250.0 * t) * pow(10.0, -2.0 * t) + sin(2.0 * M_PI * 4000.0 * t) * pow(10.0, -7.5 * t);
    });
    for (const auto& one : {std::make_pair(250.0, 1.5), std::make_pair(4000.0, 0.4)}) {
        std::vector<double> band = bands::filter(x.data(), x.size(), kSr, one.first);
        near(bands::t60(band.data(), band.size(), kSr, 480) / one.second, 1.0, 0.02, "the decay of a band");
    }
    nan(bands::t60(std::vector<double>(48000, 0.0).data(), 48000, kSr, 480), "the decay of a silence");
}

// Clicks: none in what repeats, in a noise or in a fade; a cut and a step where they are.
static void clickTests()
{
    auto click = [](const std::vector<double>& x, double& db) {
        std::vector<double> ratios = clicks::track({x}, kSr);
        db                         = clicks::largest(ratios.data(), ratios.size());
        Optional<size_t> place     = clicks::place(ratios.data(), ratios.size());
        return place ? double(*place) : -1.0;
    };
    double db;
    auto   sine = [](double t) { return 0.5 * sin(2.0 * M_PI * 440.0 * t); };
    near(click(made(48000, sine), db), -1, 0, "no click in a sine");
    between(db, -1.0, 1.0, "the largest jump of a sine");
    near(click(made(48000, [](double t) { return fmod(110.0 * t, 1.0) - 0.5; }), db), -1, 0, "none in a sawtooth");
    near(click(whiteNoise(48000), db), -1, 0, "none in a noise");
    near(click(std::vector<double>(48000, 0.0), db), -1, 0, "none in a silence");
    near(db, -std::numeric_limits<double>::infinity(), 0, "the jumps of a silence");
    near(click(made(48000, [&](double t) { return sine(t) * std::min(std::max((0.4 - t) / 0.01, 0.0), 1.0); }), db),
         -1, 0, "none in a fade of 10 ms");
    near(click(made(48000, [&](double t) { return t < 0.4004 ? sine(t) : 0.0; }), db), 19219, 2, "a cut");
    between(db, 40.0, 60.0, "how sharp the cut is");
    near(click(made(48000, [](double t) { return t < 0.4 ? 0.1 : 0.2; }), db), 19200, 2, "a step");
    near(db, 80.0, 0.1, "0.1 against 1e-5");

    // one output is enough, and two clicks within 50 ms hide one another
    std::vector<double> quiet = made(48000, sine), clicked = quiet;
    clicked[20000] += 0.2;
    std::vector<double> ratios = clicks::track({quiet, clicked}, kSr);
    near(double(*clicks::place(ratios.data(), ratios.size())), 20000, 0, "a click of the second output");
    clicked[21000] += 0.2;
    near(click(clicked, db), -1, 0, "two clicks close to one another");
}

// The noise beside the partials: none in a tone, all of a noise, what is mixed in between.
static void noiseTests()
{
    auto share = [](const std::vector<double>& x, double hz) {
        std::vector<double> asked(x.size(), hz);
        noise::Noise        found = *noise::split(x.data(), asked.data(), x.size(), kSr, Optional<double>());
        return 10.0 * log10(found.noise / found.whole);
    };
    std::vector<double> white = whiteNoise(96000);
    for (double hz : {41.2, 196.0, 440.0, 1760.0, 4186.0}) {
        for (double off : {0.0, 37.0, -80.0}) {
            between(share(tone([&](double) { return hz * cents(off); }, 1.0, kSr), hz), -400.0, -75.0, "a tone alone");
        }
        between(share(white, hz), -0.5, 0.0, "a noise alone");
    }
    for (double hz : {55.0, 440.0, 1760.0}) {
        std::vector<double> x = tone([&](double) { return hz; }, 2.0, kSr);
        for (double below : {10.0, 20.0, 40.0, 60.0}) {
            double              ratio = pow(10.0, below / 10.0), gain = sqrt(power(x) / power(white) / ratio);
            std::vector<double> mixed(x), added(x.size());
            for (size_t i = 0; i < x.size(); i++) {
                added[i] = gain * white[i];
                mixed[i] += added[i];
            }
            near(share(mixed, hz), -10.0 * log10(1.0 + ratio), 0.6, "a noise under a tone");
            if (hz == 440.0 && below == 20.0) {
                std::vector<double> asked(x.size(), hz);
                for (double band : {1000.0, 5000.0}) {
                    noise::Noise found = *noise::split(mixed.data(), asked.data(), x.size(), kSr, band);
                    near(10.0 * log10(found.noise / bands::power(added.data(), added.size(), kSr, band)), 0.0, 0.8,
                         "the noise of a band");
                }
            }
        }
    }
    // a small change of the pitch asked: the partials are at the one played
    std::vector<double> x = tone([](double) { return 220.0 * cents(45.0); }, 1.0, kSr), asked(x.size(), 220.0);
    std::fill(asked.begin() + 24000, asked.end(), 220.0 * cents(45.0));
    noise::Noise found = *noise::split(x.data(), asked.data(), x.size(), kSr, Optional<double>());
    between(found.noise / found.whole, 0.0, 1e-7, "a change of the pitch asked");
    // and one too low for what is left hides none after it
    std::fill(asked.begin(), asked.end(), 220.0);
    std::fill(asked.begin(), asked.begin() + 30000, 25.0);
    found = *noise::split(x.data() + 18000, asked.data() + 18000, 30000, kSr, Optional<double>());
    between(found.noise / found.whole, 0.0, 1e-7, "a low pitch before a higher one");
    std::fill(asked.begin(), asked.end(), 0.0);
    near(double(noise::split(x.data(), asked.data(), x.size(), kSr, Optional<double>()).has), 0, 0, "no pitch asked");
}

// Vibratos and tremolos of known depth and rate.
static void modulationTests()
{
    auto swing = [](double rate, double t) { return sin(2.0 * M_PI * rate * t + 0.7); };
    for (double hz : {110.0, 440.0, 1760.0}) {
        std::vector<double> asked(96000, hz);
        for (const auto& one : {std::make_pair(1.3, 10.0), std::make_pair(5.5, 30.0), std::make_pair(15.0, 20.0)}) {
            // a glide under it is not a vibrato
            std::vector<double> x = tone(
                [&](double t) { return hz * cents(8.0 * t + one.second * swing(one.first, t)); }, 2.0, kSr);
            modulation::Modulation got = modulation::vibrato(x.data(), asked.data(), x.size(), kSr);
            near(got.rate, one.first, 0.05, "the rate of a vibrato");
            near(got.depth / one.second, 1.0, 0.05, "its depth");
        }
    }
    // a low note smooths a fast one away: next to nothing is left, and it is not made up
    std::vector<double> low(96000, 41.2);
    auto lowVibrato = [&](double rate) {
        std::vector<double> x = tone([&](double t) { return 41.2 * cents(20.0 * swing(rate, t)); }, 2.0, kSr);
        return modulation::vibrato(x.data(), low.data(), x.size(), kSr);
    };
    near(lowVibrato(8.0).depth, 20.0, 0.6, "the vibrato of a low note");
    near(lowVibrato(8.0).rate, 8.0, 0.05, "its rate");
    between(lowVibrato(19.0).depth, 0.0, 1.0, "one that a window smooths away");
    nan(lowVibrato(19.0).rate, "its rate");
    for (const auto& one : {std::make_pair(1.3, 0.5), std::make_pair(5.5, 0.1), std::make_pair(19.0, 0.2)}) {
        std::vector<double> x = tone([](double) { return 440.0; }, 2.0, kSr);
        for (size_t i = 0; i < x.size(); i++) {
            // under a decay of 10 dB/s
            double t = double(i) / kSr;
            x[i] *= (1.0 + one.second * swing(one.first, t)) * pow(10.0, -0.5 * t);
        }
        double                 m     = one.second;
        double                 depth = 40.0 / log(10.0) * (1.0 - sqrt(1.0 - m * m)) / m;
        modulation::Modulation got   = modulation::tremolo(x.data(), x.size(), kSr);
        near(got.rate, one.first, 0.05, "the rate of a tremolo");
        near(got.depth / depth, 1.0, 0.05, "its depth");
    }
    std::vector<double> steady = tone([](double) { return 220.0; }, 1.0, kSr), asked(48000, 220.0);
    nan(modulation::vibrato(steady.data(), asked.data(), 48000, kSr).rate, "a steady pitch");
    nan(modulation::tremolo(steady.data(), 48000, kSr).rate, "a steady level");
    std::vector<double> silence(48000, 0.0);
    nan(modulation::vibrato(whiteNoise(48000).data(), asked.data(), 48000, kSr).depth, "the vibrato of a noise");
    nan(modulation::vibrato(silence.data(), asked.data(), 48000, kSr).depth, "the vibrato of a silence");
    nan(modulation::tremolo(silence.data(), 48000, kSr).depth, "the tremolo of a silence");
}

// Their names, what they are refused, and a click in time.
static void bandedDescriptors()
{
    std::vector<std::string> names;
    for (const Descriptor& one :
         parseDescriptors("band:31.5,band:1000:0..1,t60,t60:0..1,t60:500,t60:500:0..1,click-at:0.1..0.2,noise,"
                          "noise-band:12500,vibrato-rate:0..1,tremolo")) {
        names.push_back(one.name());
    }
    same(join(names, ","),
         "band:31.5,band:1000:0..1,t60,t60:0..1,t60:500,t60:500:0..1,click-at:0.1..0.2,noise,noise-band:12500,"
         "vibrato-rate:0..1,tremolo",
         "the names");
    std::vector<Descriptor> all = parseDescriptors("t60-bands:0..1");
    near(double(all.size()), 21, 0, "a descriptor per band");
    same(all.front().name() + " " + all.back().name(), "t60:100:0..1 t60:10000:0..1", "the first and the last");
    auto refused = [](const std::string& list, size_t window, double sr) {
        try {
            checkDescriptors(parseDescriptors(list), DescribeSettings(), 1, window, sr);
            same("nothing", "a refusal", list.c_str());
        } catch (const Failure&) {
        }
    };
    for (const char* list : {"band", "band:0..1", "band:1050", "band:1000:", "t60:1000:2", "t60:inf", "noise-band",
                             "noise:1000", "bands:1000", "bands,band:1000", "click:0.1"}) {
        refused(list, 480000, 48000.0);
    }
    refused("band:16000", 96000, 32000.0);
    refused("band:100", 4096, 48000.0);
    refused("tremolo:0..0.5", 48000, 48000.0);
    refused("t60:0..0.05", 48000, 48000.0);
    refused("click", 4799, 48000.0);
    refused("vibrato:0..2", 48000, 48000.0);

    std::vector<double> x = made(48000, [](double t) { return 0.5 * sin(2.0 * M_PI * 440.0 * t); });
    x[15000] += 0.1;
    x[40000] += 0.3;
    std::vector<Descriptor> list  = parseDescriptors("click-at,click-at:0.1..0.5");
    std::vector<double>     whole = describe({x}, kSr, list, DescribeSettings(), {});
    near(whole[0], 40000.0 / kSr, 0, "the largest click");
    near(whole[1], 15000.0 / kSr, 0, "that of a stretch");
    std::vector<Optional<double>> every = follow({x}, kSr, list, DescribeSettings(), {}, 0.25)[0].values;
    nan(*every[0], "no click in a stretch");
    near(*every[1], 15000.0 / kSr, 0, "the first click");
    near(*every[3], 40000.0 / kSr, 0, "the second");
    list  = parseDescriptors("noise");
    nan(describe({std::vector<double>(48000, 0.5)}, kSr, list, DescribeSettings(), std::vector<double>(48000, 440.0))[0],
        "the noise of a constant");
}

// --describe-every: which samples a stretch reads, its extremes, what is refused.
static void followedDescriptors()
{
    const double     sr = 32000.0;
    DescribeSettings s;
    near(double(stretches(32000, 0.05, sr)), 20, 0, "stretches of 1 s");
    near(double(stretches(31999, 0.05, sr)), 19, 0, "one sample less");
    near(double(stretches(44100, 0.1, 44100.0)), 10, 0, "stretches at 44.1 kHz");
    near(double(stretches(100, 0.05, sr)), 0, 0, "no whole stretch");
    near(double(stretches(33600, 0.1, 48000.0)), 7, 0, "0.7 / 0.1 is 6.999...");

    std::vector<double> x(32000);
    for (size_t i = 0; i < x.size(); i++) {
        x[i] = sin(double(i) * double(i) * 1e-5);
    }
    auto read  = [&](const std::string& list, double every) {
        return follow({x}, sr, parseDescriptors(list), s, {}, every)[0].values;
    };
    auto alone = [&](size_t from, size_t to) {
        return describe({std::vector<double>(x.begin() + from, x.begin() + to)}, sr, parseDescriptors("centroid"), s,
                        {})[0];
    };
    // 0.1 s is more than a transform, 0.01 s less: 2048 samples around it, within the
    // window, or within the descriptor's own stretch
    std::vector<Optional<double>> longer = read("centroid", 0.1), shorter = read("centroid", 0.01),
                                  inside = read("centroid:0.2..0.4", 0.01);
    for (size_t k = 0; k < 10; k++) {
        near(*longer[k], alone(k * 3200, (k + 1) * 3200), 0.0, "a stretch read alone");
    }
    near(*shorter[0], alone(0, 2048), 0.0, "the first short stretch");
    near(*shorter[50], alone(16000 - 864, 16000 + 1184), 0.0, "a short stretch");
    near(*shorter[99], alone(32000 - 2048, 32000), 0.0, "the last short stretch");
    near(*inside[20], alone(6400, 8448), 0.0, "the first of A..B");
    near(*inside[39], alone(12800 - 2048, 12800), 0.0, "the last of A..B");
    near(double(inside[19].has) + double(inside[40].has), 0.0, 0.0, "outside A..B");

    // 440 Hz, 60 cents flat and half as loud from 0.4 to 0.5 s
    double phase = 0.0;
    for (size_t i = 0; i < x.size(); i++) {
        bool low = i >= 12800 && i < 16000;
        phase += 440.0 * (low ? cents(-60.0) : 1.0) / sr;
        x[i] = sin(2.0 * M_PI * phase) * (low ? 0.25 : 0.5);
    }
    std::vector<Followed> all = follow({x}, sr, parseDescriptors("pitch,loudness,attack"), s,
                                       std::vector<double>(x.size(), 440.0), 0.05);
    near(double(all.size()), 2.0, 0.0, "attack is not followed");
    std::pair<size_t, double> least, most;
    all[0].extremes(least, most);
    near(double(least.first), 8.0, 0.0, "when it is flat");
    near(least.second, -60.0, 1.0, "how flat");
    all[1].extremes(least, most);
    near(double(least.first), 8.0, 0.0, "when it is soft");
    near(most.second - least.second, 6.0206, 0.1, "how soft");

    Followed     f;
    const double none = std::nan(""), silent = -std::numeric_limits<double>::infinity();
    f.values = {Optional<double>(), none, 2.0, -1.0, 2.0};
    f.extremes(least, most);
    near(double(least.first * 10 + most.first), 32.0, 0.0, "where the extremes are");
    near(double(f.missing()), 1.0, 0.0, "stretches without a value");
    f.values = {1.0 + 1e-12, 1.0, 1.0 + 2e-12};
    f.extremes(least, most);
    near(double(least.first + most.first), 0.0, 0.0, "extremes that rounding tells apart");
    f.values = {-3.0, silent, silent};
    f.extremes(least, most);
    near(double(least.first * 10 + most.first), 10.0, 0.0, "a silence is the smallest");
    f.values = {Optional<double>(), none};
    near(double(f.extremes(least, most)), 0.0, 0.0, "no extremes");

    auto refused = [](const std::function<void()>& run, const char* what) {
        try {
            run();
            same("nothing", "a refusal", what);
        } catch (const Failure&) {
        }
    };
    checkEvery(parseDescriptors("loudness,attack"), 0.05, 32000, sr);
    const std::vector<std::pair<const char*, double>> cases = {{"attack,decay,lufs,true-peak", 0.05},
                                                               {"loudness", 0.0},
                                                               {"loudness", none},
                                                               {"loudness", 1e-6},
                                                               {"loudness", 1.5},
                                                               {"centroid:0.21..0.29", 0.1}};
    for (const auto& one : cases) {
        refused([&]() { checkEvery(parseDescriptors(one.first), one.second, 32000, sr); }, one.first);
    }
    std::vector<Descriptor> pitch = parseDescriptors("pitch:0.1..0.15");
    // 0.1..0.15 s is 3200..4800; what is asked before and after it does not count
    checkPitch(pitch, {{0, 32000, 440.0}}, 32000, sr);
    checkPitch(pitch, {{0, 3200, 41.0}, {3200, 4800, 440.0}, {4800, 32000, 41.0}}, 32000, sr);
    refused([&]() { checkPitch(pitch, {{0, 4000, 440.0}, {4000, 32000, 41.0}}, 32000, sr); },
            "a pitch too low for its stretch");
    refused([&]() { checkPitch(pitch, {{0, 3200, 440.0}, {4800, 32000, 440.0}}, 32000, sr); },
            "no pitch asked in its stretch");
    refused([&]() { checkPitch(pitch, {{0, 32000, 0.0}, {0, 32000, 1.0}}, 32000, sr); }, "no pitch that is followed");
    refused([&]() { checkPitch(pitch, {}, 32000, sr); }, "no pitch asked");
}

// Each group counts its failures; the exit status is the verdict.
// The delays of the time-invariance checks.
static void linearityShifts()
{
    auto text = [](const std::vector<size_t>& v) {
        std::string s;
        for (size_t x : v) s += (s.empty() ? "" : ",") + std::to_string(x);
        return s;
    };
    same(text(longShiftsFor(48000)), "11380,19819", "long shifts of 48000 frames");
    same(text(longShiftsFor(4096)), "971,1691", "long shifts of 4096 frames");
    same(text(longShiftsFor(160)), "66", "long shifts of 160 frames");
    same(text(longShiftsFor(16)), "6", "long shifts of 16 frames");
    same(text(longShiftsFor(4)), "", "long shifts of 4 frames");
    for (size_t frames : {4, 16, 100, 1000, 15000}) {
        for (size_t shift : longShiftsFor(frames)) {
            if (!(shift > shiftFor(frames) && shift < frames / 2)) {
                printf("FAIL long shift %zu of %zu frames\n", shift, frames);
                gFailures++;
            }
        }
    }
}

// The passes of --time --repeat: the fastest is kept, the first of two equal ones.
static void passes()
{
    auto pass = [](size_t frame, double seconds) {
        BlockTimer timer(1000.0);
        timer.record(frame, 100, seconds);
        return timer.finish();
    };
    size_t           fastest = 99;
    Optional<Passes> three   = Passes::of({pass(0, 600e-6), pass(1, 400e-6), pass(2, 900e-6)}, fastest);
    near(double(fastest), 1, 0, "fastest of three passes");
    near(three.value.median, 600e-6, 1e-15, "median of three passes");
    near(three.value.spread(), 1.25, 1e-9, "spread of three passes");
    Optional<Passes> four = Passes::of({pass(0, 500e-6), pass(1, 300e-6), pass(2, 300e-6), pass(3, 700e-6)}, fastest);
    near(double(fastest), 1, 0, "a tie keeps the first pass");
    near(four.value.median, 400e-6, 1e-15, "median of four passes");
    if (Passes::of({}, fastest)) {
        printf("FAIL no pass has passes\n");
        gFailures++;
    }
}

// The watchdog of --timeout: it acts at its limit, unless it is destroyed first.
static void watchdog()
{
    std::promise<void> acted;
    {
        Watchdog dog(std::chrono::milliseconds(20), [&acted]() { acted.set_value(); });
        bool     ready = acted.get_future().wait_for(std::chrono::seconds(60)) == std::future_status::ready;
        near(double(ready), 1.0, 0.0, "a watchdog acts at its limit");
    }

    // disarmed, its thread ends at once: the destructor joins it
    std::atomic<bool> done(false);
    auto              started = std::chrono::steady_clock::now();
    {
        Watchdog dog(std::chrono::hours(1), [&done]() { done = true; });
    }
    near(double(done), 0.0, 0.0, "a disarmed watchdog does not act");
    near(double(std::chrono::steady_clock::now() - started < std::chrono::seconds(60)), 1.0, 0.0,
         "a disarmed watchdog ends");

    // an action that has started is waited for
    std::promise<void> acting;
    {
        Watchdog dog(std::chrono::nanoseconds(0), [&acting, &done]() {
            acting.set_value();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            done = true;
        });
        acting.get_future().wait();
    }
    near(double(done), 1.0, 0.0, "disarming waits for an action that has started");
}

int main()
{
    numbers();
    json();
    audio();
    analysis();
    passes();
    watchdog();
    linearityShifts();
    bs1770Tests();
    loudnessDescriptors();
    roughnessTests();
    sharpnessTests();
    psychoacousticDescriptors();
    pitchTests();
    bandTests();
    clickTests();
    noiseTests();
    modulationTests();
    bandedDescriptors();
    followedDescriptors();
    printf(gFailures == 0 ? "unit: all passed\n" : "unit: %d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
