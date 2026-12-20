/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// What needs no DSP: the text of numbers, JSON, audio files, analysis.

#include <cmath>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "../analysis.h"
#include "../audio.h"
#include "../bs1770.h"
#include "../json.h"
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
    double                  both  = describe({x, x}, sr, lufs, settings)[0];
    double                  alone = describe({x}, sr, lufs, settings)[0];
    near(both - alone, 10.0 * log10(2.0), 1e-9, "two equal outputs");
    near(describe({x, opposite}, sr, lufs, settings)[0], both, 1e-9, "opposite outputs");
    DescribeSettings first;
    first.weights = std::vector<double>{1.0, 0.0};
    checkDescriptors(lufs, first, 2, 32000, sr);
    near(describe({x, x}, sr, lufs, first)[0], alone, 1e-12, "weights 1,0");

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

int main()
{
    numbers();
    json();
    audio();
    analysis();
    passes();
    linearityShifts();
    bs1770Tests();
    loudnessDescriptors();
    printf(gFailures == 0 ? "unit: all passed\n" : "unit: %d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
