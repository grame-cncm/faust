/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "analysis.h"
#include "bands.h"
#include "bs1770.h"
#include "clicks.h"
#include "modulation.h"
#include "noise.h"
#include "pitch.h"
#include "psychoacoustics.h"
#include "roughness.h"
#include "sharpness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

// What a descriptor without a value, and a silent reference, are worth.
static const double kNaN      = std::numeric_limits<double>::quiet_NaN();
static const double kInfinity = std::numeric_limits<double>::infinity();
static const double kTau      = 6.283185307179586476925286766559;

// ---------------------------------------------------------------- comparison

// Equality of bits tells -0.0 from 0.0, and NaN equals itself.
static uint64_t bitsOf(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// Only a disagreement beyond the tolerance counts.
bool Comparison::agrees() const
{
    for (const auto& channel : channels) {
        if (channel.second.firstBeyond) {
            return false;
        }
    }
    return true;
}

bool Comparison::identical() const
{
    for (const auto& channel : channels) {
        if (!channel.second.identical) {
            return false;
        }
    }
    return true;
}

Optional<std::pair<size_t, Disagreement>> Comparison::firstBeyond() const
{
    Optional<std::pair<size_t, Disagreement>> best;
    for (const auto& channel : channels) {
        if (!channel.second.firstBeyond) {
            continue;
        }
        const Disagreement& d = *channel.second.firstBeyond;
        if (!best || d.frame < best.value.second.frame ||
            (d.frame == best.value.second.frame && channel.first < best.value.first)) {
            best = std::make_pair(channel.first, d);
        }
    }
    return best;
}

// A difference over what it is relative to: zero without a difference, infinite
// against silence.
static double relativeTo(double difference, double reference)
{
    return difference == 0.0 ? 0.0 : (reference > 0.0 ? difference / reference : kInfinity);
}

// One output. The tolerance is relative to the reference's peak over its finite samples.
// The peak says whether a sample is wrong, the RMS how much of the sound is: one click
// and a filter slightly off can have the same maxRel.
static ChannelDiff compareChannel(const std::vector<double>& a, const std::vector<double>& b, size_t start,
                                  const Tolerance& tolerance)
{
    double peak = 0.0;
    for (double v : b) {
        if (std::isfinite(v)) {
            peak = std::max(peak, fabs(v));
        }
    }
    double      limit = tolerance.abs + tolerance.rel * peak;
    bool        exact = tolerance.abs == 0.0 && tolerance.rel == 0.0;
    ChannelDiff diff;
    double      error = 0.0, energy = 0.0;
    for (size_t k = 0; k < a.size(); k++) {
        double value = a[k], reference = b[k];
        if (std::isfinite(value) && std::isfinite(reference)) {
            error += (value - reference) * (value - reference);
            energy += reference * reference;
        }
        if (bitsOf(value) == bitsOf(reference)) {
            continue;
        }
        diff.identical  = false;
        double distance = fabs(value - reference);
        if (distance > diff.maxAbs) {
            diff.maxAbs   = distance;
            diff.maxAbsAt = start + k;
        }
        // The bits already differ: exact mode must reject signed-zero
        // differences too, and a non-finite sample requires identical bits.
        bool beyond = exact || !std::isfinite(value) || !std::isfinite(reference) || distance > limit;
        if (beyond && !diff.firstBeyond) {
            Disagreement d;
            d.frame          = start + k;
            d.value          = value;
            d.reference      = reference;
            diff.firstBeyond = d;
        }
    }
    diff.maxRel = relativeTo(diff.maxAbs, peak);
    diff.rmsRel = relativeTo(std::sqrt(error), std::sqrt(energy));
    return diff;
}

// See analysis.h.
Comparison compare(const Samples& render, const Samples& reference, const Tolerance& tolerance,
                   const std::vector<size_t>* outputs)
{
    if (render.channels.size() != reference.channels.size()) {
        throw Failure("the render has " + str(render.channels.size()) + " output(s) and the reference " +
                      str(reference.channels.size()));
    }
    if (render.frames() != reference.frames()) {
        throw Failure("the render's window holds " + str(render.frames()) + " frames and the reference " +
                      str(reference.frames()));
    }
    if (render.start != reference.start) {
        throw Failure("the render's window starts at frame " + str(render.start) + " and the reference's at " +
                      str(reference.start));
    }
    std::vector<size_t> all;
    for (size_t ch = 0; ch < render.channels.size(); ch++) {
        all.push_back(ch);
    }
    Comparison comparison;
    for (size_t ch : (outputs != nullptr ? *outputs : all)) {
        if (ch >= render.channels.size()) {
            throw Failure("output " + str(ch) + " does not exist: the renders have " +
                          str(render.channels.size()) + " output(s)");
        }
        comparison.channels.push_back(
            std::make_pair(ch, compareChannel(render.channels[ch], reference.channels[ch], render.start, tolerance)));
    }
    return comparison;
}

// ---------------------------------------------------------------- reductions

// The name on the command line and in the column headers.
const char* reductionName(Reduction reduction)
{
    switch (reduction) {
        case Reduction::Rms:
            return "rms";
        case Reduction::Peak:
            return "peak";
        case Reduction::Energy:
            return "energy";
        case Reduction::Dc:
            return "dc";
        case Reduction::F0:
            return "f0";
        case Reduction::Sfdr:
            return "sfdr";
        default:
            return "thd";
    }
}

// Reads back reductionName().
Reduction parseReduction(const std::string& name)
{
    const Reduction all[] = {Reduction::Rms, Reduction::Peak, Reduction::Energy, Reduction::Dc,
                             Reduction::F0,  Reduction::Sfdr, Reduction::Thd};
    for (Reduction reduction : all) {
        if (name == reductionName(reduction)) {
            return reduction;
        }
    }
    throw Failure("unknown reduction `" + name + "`; expected rms, peak, energy, dc, f0, sfdr or thd");
}

// The smallest power of two at least n.
static size_t nextPowerOfTwo(size_t n)
{
    size_t power = 1;
    while (power < n) {
        power <<= 1;
    }
    return power;
}

// What the radix-2 transform needs.
static bool isPowerOfTwo(size_t n)
{
    return n != 0 && (n & (n - 1)) == 0;
}

// In-place iterative radix-2 FFT: re and im have the same power-of-two length.
void fft(std::vector<double>& re, std::vector<double>& im)
{
    // Bit-reversal permutation.
    size_t n = re.size();
    size_t j = 0;
    for (size_t i = 1; i < n; i++) {
        size_t bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j |= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    // Butterflies, doubling the length; the twiddle factor is updated by recurrence.
    for (size_t len = 2; len <= n; len <<= 1) {
        double angle = -2.0 * M_PI / double(len);
        double wr = cos(angle), wi = sin(angle);
        for (size_t start = 0; start < n; start += len) {
            double cr = 1.0, ci = 0.0;
            for (size_t k = 0; k < len / 2; k++) {
                double ar = re[start + k], ai = im[start + k];
                double br = re[start + k + len / 2], bi = im[start + k + len / 2];
                double tr = br * cr - bi * ci, ti = br * ci + bi * cr;
                re[start + k]           = ar + tr;
                im[start + k]           = ai + ti;
                re[start + k + len / 2] = ar - tr;
                im[start + k + len / 2] = ai - ti;
                double ncr              = cr * wr - ci * wi;
                ci                      = cr * wi + ci * wr;
                cr                      = ncr;
            }
        }
    }
}

// Frequency of the strongest non-DC bin: the signal zero-padded to the next
// power of two, DC excluded because an offset would otherwise always win.
double dominantFrequency(const std::vector<double>& samples, double sampleRate)
{
    if (samples.size() < 2) {
        return 0.0;
    }
    size_t              n = nextPowerOfTwo(samples.size());
    std::vector<double> re(n, 0.0), im(n, 0.0);
    std::copy(samples.begin(), samples.end(), re.begin());
    fft(re, im);
    size_t best    = 1;
    double bestMag = -kInfinity;
    for (size_t k = 1; k < n / 2; k++) {
        double mag = std::fma(re[k], re[k], im[k] * im[k]);
        if (mag > bestMag) {
            bestMag = mag;
            best    = k;
        }
    }
    return double(best) * sampleRate / double(n);
}

// Bins within this of a harmonic are attributed to it: the window's main lobe
// is four bins wide.
static const int64_t kHarmonicGuard = 4;

// A windowed magnitude spectrum, and the bin position of the fundamental.
struct Spectrum {
    std::vector<double> mags;
    double              f0Bin = 0.0;
};

// Blackman-Harris windowed magnitudes, and the fundamental's bin position.
static bool prepareSpectrum(const std::vector<double>& samples, double sampleRate, double f0, Spectrum& spectrum)
{
    if (samples.size() < 8 || sampleRate <= 0.0) {
        return false;
    }
    double f = f0 > 0.0 ? f0 : dominantFrequency(samples, sampleRate);
    if (f <= 0.0) {
        return false;
    }
    // Blackman-Harris 4 terms: its sidelobes are 92 dB down, where the loud fundamental
    // of a rectangular window would bury what these measures look for.
    static const double a[4] = {0.35875, 0.48829, 0.14128, 0.01168};
    size_t              n    = nextPowerOfTwo(samples.size());
    std::vector<double> re(n, 0.0), im(n, 0.0);
    for (size_t i = 0; i < samples.size(); i++) {
        double x = 2.0 * M_PI * double(i) / double(samples.size());
        double w = a[0] - a[1] * cos(x) + a[2] * cos(2.0 * x) - a[3] * cos(3.0 * x);
        re[i]    = samples[i] * w;
    }
    fft(re, im);
    spectrum.mags.resize(n / 2 + 1);
    for (size_t k = 0; k <= n / 2; k++) {
        spectrum.mags[k] = hypot(re[k], im[k]);
    }
    spectrum.f0Bin = f / (sampleRate / double(n));
    return true;
}

// Largest magnitude within the guard band around a bin position.
static double peakNear(const std::vector<double>& mags, double bin)
{
    int64_t center = static_cast<int64_t>(round(bin));
    size_t  lo     = static_cast<size_t>(std::max<int64_t>(center - kHarmonicGuard, 1));
    size_t  hi     = std::min(static_cast<size_t>(center + kHarmonicGuard), mags.size() - 1);
    if (lo > hi) {
        return 0.0;
    }
    double peak = 0.0;
    for (size_t k = lo; k <= hi; k++) {
        peak = std::max(peak, mags[k]);
    }
    return peak;
}

// Whether bin k belongs to the harmonic grid of the fundamental.
static bool onGrid(size_t k, double f0Bin, size_t bins)
{
    if (f0Bin <= 0.0) {
        return false;
    }
    double position = double(k);
    double nearest  = std::max(round(position / f0Bin), 0.0);
    double centre   = nearest * f0Bin;
    return fabs(position - centre) <= double(kHarmonicGuard) && static_cast<size_t>(nearest) <= bins;
}

// Infinite when nothing is off the grid, 0 for a window too short or silent.
double sfdrDb(const std::vector<double>& samples, double sampleRate, double f0)
{
    Spectrum spectrum;
    if (!prepareSpectrum(samples, sampleRate, f0, spectrum)) {
        return 0.0;
    }
    double fundamental = peakNear(spectrum.mags, spectrum.f0Bin);
    if (fundamental <= 0.0) {
        return 0.0;
    }
    double worst = 0.0;
    for (size_t k = 1; k < spectrum.mags.size(); k++) {
        if (!onGrid(k, spectrum.f0Bin, spectrum.mags.size())) {
            worst = std::max(worst, spectrum.mags[k]);
        }
    }
    return worst <= 0.0 ? kInfinity : 20.0 * log10(fundamental / worst);
}

// Minus infinity for a pure tone, 0 for a window too short or silent.
double thdDb(const std::vector<double>& samples, double sampleRate, double f0)
{
    Spectrum spectrum;
    if (!prepareSpectrum(samples, sampleRate, f0, spectrum)) {
        return 0.0;
    }
    double fundamental = peakNear(spectrum.mags, spectrum.f0Bin);
    if (fundamental <= 0.0) {
        return 0.0;
    }
    double energy = 0.0;
    for (double n = 2.0; n * spectrum.f0Bin < double(spectrum.mags.size()); n += 1.0) {
        double m = peakNear(spectrum.mags, n * spectrum.f0Bin);
        energy += m * m;
    }
    return energy <= 0.0 ? -kInfinity : 20.0 * log10(sqrt(energy) / fundamental);
}

// ---------------------------------------------------------------- --describe

// Rounded to whole samples; ranges were checked non-negative.
static size_t secondsToSamples(double seconds, double sr)
{
    return static_cast<size_t>(std::max(round(seconds * sr), 0.0));
}

// The samples [from, to) at this rate.
std::pair<size_t, size_t> DescribeRange::samples(double sr) const
{
    return std::make_pair(secondsToSamples(from, sr), secondsToSamples(to, sr));
}

// A..B, in a descriptor's name.
std::string DescribeRange::text() const
{
    return plainNumber(from) + ".." + plainNumber(to);
}

// The name of a kind, without its parameters.
static const char* kindName(Descriptor::Kind kind)
{
    switch (kind) {
        case Descriptor::Kind::Loudness:
            return "loudness";
        case Descriptor::Kind::Attack:
            return "attack";
        case Descriptor::Kind::Decay:
            return "decay";
        case Descriptor::Kind::Sustain:
            return "sustain";
        case Descriptor::Kind::Centroid:
            return "centroid";
        case Descriptor::Kind::Width:
            return "width";
        case Descriptor::Kind::Roughness:
            return "roughness";
        case Descriptor::Kind::Sharpness:
            return "sharpness";
        case Descriptor::Kind::Pitch:
            return "pitch";
        case Descriptor::Kind::Clarity:
            return "clarity";
        case Descriptor::Kind::Band:
            return "band";
        case Descriptor::Kind::T60:
            return "t60";
        case Descriptor::Kind::Click:
            return "click";
        case Descriptor::Kind::ClickAt:
            return "click-at";
        case Descriptor::Kind::Noise:
            return "noise";
        case Descriptor::Kind::NoiseBand:
            return "noise-band";
        case Descriptor::Kind::Vibrato:
            return "vibrato";
        case Descriptor::Kind::VibratoRate:
            return "vibrato-rate";
        case Descriptor::Kind::Tremolo:
            return "tremolo";
        case Descriptor::Kind::TremoloRate:
            return "tremolo-rate";
        case Descriptor::Kind::Lufs:
            return "lufs";
        case Descriptor::Kind::LufsMomentary:
            return "lufs-momentary";
        case Descriptor::Kind::LufsShort:
            return "lufs-short";
        case Descriptor::Kind::Lra:
            return "lra";
        case Descriptor::Kind::SamplePeak:
            return "sample-peak";
        case Descriptor::Kind::TruePeak:
            break;
    }
    return "true-peak";
}

// decay is always decay:30: one descriptor, one column name.
std::string Descriptor::name() const
{
    std::string text = kindName(kind);
    if (kind == Kind::Decay) {
        text += ":" + plainNumber(db);
    }
    if (band) {
        text += ":" + plainNumber(*band);
    }
    if (range) {
        text += ":" + range.value.text();
    }
    return text;
}

// Two spellings of one descriptor are the same.
bool Descriptor::operator==(const Descriptor& other) const
{
    return name() == other.name();
}

bool Descriptor::isBs1770Loudness() const
{
    return kind == Kind::Lufs || kind == Kind::LufsMomentary || kind == Kind::LufsShort || kind == Kind::Lra;
}

bool Descriptor::isPsychoacoustic() const
{
    return kind == Kind::Roughness || kind == Kind::Sharpness;
}

bool Descriptor::needsPitch() const
{
    return kind == Kind::Pitch || kind == Kind::Clarity || kind == Kind::Noise || kind == Kind::NoiseBand ||
           kind == Kind::Vibrato || kind == Kind::VibratoRate;
}

bool Descriptor::isFollowed() const
{
    return !(kind == Kind::Attack || kind == Kind::Decay || kind == Kind::T60 || kind == Kind::Sustain ||
             kind == Kind::Lufs || kind == Kind::Lra || kind == Kind::TruePeak);
}

// For the messages.
static const char* kAcceptedDescriptors =
    "loudness, attack, decay[:DB], sustain:A..B, centroid[:A..B], width[:A..B], roughness[:A..B], "
    "sharpness[:A..B], pitch[:A..B], clarity[:A..B], band:HZ[:A..B], bands[:A..B], t60[:HZ][:A..B], "
    "t60-bands[:A..B], click[:A..B], click-at[:A..B], noise[:A..B], noise-band:HZ[:A..B], "
    "noise-bands[:A..B], vibrato[:A..B], vibrato-rate[:A..B], tremolo[:A..B], tremolo-rate[:A..B], "
    "lufs, lufs-momentary, lufs-short, lra, sample-peak, true-peak";

// The descriptors that take no parameter, by name.
static const std::vector<std::pair<std::string, Descriptor::Kind>> kPlainDescriptors = {
    {"loudness", Descriptor::Kind::Loudness},
    {"attack", Descriptor::Kind::Attack},
    {"lufs", Descriptor::Kind::Lufs},
    {"lufs-momentary", Descriptor::Kind::LufsMomentary},
    {"lufs-short", Descriptor::Kind::LufsShort},
    {"lra", Descriptor::Kind::Lra},
    {"sample-peak", Descriptor::Kind::SamplePeak},
    {"true-peak", Descriptor::Kind::TruePeak},
};

// The descriptors that take a stretch of the window, or read the whole of it.
static const std::vector<std::pair<std::string, Descriptor::Kind>> kStretchDescriptors = {
    {"centroid", Descriptor::Kind::Centroid},
    {"width", Descriptor::Kind::Width},
    {"roughness", Descriptor::Kind::Roughness},
    {"sharpness", Descriptor::Kind::Sharpness},
    {"pitch", Descriptor::Kind::Pitch},
    {"clarity", Descriptor::Kind::Clarity},
    {"click", Descriptor::Kind::Click},
    {"click-at", Descriptor::Kind::ClickAt},
    {"noise", Descriptor::Kind::Noise},
    {"vibrato", Descriptor::Kind::Vibrato},
    {"vibrato-rate", Descriptor::Kind::VibratoRate},
    {"tremolo", Descriptor::Kind::Tremolo},
    {"tremolo-rate", Descriptor::Kind::TremoloRate},
};

// The names that stand for one descriptor per band of bands::usual().
static const std::vector<std::pair<std::string, Descriptor::Kind>> kBandedDescriptors = {
    {"bands", Descriptor::Kind::Band},
    {"t60-bands", Descriptor::Kind::T60},
    {"noise-bands", Descriptor::Kind::NoiseBand},
};

// A..B in seconds, with 0 <= A < B.
static DescribeRange parseDescribeRange(const std::string& item, const std::string& parameter)
{
    size_t dots = parameter.find("..");
    if (dots == std::string::npos) {
        throw Failure("expected A..B (seconds) in `" + item + "`");
    }
    auto number = [&item](const std::string& text) {
        double value;
        if (!parseDouble(trim(text), value) || !std::isfinite(value)) {
            throw Failure("`" + text + "` is not a number of seconds in `" + item + "`");
        }
        return value;
    };
    DescribeRange range;
    range.from = number(parameter.substr(0, dots));
    range.to   = number(parameter.substr(dots + 2));
    if (!(range.from >= 0.0 && range.from < range.to)) {
        throw Failure("`" + item + "`: the stretch must satisfy 0 <= A < B");
    }
    return range;
}

// HZ, A..B or HZ:A..B, into the band and the stretch of the descriptor.
static void parseBand(const std::string& item, const std::string& parameter, Descriptor& descriptor)
{
    size_t      colon = parameter.find(':');
    std::string hz    = parameter.substr(0, colon);
    if (colon != std::string::npos) {
        descriptor.range = parseDescribeRange(item, parameter.substr(colon + 1));
    } else if (parameter.find("..") != std::string::npos) {
        descriptor.range = parseDescribeRange(item, parameter);
        return;
    }
    const std::vector<double>& all = bands::nominal();
    double                     band;
    if (!parseDouble(trim(hz), band) || std::find(all.begin(), all.end(), band) == all.end()) {
        std::vector<std::string> names;
        for (double one : all) {
            names.push_back(plainNumber(one));
        }
        throw Failure("`" + hz + "` is not a third-octave band in `" + item + "`; they are " + join(names, ", ") +
                      " (Hz)");
    }
    descriptor.band = band;
}

// One item of the list: a name, and after a colon its parameter.
static Descriptor parseDescriptor(const std::string& item)
{
    size_t      colon        = item.find(':');
    bool        hasParameter = colon != std::string::npos;
    std::string name         = item.substr(0, colon);
    std::string parameter    = hasParameter ? item.substr(colon + 1) : "";
    Descriptor  descriptor;
    for (const auto& plain : kPlainDescriptors) {
        if (plain.first == name) {
            if (hasParameter) {
                throw Failure("`" + name + "` takes no parameter, got `" + item + "`");
            }
            descriptor.kind = plain.second;
            return descriptor;
        }
    }
    for (const auto& stretch : kStretchDescriptors) {
        if (stretch.first == name) {
            descriptor.kind = stretch.second;
            if (hasParameter) {
                descriptor.range = parseDescribeRange(item, parameter);
            }
            return descriptor;
        }
    }
    if (name == "decay") {
        descriptor.kind = Descriptor::Kind::Decay;
        if (hasParameter) {
            if (!parseDouble(parameter, descriptor.db)) {
                throw Failure("`" + parameter + "` is not a number of dB in `" + item + "`");
            }
            if (!(std::isfinite(descriptor.db) && descriptor.db > 0.0)) {
                throw Failure("`" + item + "`: the fall must be a positive number of dB");
            }
        }
    } else if (name == "sustain") {
        if (!hasParameter) {
            throw Failure(
                "`sustain` needs the stretch it measures, in seconds from the window's start: `sustain:A..B`");
        }
        descriptor.kind  = Descriptor::Kind::Sustain;
        descriptor.range = parseDescribeRange(item, parameter);
    } else if (name == "t60") {
        descriptor.kind = Descriptor::Kind::T60;
        if (hasParameter) {
            parseBand(item, parameter, descriptor);
        }
    } else if (name == "band" || name == "noise-band") {
        descriptor.kind = name == "band" ? Descriptor::Kind::Band : Descriptor::Kind::NoiseBand;
        if (hasParameter) {
            parseBand(item, parameter, descriptor);
        }
        if (!descriptor.band) {
            throw Failure("`" + name + "` needs the third-octave band it reads, in Hz: `" + name + ":1000`, or `" +
                          name + "s` for those from 100 Hz to 10 kHz");
        }
    } else {
        throw Failure("unknown descriptor `" + item + "`; expected " + kAcceptedDescriptors);
    }
    return descriptor;
}

// Items separated by commas; none may be empty, or given twice.
std::vector<Descriptor> parseDescriptors(const std::string& text)
{
    std::vector<Descriptor> list;
    for (const std::string& raw : split(text, ',')) {
        std::string item = trim(raw);
        if (item.empty()) {
            throw Failure("empty descriptor in `" + text + "`; expected " + kAcceptedDescriptors);
        }
        std::vector<Descriptor> descriptors;
        size_t                  colon = item.find(':');
        for (const auto& banded : kBandedDescriptors) {
            if (banded.first != item.substr(0, colon)) {
                continue;
            }
            Descriptor descriptor;
            descriptor.kind = banded.second;
            if (colon != std::string::npos) {
                descriptor.range = parseDescribeRange(item, item.substr(colon + 1));
            }
            for (double hz : bands::usual()) {
                descriptor.band = hz;
                descriptors.push_back(descriptor);
            }
        }
        if (descriptors.empty()) {
            descriptors.push_back(parseDescriptor(item));
        }
        for (const Descriptor& descriptor : descriptors) {
            if (std::find(list.begin(), list.end(), descriptor) != list.end()) {
                throw Failure("`" + descriptor.name() + "` is given twice in `" + text + "`");
            }
            list.push_back(descriptor);
        }
    }
    return list;
}

// The envelope frames lying wholly within the samples [from, to).
static std::pair<size_t, size_t> framesWithin(size_t from, size_t to, size_t hop)
{
    return std::make_pair((from + hop - 1) / hop, to / hop);
}

// The BS.1770 part of checkDescriptors(): a window shorter than a block (400 ms, or 3 s
// for lufs-short and lra), a sample rate at or below twice the K-weighting shelf, more
// than 3 outputs without weights, weights that are not one finite non-negative number per
// output with one positive, weights without a BS.1770 loudness.
static void checkLoudness(const std::vector<Descriptor>& descriptors, const DescribeSettings& settings,
                          size_t outputs, size_t window, double sr)
{
    std::vector<Descriptor> loudness;
    for (const Descriptor& descriptor : descriptors) {
        if (descriptor.isBs1770Loudness()) {
            loudness.push_back(descriptor);
        }
    }
    if (loudness.empty()) {
        if (settings.weights) {
            throw Failure(
                "--lufs-weights weights the BS.1770 loudness descriptors (lufs, lufs-momentary, lufs-short, "
                "lra); none is asked");
        }
        return;
    }
    if (sr <= 2.0 * bs1770::kShelfHz) {
        throw Failure("`" + loudness[0].name() + "` needs a sample rate above " +
                      plainNumber(round(2.0 * bs1770::kShelfHz)) + " Hz, twice the K-weighting shelf; got " +
                      plainNumber(sr));
    }
    if (!settings.weights) {
        if (outputs > 3) {
            throw Failure("`" + loudness[0].name() +
                          "` sums the outputs with the weights of BS.1770, which depend on what each output is; "
                          "this program has " +
                          str(outputs) +
                          ": give one weight per output with --lufs-weights (5.1 as L,R,C,LFE,Ls,Rs is "
                          "1,1,1,0,1.41,1.41)");
        }
    } else {
        const std::vector<double>& weights = settings.weights.value;
        if (weights.size() != outputs) {
            throw Failure("--lufs-weights gives " + str(weights.size()) + " weight(s); this program has " +
                          str(outputs) + " output(s)");
        }
        bool positive = false;
        for (double g : weights) {
            if (!(std::isfinite(g) && g >= 0.0)) {
                throw Failure("--lufs-weights: `" + plainNumber(g) + "` is not a finite non-negative weight");
            }
            positive = positive || g > 0.0;
        }
        if (!positive) {
            throw Failure("--lufs-weights: every weight is zero");
        }
    }
    size_t step = bs1770::stepSamples(sr);
    for (const Descriptor& descriptor : loudness) {
        bool        block  = descriptor.kind == Descriptor::Kind::Lufs ||
                     descriptor.kind == Descriptor::Kind::LufsMomentary;
        size_t      steps  = block ? bs1770::kBlockSteps : bs1770::kShortTermSteps;
        const char* length = block ? "400 ms" : "3 s";
        if (window < steps * step) {
            throw Failure("`" + descriptor.name() + "` needs a window of at least " + length + " (" +
                          str(steps * step) + " frames at " + plainNumber(sr) + " Hz); the window has " +
                          str(window));
        }
    }
}

// The fewest envelope frames a decay is read over.
static const size_t kT60Frames = 10;

// See analysis.h. Each descriptor needs a stretch inside the window and enough of it.
void checkDescriptors(const std::vector<Descriptor>& descriptors, const DescribeSettings& settings, size_t outputs,
                      size_t window, double sr)
{
    if (!(std::isfinite(settings.hopSeconds) && settings.hopSeconds > 0.0)) {
        throw Failure("--describe-hop must be a positive number of seconds");
    }
    size_t hop = secondsToSamples(settings.hopSeconds, sr);
    checkLoudness(descriptors, settings, outputs, window, sr);
    if (hop == 0) {
        throw Failure("--describe-hop " + plainNumber(settings.hopSeconds) + " is shorter than one sample at " +
                      plainNumber(sr) + " Hz");
    }
    if (!(isPowerOfTwo(settings.fft) && settings.fft >= 8)) {
        throw Failure("--describe-fft " + str(settings.fft) + " must be a power of two of at least 8");
    }
    if (outputs == 0) {
        throw Failure("--describe needs a program with outputs");
    }
    if (settings.spl) {
        if (!std::isfinite(settings.spl.value)) {
            throw Failure("--describe-spl " + plainNumber(settings.spl.value) + " is not a number of dB");
        }
        if (std::none_of(descriptors.begin(), descriptors.end(),
                         [](const Descriptor& descriptor) { return descriptor.isPsychoacoustic(); })) {
            throw Failure(
                "--describe-spl is the level `roughness` and `sharpness` are heard at; neither is asked");
        }
    }
    double duration = double(window) / sr;
    // A stretch in samples, refused when it ends beyond the window.
    auto   within   = [&](const Descriptor& descriptor, const DescribeRange& range) {
        std::pair<size_t, size_t> samples = range.samples(sr);
        if (samples.second > window) {
            throw Failure("`" + descriptor.name() + "` ends at " + plainNumber(range.to) +
                          " s, beyond the window of " + plainNumber(duration) + " s (" + str(window) + " frames)");
        }
        return samples;
    };
    for (const Descriptor& descriptor : descriptors) {
        if (descriptor.band && bands::edges(*descriptor.band).second > 0.5 * sr) {
            throw Failure("`" + descriptor.name() + "`: the band ends at " +
                          str(static_cast<size_t>(round(bands::edges(*descriptor.band).second))) +
                          " Hz, above half the sample rate (" + plainNumber(sr) + " Hz)");
        }
        switch (descriptor.kind) {
            case Descriptor::Kind::Loudness:
            case Descriptor::Kind::Attack:
            case Descriptor::Kind::Decay:
                if (window < hop) {
                    throw Failure("`" + descriptor.name() + "` needs one envelope frame (" + str(hop) +
                                  " samples); the window has " + str(window));
                }
                break;
            case Descriptor::Kind::Sustain: {
                std::pair<size_t, size_t> samples = within(descriptor, descriptor.range.value);
                std::pair<size_t, size_t> frames  = framesWithin(samples.first, samples.second, hop);
                if (frames.first >= frames.second) {
                    throw Failure("`" + descriptor.name() + "` holds no whole envelope frame of " + str(hop) +
                                  " samples");
                }
                break;
            }
            case Descriptor::Kind::Centroid: {
                std::pair<size_t, size_t> samples(0, window);
                if (descriptor.range) {
                    samples = within(descriptor, descriptor.range.value);
                }
                if (samples.second - samples.first < settings.fft) {
                    throw Failure("`" + descriptor.name() + "` covers " + str(samples.second - samples.first) +
                                  " samples, fewer than one transform of " + str(settings.fft) +
                                  " (--describe-fft)");
                }
                break;
            }
            case Descriptor::Kind::Width:
                if (outputs != 2) {
                    throw Failure("`" + descriptor.name() + "` compares two outputs; this program has " +
                                  str(outputs));
                }
                if (descriptor.range) {
                    within(descriptor, descriptor.range.value);
                }
                break;
            case Descriptor::Kind::Roughness:
            case Descriptor::Kind::Sharpness: {
                std::pair<size_t, size_t> samples(0, window);
                if (descriptor.range) {
                    samples = within(descriptor, descriptor.range.value);
                }
                size_t frame = psychoacoustics::frameSamples(sr);
                if (samples.second - samples.first < frame) {
                    throw Failure("`" + descriptor.name() + "` covers " + str(samples.second - samples.first) +
                                  " samples, fewer than one frame of " +
                                  plainNumber(psychoacoustics::kFrameSeconds) + " s (" + str(frame) + ")");
                }
                break;
            }
            case Descriptor::Kind::Pitch:
            case Descriptor::Kind::Clarity:
            case Descriptor::Kind::Noise:
            case Descriptor::Kind::NoiseBand:
            case Descriptor::Kind::Vibrato:
            case Descriptor::Kind::VibratoRate:
                // what they need depends on the pitch asked: checkPitch()
                if (descriptor.range) {
                    within(descriptor, descriptor.range.value);
                }
                break;
            case Descriptor::Kind::Band:
            case Descriptor::Kind::T60:
            case Descriptor::Kind::Tremolo:
            case Descriptor::Kind::TremoloRate: {
                std::pair<size_t, size_t> samples(0, window);
                if (descriptor.range) {
                    samples = within(descriptor, descriptor.range.value);
                }
                size_t needed = descriptor.kind == Descriptor::Kind::Band  ? bands::transform(*descriptor.band, sr)
                                : descriptor.kind == Descriptor::Kind::T60 ? kT60Frames * hop
                                                                           : modulation::shortest(sr);
                if (samples.second - samples.first < needed) {
                    throw Failure("`" + descriptor.name() + "` covers " + str(samples.second - samples.first) +
                                  " samples; it needs " + str(needed) + " at " + plainNumber(sr) + " Hz");
                }
                break;
            }
            case Descriptor::Kind::Click:
            case Descriptor::Kind::ClickAt:
                if (descriptor.range) {
                    within(descriptor, descriptor.range.value);
                }
                if (window < clicks::shortest(sr)) {
                    throw Failure("`" + descriptor.name() +
                                  "` compares a jump with 50 ms on each side: it needs a window of " +
                                  str(clicks::shortest(sr)) + " samples at " + plainNumber(sr) + " Hz; it has " +
                                  str(window));
                }
                break;
            default:
                // the BS.1770 descriptors, checked by checkLoudness()
                break;
        }
    }
}

// 10 log10, minus infinity for zero.
static double energyDb(double energy)
{
    return 10.0 * log10(energy);
}

// Summed Hann-windowed power spectra of n samples, hop n/2, over bins 2..n/2.
static double centroid(const double* signal, size_t size, double sr, size_t n)
{
    std::vector<double> hann(n), power(n / 2, 0.0), re(n), im(n);
    for (size_t i = 0; i < n; i++) {
        hann[i] = 0.5 - 0.5 * cos(kTau * double(i) / double(n));
    }
    for (size_t start = 0; start + n <= size; start += n / 2) {
        for (size_t i = 0; i < n; i++) {
            re[i] = hann[i] * signal[start + i];
            im[i] = 0.0;
        }
        fft(re, im);
        for (size_t k = 0; k < power.size(); k++) {
            power[k] += re[k] * re[k] + im[k] * im[k];
        }
    }
    double bin = sr / double(n), total = 0.0, weighted = 0.0;
    for (size_t k = 2; k < power.size(); k++) {
        total += power[k];
        weighted += power[k] * double(k) * bin;
    }
    return total > 0.0 ? weighted / total : kNaN;
}

// The samples a descriptor is given, or the whole window.
static std::pair<size_t, size_t> rangeOf(const Descriptor& descriptor, size_t window, double sr)
{
    return descriptor.range ? descriptor.range.value.samples(sr) : std::pair<size_t, size_t>(0, window);
}

// The fewest samples a descriptor needs to compare the render with every pitch asked; absent
// when none of them is followed.
static Optional<size_t> shortestPitched(const Descriptor& descriptor, const std::vector<double>& asked, double sr)
{
    switch (descriptor.kind) {
        case Descriptor::Kind::Noise:
        case Descriptor::Kind::NoiseBand:
            return noise::shortest(asked, descriptor.band, sr);
        case Descriptor::Kind::Vibrato:
        case Descriptor::Kind::VibratoRate:
            return modulation::shortestVibrato(asked, sr);
        default:
            return pitch::shortest(asked, sr);
    }
}

void checkPitch(const std::vector<Descriptor>& descriptors, const std::vector<AskedPitch>& asked, size_t window,
                double sr)
{
    for (const Descriptor& descriptor : descriptors) {
        if (!descriptor.needsPitch()) {
            continue;
        }
        std::pair<size_t, size_t> samples = rangeOf(descriptor, window, sr);
        // a pitch asked outside its stretch is none of its own
        std::vector<double> within;
        for (const AskedPitch& one : asked) {
            if (std::max(one.from, samples.first) < std::min(one.to, samples.second)) {
                within.push_back(one.hz);
            }
        }
        Optional<size_t> shortest = shortestPitched(descriptor, within, sr);
        if (!shortest) {
            throw Failure("`" + descriptor.name() + "` follows a pitch asked from 20 Hz to 5 kHz; none is");
        }
        if (samples.second - samples.first < *shortest) {
            throw Failure("`" + descriptor.name() + "` covers " + str(samples.second - samples.first) +
                          " samples; the lowest pitch asked needs " + str(*shortest));
        }
    }
}

// Side against mid energy of two outputs, dB.
static double width(const double* left, const double* right, size_t size)
{
    double side = 0.0, center = 0.0;
    for (size_t i = 0; i < size; i++) {
        double l = left[i], r = right[i];
        side += (l - r) * (l - r);
        center += (l + r) * (l + r);
    }
    return energyDb(side) - energyDb(center);
}

namespace {

// The mean of the mid's square over whole frames (a last partial frame is left out), and
// the first largest of them.
struct Envelope {
    std::vector<double> energy;
    size_t              peakFrame = 0;
    double              peak      = 0.0;

    Envelope(const double* mid, size_t size, size_t hop)
    {
        for (size_t start = 0; start + hop <= size; start += hop) {
            double sum = 0.0;
            for (size_t i = 0; i < hop; i++) {
                sum += mid[start + i] * mid[start + i];
            }
            energy.push_back(sum / double(hop));
            if (energy.back() > peak) {
                peakFrame = energy.size() - 1;
                peak      = energy.back();
            }
        }
    }
};

// The window of a render, and what several descriptors read of it.
class Window {
   public:
    Window(const Channels& channels, double sr, const std::vector<Descriptor>& descriptors,
           const DescribeSettings& settings, const std::vector<double>& asked)
        : fChannels(channels), fSettings(settings), fAsked(asked), fSampleRate(sr),
          fHop(secondsToSamples(settings.hopSeconds, sr))
    {
        // the mean of the outputs
        fMid.resize(channels.empty() ? 0 : channels[0].size());
        for (size_t i = 0; i < fMid.size(); i++) {
            double sum = 0.0;
            for (const std::vector<double>& channel : channels) {
                sum += channel[i];
            }
            fMid[i] = sum / double(channels.size());
        }
        // the K-weighted power of every output, once for every loudness
        if (std::any_of(descriptors.begin(), descriptors.end(),
                        [](const Descriptor& descriptor) { return descriptor.isBs1770Loudness(); })) {
            std::vector<double> weights =
                settings.weights ? settings.weights.value : std::vector<double>(channels.size(), 1.0);
            fPower = bs1770::weightedPower(channels, sr, weights);
        }
        if (std::any_of(descriptors.begin(), descriptors.end(), [](const Descriptor& descriptor) {
                return descriptor.kind == Descriptor::Kind::Click || descriptor.kind == Descriptor::Kind::ClickAt;
            })) {
            fJumps = clicks::track(channels, sr);
        }
    }

    size_t size() const { return fMid.size(); }

    // The fewest samples a followed descriptor is read over, within its own stretch.
    size_t shortest(const Descriptor& descriptor, const std::pair<size_t, size_t>& bounds) const
    {
        switch (descriptor.kind) {
            case Descriptor::Kind::Loudness:
                return fHop;
            case Descriptor::Kind::Centroid:
                return fSettings.fft;
            case Descriptor::Kind::Roughness:
            case Descriptor::Kind::Sharpness:
                return psychoacoustics::frameSamples(fSampleRate);
            case Descriptor::Kind::Band:
                return bands::transform(*descriptor.band, fSampleRate);
            case Descriptor::Kind::Tremolo:
            case Descriptor::Kind::TremoloRate:
                return modulation::shortest(fSampleRate);
            case Descriptor::Kind::Pitch:
            case Descriptor::Kind::Clarity:
            case Descriptor::Kind::Noise:
            case Descriptor::Kind::NoiseBand:
            case Descriptor::Kind::Vibrato:
            case Descriptor::Kind::VibratoRate: {
                std::vector<double> asked(fAsked.begin() + bounds.first, fAsked.begin() + bounds.second);
                return std::max<size_t>(shortestPitched(descriptor, asked, fSampleRate).value, 1);
            }
            case Descriptor::Kind::LufsMomentary:
                return bs1770::kBlockSteps * bs1770::stepSamples(fSampleRate);
            case Descriptor::Kind::LufsShort:
                return bs1770::kShortTermSteps * bs1770::stepSamples(fSampleRate);
            default:
                return 1;
        }
    }

    // A followed descriptor, or a t60, on the samples [from, to) alone.
    double over(const Descriptor& descriptor, size_t from, size_t to) const
    {
        const double* mid  = fMid.data() + from;
        size_t        size = to - from;
        double        sr   = fSampleRate;
        double        spl  = fSettings.spl ? fSettings.spl.value : psychoacoustics::kDefaultSpl;
        switch (descriptor.kind) {
            case Descriptor::Kind::Loudness:
                return energyDb(Envelope(mid, size, fHop).peak);
            case Descriptor::Kind::Centroid:
                return centroid(mid, size, sr, fSettings.fft);
            case Descriptor::Kind::Width:
                return width(fChannels[0].data() + from, fChannels[1].data() + from, size);
            case Descriptor::Kind::Roughness:
                return roughness(mid, size, sr, spl);
            case Descriptor::Kind::Sharpness:
                return sharpness(mid, size, sr, spl);
            case Descriptor::Kind::Pitch:
                return pitch::cents(pitch::track(mid, fAsked.data() + from, size, sr));
            case Descriptor::Kind::Clarity:
                return pitch::clarity(pitch::track(mid, fAsked.data() + from, size, sr));
            case Descriptor::Kind::Band:
                return energyDb(bands::power(mid, size, sr, *descriptor.band));
            case Descriptor::Kind::T60:
                return bands::t60(descriptor.band ? bands::filter(mid, size, sr, *descriptor.band).data() : mid, size,
                                  sr, fHop);
            case Descriptor::Kind::Click:
                return clicks::largest(fJumps.data() + from, size);
            case Descriptor::Kind::ClickAt: {
                Optional<size_t> place = clicks::place(fJumps.data() + from, size);
                return place ? double(from + *place) / sr : kNaN;
            }
            case Descriptor::Kind::Noise:
            case Descriptor::Kind::NoiseBand: {
                Optional<noise::Noise> found = noise::split(mid, fAsked.data() + from, size, sr, descriptor.band);
                if (!found || (!descriptor.band && !((*found).whole >= noise::kSilent))) {
                    return kNaN;
                }
                return energyDb(descriptor.band ? (*found).noise : (*found).noise / (*found).whole);
            }
            case Descriptor::Kind::Vibrato:
                return modulation::vibrato(mid, fAsked.data() + from, size, sr).depth;
            case Descriptor::Kind::VibratoRate:
                return modulation::vibrato(mid, fAsked.data() + from, size, sr).rate;
            case Descriptor::Kind::Tremolo:
                return modulation::tremolo(mid, size, sr).depth;
            case Descriptor::Kind::TremoloRate:
                return modulation::tremolo(mid, size, sr).rate;
            case Descriptor::Kind::LufsMomentary:
            case Descriptor::Kind::LufsShort:
                return bs1770::maxSliding(std::vector<double>(fPower.begin() + from, fPower.begin() + to),
                                          shortest(descriptor, std::make_pair(from, to)));
            case Descriptor::Kind::SamplePeak: {
                Channels stretch;
                for (const std::vector<double>& channel : fChannels) {
                    stretch.push_back(std::vector<double>(channel.begin() + from, channel.begin() + to));
                }
                return bs1770::samplePeak(stretch);
            }
            default:
                return kNaN;
        }
    }

    // A descriptor of the whole window, one that is not followed.
    double whole(const Descriptor& descriptor) const
    {
        switch (descriptor.kind) {
            case Descriptor::Kind::Lufs:
                return bs1770::integrated(fPower, fSampleRate);
            case Descriptor::Kind::Lra:
                return bs1770::loudnessRange(fPower, fSampleRate);
            case Descriptor::Kind::TruePeak:
                return bs1770::truePeak(fChannels, fSampleRate);
            default:
                break;
        }
        // times and levels against the loudest frame, which a silent window has not
        Envelope envelope(fMid.data(), fMid.size(), fHop);
        double   peak = envelope.peak;
        if (peak <= 0.0) {
            return kNaN;
        }
        auto seconds = [this](size_t frames) { return double(frames * fHop) / fSampleRate; };
        if (descriptor.kind == Descriptor::Kind::Attack) {
            for (size_t k = 0; k < envelope.energy.size(); k++) {
                if (envelope.energy[k] >= 0.81 * peak) {
                    return seconds(k);
                }
            }
        } else if (descriptor.kind == Descriptor::Kind::Decay) {
            // from the loudest frame down; not reached stays NaN, which is not the window's end
            double floorLevel = peak * pow(10.0, -descriptor.db / 10.0);
            for (size_t k = envelope.peakFrame; k < envelope.energy.size(); k++) {
                if (envelope.energy[k] <= floorLevel) {
                    return seconds(k - envelope.peakFrame);
                }
            }
        } else if (descriptor.kind == Descriptor::Kind::Sustain) {
            std::pair<size_t, size_t> samples = descriptor.range.value.samples(fSampleRate);
            std::pair<size_t, size_t> frames  = framesWithin(samples.first, samples.second, fHop);
            double                    sum     = 0.0;
            for (size_t k = frames.first; k < frames.second; k++) {
                sum += envelope.energy[k];
            }
            return energyDb(sum / double(frames.second - frames.first)) - energyDb(peak);
        }
        return kNaN;
    }

   private:
    const Channels&            fChannels;
    const DescribeSettings&    fSettings;
    const std::vector<double>& fAsked;
    double                     fSampleRate;
    size_t                     fHop;
    std::vector<double>        fMid;
    std::vector<double>        fPower;
    std::vector<double>        fJumps;  // how each sample jumps against those around it
};

}  // namespace

std::vector<double> describe(const Channels& channels, double sr, const std::vector<Descriptor>& descriptors,
                             const DescribeSettings& settings, const std::vector<double>& asked)
{
    Window              window(channels, sr, descriptors, settings, asked);
    std::vector<double> values;
    for (const Descriptor& descriptor : descriptors) {
        std::pair<size_t, size_t> samples = rangeOf(descriptor, window.size(), sr);
        bool stretch = descriptor.isFollowed() || descriptor.kind == Descriptor::Kind::T60;
        values.push_back(stretch ? window.over(descriptor, samples.first, samples.second)
                                 : window.whole(descriptor));
    }
    return values;
}

// ---------------------------------------------------------------- --describe-every

// The first of the values within 1e-6 of the least, and of the most: rounding alone would
// name another stretch of a constant sound in each implementation.
bool Followed::extremes(std::pair<size_t, double>& least, std::pair<size_t, double>& most) const
{
    bool found = false;
    for (const Optional<double>& value : values) {
        if (value && !std::isnan(*value)) {
            least.second = found ? std::min(least.second, *value) : *value;
            most.second  = found ? std::max(most.second, *value) : *value;
            found        = true;
        }
    }
    auto first = [this](double extreme) {
        size_t k = 0;
        while (!(values[k] && (*values[k] == extreme || fabs(*values[k] - extreme) <= 1e-6))) {
            k++;
        }
        return k;
    };
    if (found) {
        least.first = first(least.second);
        most.first  = first(most.second);
    }
    return found;
}

size_t Followed::missing() const
{
    return static_cast<size_t>(std::count_if(values.begin(), values.end(), [](const Optional<double>& value) {
        return value && std::isnan(*value);
    }));
}

// The samples of the stretch k.
static std::pair<size_t, size_t> stretch(size_t k, double every, double sr)
{
    return std::make_pair(secondsToSamples(double(k) * every, sr), secondsToSamples(double(k + 1) * every, sr));
}

// Whether the samples 'inner' lie within 'outer'.
static bool holds(const std::pair<size_t, size_t>& outer, const std::pair<size_t, size_t>& inner)
{
    return outer.first <= inner.first && inner.second <= outer.second;
}

size_t stretches(size_t window, double every, double sr)
{
    size_t count = static_cast<size_t>(double(window) / (every * sr)) + 1;
    while (count > 0 && stretch(count - 1, every, sr).second > window) {
        count--;
    }
    return count;
}

void checkEvery(const std::vector<Descriptor>& descriptors, double every, size_t window, double sr)
{
    if (!(std::isfinite(every) && every > 0.0)) {
        throw Failure("--describe-every must be a positive number of seconds");
    }
    if (every * sr < 1.0) {
        throw Failure("--describe-every " + plainNumber(every) + " is shorter than one sample at " + plainNumber(sr) +
                      " Hz");
    }
    size_t count = stretches(window, every, sr);
    if (count == 0) {
        throw Failure("--describe-every " + plainNumber(every) + " is longer than the window of " +
                      plainNumber(double(window) / sr) + " s (" + str(window) + " frames)");
    }
    if (std::none_of(descriptors.begin(), descriptors.end(),
                     [](const Descriptor& descriptor) { return descriptor.isFollowed(); })) {
        throw Failure(
            "--describe-every follows every descriptor but attack, decay, t60, sustain, lufs, lra and "
            "true-peak; no other is asked");
    }
    for (const Descriptor& descriptor : descriptors) {
        if (!descriptor.isFollowed() || !descriptor.range) {
            continue;
        }
        std::pair<size_t, size_t> samples = descriptor.range.value.samples(sr);
        bool                      any     = false;
        for (size_t k = 0; k < count && !any; k++) {
            any = holds(samples, stretch(k, every, sr));
        }
        if (!any) {
            throw Failure("`" + descriptor.name() + "` holds no whole stretch of --describe-every " +
                          plainNumber(every));
        }
    }
}

std::vector<Followed> follow(const Channels& channels, double sr, const std::vector<Descriptor>& descriptors,
                             const DescribeSettings& settings, const std::vector<double>& asked, double every)
{
    Window                window(channels, sr, descriptors, settings, asked);
    size_t                count = stretches(window.size(), every, sr);
    std::vector<Followed> all;
    for (const Descriptor& descriptor : descriptors) {
        if (!descriptor.isFollowed()) {
            continue;
        }
        std::pair<size_t, size_t> bounds   = rangeOf(descriptor, window.size(), sr);
        size_t                    shortest = window.shortest(descriptor, bounds);
        Followed                  followed;
        followed.descriptor = descriptor;
        for (size_t k = 0; k < count; k++) {
            std::pair<size_t, size_t> samples = stretch(k, every, sr);
            if (!holds(bounds, samples)) {
                followed.values.push_back(Optional<double>());
                continue;
            }
            // its own samples, or the shortest it can be read over, around them
            size_t length  = samples.second - samples.first;
            size_t wanted  = std::max(shortest, length);
            size_t before  = (wanted - length) / 2;
            size_t start   = samples.first > before ? samples.first - before : 0;
            size_t latest  = bounds.second > wanted ? bounds.second - wanted : 0;
            start          = std::max(std::min(start, latest), bounds.first);
            followed.values.push_back(window.over(descriptor, start, std::min(start + wanted, bounds.second)));
        }
        all.push_back(followed);
    }
    return all;
}

// ---------------------------------------------------------------- --freqresp

// N, or N:FMIN:FMAX; a log axis has no 0 Hz.
FreqGrid FreqGrid::parse(const std::string& spec, double sampleRate)
{
    double                   nyquist = sampleRate / 2.0;
    std::vector<std::string> fields  = split(spec, ':');
    FreqGrid                 grid;
    if (!parseSize(fields[0], grid.points) || grid.points == 0) {
        throw Failure("--freqresp `" + spec + "`: `" + fields[0] + "` is not a number of frequencies");
    }
    if (fields.size() == 1) {
        grid.fmin = std::min(20.0, nyquist);
        grid.fmax = nyquist;
    } else if (fields.size() == 3) {
        auto bound = [&spec](const std::string& text) {
            double value;
            if (!parseDouble(text, value)) {
                throw Failure("--freqresp `" + spec + "`: `" + text + "` is not a frequency");
            }
            return value;
        };
        grid.fmin = bound(fields[1]);
        grid.fmax = bound(fields[2]);
    } else {
        throw Failure("--freqresp `" + spec + "`: expected N or N:FMIN:FMAX");
    }
    if (!(grid.fmin > 0.0 && grid.fmin <= grid.fmax && grid.fmax <= nyquist)) {
        throw Failure("--freqresp `" + spec + "`: the range must satisfy 0 < FMIN <= FMAX <= " +
                      plainNumber(nyquist) + " Hz (half the sample rate); a log axis has no 0 Hz");
    }
    return grid;
}

// The two ends are the bounds themselves, and the points between are rounded
// to twelve significant digits, so that the third of 4:250:2000 is 1000: the
// response is evaluated at the frequency that is printed.
std::vector<double> FreqGrid::frequencies() const
{
    std::vector<double> hz;
    size_t              last = points - 1;
    for (size_t i = 0; i < points; i++) {
        if (i == 0) {
            hz.push_back(fmin);
        } else if (i == last) {
            hz.push_back(fmax);
        } else {
            double f     = fmin * pow(fmax / fmin, double(i) / double(last));
            double scale = __builtin_powi(10.0, 11 - static_cast<int>(floor(log10(f))));
            hz.push_back(round(f * scale) / scale);
        }
    }
    return hz;
}

// The transform at omega by Horner's rule on the polynomial in z^-1, from the
// last sample: the small samples of a decaying tail are summed first.
static void transform(const std::vector<double>& response, double omega, double& re, double& im)
{
    double s = sin(omega), c = cos(omega);
    re = 0.0, im = 0.0;
    for (size_t n = response.size(); n-- > 0;) {
        double r = re * c + im * s + response[n];
        double i = im * c - re * s;
        re       = r;
        im       = i;
    }
}

// 20 log10 of a zero is minus infinity, and atan2(0, 0) a phase of 0 rather than NaN.
std::vector<FreqPoint> frequencyResponse(const std::vector<double>& samples, double sampleRate,
                                         const std::vector<double>& hz)
{
    std::vector<FreqPoint> points;
    for (double f : hz) {
        double re, im;
        transform(samples, kTau * f / sampleRate, re, im);
        FreqPoint point;
        point.magnitudeDb = 20.0 * log10(hypot(re, im));
        point.phase       = atan2(im, re);
        points.push_back(point);
    }
    return points;
}

// At least one frame, even of a short window.
Optional<double> tailEnergyFraction(const std::vector<double>& samples)
{
    auto energy = [&samples](size_t from) {
        double sum = 0.0;
        for (size_t i = from; i < samples.size(); i++) {
            sum += samples[i] * samples[i];
        }
        return sum;
    };
    double total = energy(0);
    if (total == 0.0) {
        return Optional<double>();
    }
    size_t tail = std::min(std::max<size_t>(samples.size() / 10, 1), samples.size());
    return energy(samples.size() - tail) / total;
}

// See analysis.h.
double defaultLinearityTolerance(bool isDouble)
{
    return isDouble ? 1e-9 : 1e-4;
}

// 37 is divided by no block size.
size_t shiftFor(size_t frames)
{
    return std::max<size_t>(std::min<size_t>(37, frames / 4), 1);
}

// Non-round fractions, so that common LFO rates come back at another phase.
std::vector<size_t> longShiftsFor(size_t frames)
{
    size_t              shortShift = shiftFor(frames);
    std::vector<size_t> shifts;
    for (double fraction : {0.2371, 0.4129}) {
        size_t shift = size_t(std::floor(double(frames) * fraction));
        if (shift > shortShift && std::find(shifts.begin(), shifts.end(), shift) == shifts.end()) {
            shifts.push_back(shift);
        }
    }
    return shifts;
}

// See analysis.h.
const std::vector<Property>& allProperties()
{
    static const std::vector<Property> all = {Property::Homogeneity, Property::TimeInvariance,
                                              Property::Superposition};
    return all;
}

// The key of the property in the JSON document and in the report.
const char* propertyName(Property property)
{
    switch (property) {
        case Property::Homogeneity:
            return "homogeneity";
        case Property::TimeInvariance:
            return "time_invariance";
        default:
            return "superposition";
    }
}

// Powers of two: in a linear program the first two hold to the bit. The sign catches
// a rectifier; two adjacent frames catch a rank-order filter, which looks at a short window.
std::vector<std::pair<size_t, double>> propertyTaps(Property property, size_t shift)
{
    switch (property) {
        case Property::Homogeneity:
            return {{0, -0.5}};
        case Property::TimeInvariance:
            return {{shift, 1.0}};
        default:
            return {{0, 1.0}, {1, 0.5}};
    }
}

// What the linear combination of the responses must be, sample by sample.
Samples propertyExpected(Property property, const Samples& h, size_t shift)
{
    Samples expected;
    expected.start = h.start;
    for (const std::vector<double>& channel : h.channels) {
        // the response delayed, zero before it starts
        auto delayed = [&channel](size_t by, size_t k) { return k >= by ? channel[k - by] : 0.0; };
        std::vector<double> out(channel.size());
        for (size_t k = 0; k < channel.size(); k++) {
            switch (property) {
                case Property::Homogeneity:
                    out[k] = -0.5 * channel[k];
                    break;
                case Property::TimeInvariance:
                    out[k] = delayed(shift, k);
                    break;
                default:
                    out[k] = channel[k] + 0.5 * delayed(1, k);
            }
        }
        expected.channels.push_back(out);
    }
    return expected;
}

// For the refusal: what is false, at the frames of this render.
std::string propertyViolation(Property property, size_t at, size_t shift)
{
    switch (property) {
        case Property::Homogeneity:
            return "homogeneity: the response to an impulse of -0.5 is not -0.5 times the response to an impulse of 1";
        case Property::TimeInvariance:
            return "time invariance: the response to an impulse at frame " + str(at + shift) +
                   " is not the response to an impulse at frame " + str(at) + ", " + str(shift) + " frames later";
        default:
            return "superposition: the response to impulses of 1 at frame " + str(at) + " and 0.5 at frame " +
                   str(at + 1) + " is not the sum of their responses";
    }
}

// For the refusal: what the program most likely does.
const char* propertyUsualCause(Property property)
{
    switch (property) {
        case Property::Homogeneity:
            return "a saturation, a rectifier, a threshold, or an output that does not come from the input";
        case Property::TimeInvariance:
            return "a modulation (an LFO on a coefficient, a tremolo), an envelope, a noise source";
        default:
            return "a rank-order operation (median, min, max) over neighbouring samples";
    }
}

// ---------------------------------------------------------------- --time

Optional<double> Timing::worstBudgetFraction() const
{
    if (!worst) {
        return Optional<double>();
    }
    return worst.value.seconds / budgetSeconds(worst.value.frames);
}

// A timing without a worst block changes nothing.
Optional<Passes> Passes::of(const std::vector<Timing>& timings, size_t& fastest)
{
    if (timings.empty()) {
        return Optional<Passes>();
    }
    fastest = 0;
    std::vector<double> seconds;
    for (size_t i = 0; i < timings.size(); i++) {
        if (timings[i].computeSeconds < timings[fastest].computeSeconds) {
            fastest = i;
        }
        seconds.push_back(timings[i].computeSeconds);
    }
    std::sort(seconds.begin(), seconds.end());
    size_t count = seconds.size();
    Passes passes;
    passes.count  = count;
    passes.min    = seconds.front();
    passes.max    = seconds.back();
    // as Rust's f64::midpoint: halves first, so that no sum overflows
    passes.median = count % 2 == 1 ? seconds[count / 2] : seconds[count / 2 - 1] / 2 + seconds[count / 2] / 2;
    return passes;
}

void Timing::absorb(const Timing& other)
{
    Optional<double> mine   = worstBudgetFraction();
    Optional<double> theirs = other.worstBudgetFraction();
    if (theirs && (!mine || *theirs > *mine)) {
        worst = other.worst;
    }
    frames += other.frames;
    blocks += other.blocks;
    computeSeconds += other.computeSeconds;
}

// Any first block is the worst so far.
BlockTimer::BlockTimer(double sampleRate) : fWorstFraction(-kInfinity)
{
    fTiming.sampleRate = sampleRate;
}

// Records the compute call of the block of 'frames' frames starting at 'frame'.
void BlockTimer::record(size_t frame, size_t frames, double seconds)
{
    fTiming.frames += frames;
    fTiming.blocks += 1;
    fTiming.computeSeconds += seconds;
    if (frames == 0) {
        return;
    }
    // against its own budget: a block of one frame that takes as long as a
    // block of sixty-four is sixty-four times closer to its deadline
    double fraction = seconds / fTiming.budgetSeconds(frames);
    if (fraction > fWorstFraction) {
        fWorstFraction = fraction;
        WorstBlock worst;
        worst.frame   = frame;
        worst.frames  = frames;
        worst.seconds = seconds;
        fTiming.worst = worst;
    }
}
