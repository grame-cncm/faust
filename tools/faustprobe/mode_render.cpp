/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// The plain render and the sweep: one program, its controls set, rendered once
// or once per point; and --compare, --ref, --check, which judge that render.
//
// Everything the command line asks is validated before any render, in one
// place and one order, so that which of two errors is reported does not depend
// on where a check happened to be written.

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "report.h"

// ---------------------------------------------------------------- .ir text

// controlTools.h::normalize: values below 1e-6 in magnitude print as zero.
// Non-finite values pass, so that a divergence stays visible.
static double irNormalize(double value)
{
    return (std::isfinite(value) && fabs(value) < 0.000001) ? 0.0 : value;
}

// The header of an .ir file.
static std::string irHeader(size_t inputs, size_t outputs, size_t frames)
{
    char text[128];
    snprintf(text, sizeof(text), "number_of_inputs  : %3zu\nnumber_of_outputs : %3zu\nnumber_of_frames  : %6zu\n",
             inputs, outputs, frames);
    return text;
}

// One line of an .ir file: %6d :  %8.6f ..., NaN and inf spelled as faust-rs does.
static std::string irLine(size_t frame, const std::vector<double>& samples)
{
    char text[512];  // the largest double has 309 digits before its point
    snprintf(text, sizeof(text), "%6zu : ", frame);
    std::string line = text;
    for (double sample : samples) {
        double value = irNormalize(sample);
        if (std::isfinite(value)) {
            snprintf(text, sizeof(text), " %8.6f", value);
        } else {
            snprintf(text, sizeof(text), " %8s", std::isnan(value) ? "NaN" : (value > 0 ? "inf" : "-inf"));
        }
        line += text;
    }
    return line + "\n";
}

// ---------------------------------------------------------------- --check determinism

// Factories with equal keys are one factory in a process, so a second
// compilation runs in another one. Samples travel as bit patterns, signed zero
// included, without decimal rounding.
// The path of this program, which spawns itself.
static std::string currentExecutable()
{
#if defined(__APPLE__)
    char     path[PATH_MAX];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) {
        throw Failure("--check determinism: cannot find this executable");
    }
    return path;
#else
    char    path[PATH_MAX];
    ssize_t size = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (size < 0) {
        throw Failure("--check determinism: cannot find this executable");
    }
    path[size] = '\0';
    return path;
#endif
}

// Rebuilds the command line of what is being checked, runs it, and returns the key of
// the second compilation, with its samples.
std::string determinismRender(const Args& args, Samples& samples)
{
    std::vector<std::string> command = {currentExecutable(), "--determinism-worker"};
    command.push_back("--sr=" + std::to_string(args.sr));
    command.push_back("--block=" + str(args.block));
    command.push_back("--render=" + str(args.render));
    command.push_back("--skip=" + str(args.skip));
    command.push_back("--opt-level=" + std::to_string(args.optLevel));
    // its compilation has the same limit; its render, none
    command.push_back("--timeout=" + str(args.timeout));
    command.push_back("--in=" + args.input);
    for (const std::string& value : args.importDirs) {
        command.push_back("--import-dir=" + value);
    }
    for (const std::string& value : args.evals) {
        command.push_back("--eval=" + value);
    }
    for (const std::string& value : args.sets) {
        command.push_back("--set=" + value);
    }
    for (const std::string& value : args.setA) {
        command.push_back("--set=" + value);
    }
    for (size_t i = 0; i + 1 < args.ats.size(); i += 2) {
        command.push_back("--at");
        command.push_back(args.ats[i]);
        command.push_back(args.ats[i + 1]);
    }
    for (const std::string& value : args.compile.argv()) {
        command.push_back(value);
    }
    if (args.compile.isDouble) {
        command.push_back("-double");
    }
    command.push_back("--");
    command.push_back(args.file);

    int output[2], errors[2];
    if (pipe(output) != 0 || pipe(errors) != 0) {
        throw Failure("--check determinism: cannot run independent process: " + std::string(strerror(errno)));
    }
    std::vector<char*> argv;
    for (std::string& word : command) {
        argv.push_back(const_cast<char*>(word.c_str()));
    }
    argv.push_back(nullptr);
    fflush(stdout);
    fflush(stderr);
    // flushed above: the child must not repeat what stdout holds
    pid_t child = fork();
    if (child < 0) {
        throw Failure("--check determinism: cannot run independent process: " + std::string(strerror(errno)));
    }
    if (child == 0) {
        dup2(output[1], 1);
        dup2(errors[1], 2);
        close(output[0]), close(output[1]), close(errors[0]), close(errors[1]);
        execv(argv[0], argv.data());
        _exit(127);
    }
    close(output[1]), close(errors[1]);
    std::string report, failure;
    char        buffer[65536];
    ssize_t     count;
    // stdout to its end, then stderr: a failing worker prints little
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) {
        report.append(buffer, static_cast<size_t>(count));
    }
    while ((count = read(errors[0], buffer, sizeof(buffer))) > 0) {
        failure.append(buffer, static_cast<size_t>(count));
    }
    close(output[0]), close(errors[0]);
    int status = 0;
    waitpid(child, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw Failure("--check determinism: independent process failed: " + trim(failure));
    }
    // the key, the window's start, the channels, then one line of bit patterns per frame
    FILE* stream = fmemopen(const_cast<char*>(report.data()), report.size(), "r");
    if (stream == nullptr) {
        throw Failure("--check determinism: invalid independent render response");
    }
    char   key[256];
    size_t start = 0, channels = 0, frames = 0;
    bool   valid = fscanf(stream, "%255s %zu %zu %zu", key, &start, &channels, &frames) == 4;
    samples.start = start;
    samples.channels.assign(channels, std::vector<double>(frames));
    for (size_t ch = 0; valid && ch < channels; ch++) {
        for (size_t frame = 0; valid && frame < frames; frame++) {
            unsigned long long bits;
            valid = fscanf(stream, "%llx", &bits) == 1;
            memcpy(&samples.channels[ch][frame], &bits, sizeof(double));
        }
    }
    fclose(stream);
    if (!valid) {
        throw Failure("--check determinism: invalid independent render response");
    }
    return key;
}

// Compiles, renders, and prints what determinismRender() reads.
void determinismWorker(const Args& args)
{
    Compiled compiled = compileProgram(args, args.compile.isDouble);
    Probe    probe(compiled.factory, args.sr);
    RenderSpec spec;
    spec.frames   = args.render;
    spec.block    = args.block;
    spec.input    = parseInputAt(args.input, args.sr, probe.inputs());
    spec.skip     = args.skip;
    spec.schedule = buildSchedule(args);
    Samples samples = renderForComparison(probe, spec, parseAssignments(args.sets), "--check determinism");
    printf("%s %zu %zu %zu\n", compiled.factory->shaKey().c_str(), samples.start, samples.channels.size(),
           samples.frames());
    for (const std::vector<double>& channel : samples.channels) {
        for (double value : channel) {
            unsigned long long bits;
            memcpy(&bits, &value, sizeof(double));
            printf("%llx\n", bits);
        }
    }
}

// ---------------------------------------------------------------- verification

namespace {

// An invariant --check verifies on the render.
struct Check {
    enum class Kind { Block, Reset, Reinit, Determinism, Width };
    Kind   kind = Kind::Reset;
    size_t size = 0;  // the block size of Block, the first rate of Reinit

    // As it heads the lines: block=N, reset...
    std::string name() const
    {
        switch (kind) {
            case Kind::Block:
                return "block=" + str(size);
            case Kind::Reset:
                return "reset";
            case Kind::Reinit:
                return "reinit=" + str(size);
            case Kind::Determinism:
                return "determinism";
            default:
                return "width";
        }
    }
    bool operator==(const Check& other) const { return kind == other.kind && size == other.size; }
};

}  // namespace

// Block sizes equal to the render's own are dropped: that render is what the
// others are compared with.
static std::vector<Check> parseChecks(const std::vector<std::string>& specs, size_t ownBlock)
{
    std::vector<Check> checks;
    auto               push = [&](Check::Kind kind, size_t size) {
        Check check;
        check.kind = kind;
        check.size = size;
        if (!(kind == Check::Kind::Block && size == ownBlock) &&
            std::find(checks.begin(), checks.end(), check) == checks.end()) {
            checks.push_back(check);
        }
    };
    // a sample at a time, a size that divides nothing, and a large one
    auto defaultBlocks = [&]() {
        for (size_t size : {size_t(1), size_t(7), size_t(512)}) {
            push(Check::Kind::Block, size);
        }
    };
    for (const std::string& spec : specs) {
        if (spec == "reset") {
            push(Check::Kind::Reset, 0);
        } else if (spec == "determinism") {
            push(Check::Kind::Determinism, 0);
        } else if (spec == "width") {
            push(Check::Kind::Width, 0);
        } else if (spec == "block") {
            defaultBlocks();
        } else if (spec == "all") {
            defaultBlocks();
            push(Check::Kind::Reset, 0);
            push(Check::Kind::Determinism, 0);
            push(Check::Kind::Width, 0);
        } else if (startsWith(spec, "reinit=")) {
            for (const std::string& item : split(spec.substr(7), ',')) {
                int rate;
                if (!parseInt(trim(item), rate) || rate <= 0) {
                    throw Failure("`--check " + spec + "`: `" + item + "` is not a sample rate");
                }
                push(Check::Kind::Reinit, size_t(rate));
            }
        } else {
            if (!startsWith(spec, "block=")) {
                throw Failure("unknown check `" + spec +
                              "` (expected block[=N1,N2,...], reset, reinit=SR0[,SR1,...], determinism, width or all)");
            }
            for (const std::string& item : split(spec.substr(6), ',')) {
                size_t size;
                if (!parseSize(trim(item), size) || size == 0) {
                    throw Failure("`--check " + spec + "`: `" + item + "` is not a block size");
                }
                push(Check::Kind::Block, size);
            }
        }
    }
    return checks;
}

// See report.h.
// The same on the instance as it is, not reset first.
static Samples renderAsItIs(Probe& probe, const RenderSpec& spec, const Assignments& sets, const std::string& what)
{
    for (const auto& set : sets) {
        probe.set(set.first, set.second);
    }
    Samples     samples;
    RenderStats stats = probe.collect(spec, samples);
    auto        first = stats.firstNonFinite();
    if (first) {
        size_t frame = first.value.second.frame;
        throw Failure(what + " produced non-finite samples: first at frame " + str(frame) +
                      ", out" + str(first.value.first) + " (" + nonFiniteName(first.value.second.value) + ")" +
                      failureContext(frame, written(probe.controls(), sets, Point()), spec.schedule, probe.controls()));
    }
    return samples;
}

// See report.h.
Samples renderForComparison(Probe& probe, const RenderSpec& spec, const Assignments& sets, const std::string& what)
{
    probe.reset();
    return renderAsItIs(probe, spec, sets, what);
}

// maxRel or rmsRel in decibels, rounded to 0.01 dB (half away from zero, as std::round): the
// three faustprobes compute a logarithm with three math libraries, which may part in
// the last bit, never in the second decimal. Minus infinity for identical renders,
// plus infinity against a silent reference.
static double decibels(double relative)
{
    if (relative == 0.0) {
        return -std::numeric_limits<double>::infinity();
    }
    return std::round(20.0 * std::log10(relative) * 100.0) / 100.0;
}

// One comparison as lines. 'gate' says whether a disagreement fails the command or is
// only reported, as --check width is without a tolerance; 'inDb' adds max_db and rms_db.
static std::vector<std::string> comparisonLines(const std::string& tag, const Comparison& comparison, bool gate,
                                                bool inDb, const NumberFormat& fmt)
{
    std::vector<std::string> lines;
    for (const auto& entry : comparison.channels) {
        const ChannelDiff& diff   = entry.second;
        std::string        output = "# " + tag + " out" + str(entry.first) + ": ";
        if (diff.identical) {
            lines.push_back(output + "identical");
            continue;
        }
        std::string at = diff.maxAbsAt ? "frame " + str(*diff.maxAbsAt) : "a non-finite sample";
        std::string verdict;
        if (diff.firstBeyond && gate) {
            const Disagreement& d = *diff.firstBeyond;
            verdict = "first beyond tolerance: frame " + str(d.frame) + " (" + fmt.sample(d.value) + " vs " +
                      fmt.sample(d.reference) + ")";
        } else if (diff.firstBeyond) {
            verdict = "first difference: frame " + str(diff.firstBeyond.value.frame);
        } else {
            verdict = "within tolerance";
        }
        std::string db = inDb ? ", max_db=" + fmt.computed(decibels(diff.maxRel)) +
                                    ", rms_db=" + fmt.computed(decibels(diff.rmsRel))
                              : "";
        lines.push_back(output + "max_abs=" + fmt.computed(diff.maxAbs) + " at " + at +
                        ", max_rel=" + fmt.computed(diff.maxRel) + db + ", " + verdict);
    }
    return lines;
}

// One comparison for the JSON document; max_db and rms_db with each output when the
// tolerance was given in decibels, or at the points of a sweep (null when infinite).
static Json comparisonJson(const Comparison& comparison, bool inDb)
{
    Json channels = Json::array();
    for (const auto& entry : comparison.channels) {
        const ChannelDiff& diff   = entry.second;
        Json               beyond;
        if (diff.firstBeyond) {
            const Disagreement& d = *diff.firstBeyond;
            beyond = Json::object().set("frame", d.frame).set("value", d.value).set("reference", d.reference);
        }
        Json channel = Json::object()
                           .set("output", entry.first)
                           .set("identical", diff.identical)
                           .set("max_abs", diff.maxAbs)
                           .set("max_abs_at", diff.maxAbsAt)
                           .set("max_rel", diff.maxRel)
                           .set("first_beyond", beyond);
        if (inDb) {
            channel.set("max_db", decibels(diff.maxRel)).set("rms_db", decibels(diff.rmsRel));
        }
        channels.push(channel);
    }
    return Json::object().set("agrees", comparison.agrees()).set("channels", channels);
}

namespace {

// The render that is judged, and what rendering it again takes.
struct Subject {
    const Args&                     args;
    const std::shared_ptr<Factory>& factory;
    Probe&                          probe;
    const RenderSpec&               spec;
    const Assignments&              fixed;
    const Point&                    point;  // of a sweep, empty without one
    const NumberFormat&             fmt;
};

// A comparison or a check that failed: what did, and where first.
struct Disagrees {
    std::string what;
    std::string first;

    // The error of a render alone.
    std::string text() const { return what + "\n  first: " + first; }
    // The error of a sweep of which 'count' renders of 'of' disagree, this one, at 'row',
    // being the first.
    std::string atRow(size_t row, size_t count, size_t of) const
    {
        return str(count) + " of " + str(of) + " points: " + what + "\n  first: row " + str(row) + ", " + first;
    }
};

// What is said of a render that was verified.
struct Verdict {
    std::vector<std::string> lines;
    Json                     json = Json::object();
    Optional<Disagrees>      failure;
    Optional<Comparison>     comparison;  // with the second program or the saved render
};

// What --compare, --ref and --check need, settled before any render. --compare may judge each
// point of a sweep: a row per point (row()), then what is said of them all (summary()).
class Verification {
   public:
    // Whether any of the three was given.
    bool requested = false;

    // Validates the flags and what they name: the second program is compiled and its own
    // writes checked, the reference read. 'clamps' receives the clamps of its writes.
    void prepare(const Args& args, Probe& probe, const Schedule& schedule, const std::vector<Axis>& axes,
                 Clamps& clamps)
    {
        requested = verificationRequested(args);
        fSweeping = !axes.empty();
        if (fSweeping) {
            refuse({{"--ref", args.reference.has}, {"--check", !args.checks.empty()}},
                   sweepFlag(args) + " cannot be combined with ", ", which looks at one render");
        }
        if (requested && args.format == Format::Ir) {
            throw Failure("--format ir cannot be combined with --compare, --ref or --check");
        }
        if (args.compare.has && args.reference.has) {
            throw Failure("--compare and --ref both name the reference: give one");
        }
        if (!args.compare.has && (!args.setA.empty() || !args.setB.empty())) {
            throw Failure("--set-a and --set-b address the two programs of --compare");
        }
        auto nonNegative = [](const char* flag, const Optional<double>& value) {
            if (value && !(*value >= 0.0 && std::isfinite(*value))) {
                throw Failure(std::string(flag) + " must be a non-negative number");
            }
        };
        nonNegative("--tolerance", args.tolerance);
        nonNegative("--rel-tolerance", args.relTolerance);
        if (args.toleranceDb && !std::isfinite(*args.toleranceDb)) {
            throw Failure("--tolerance-db must be a number of decibels");
        }
        if (args.toleranceDb && args.relTolerance) {
            throw Failure("--rel-tolerance and --tolerance-db both give the relative tolerance: give one");
        }
        for (size_t output : args.compareOutputs) {
            if (output >= probe.outputs()) {
                throw Failure("--compare-outputs " + str(output) + ": the program has " + str(probe.outputs()) +
                              " output(s)");
            }
        }
        fChecks = parseChecks(args.checks, args.block);
        // the second program, with the values it alone is given
        fOtherSets = parseAssignments(args.sets);
        for (const auto& set : parseAssignments(args.setB)) {
            fOtherSets.push_back(set);
        }
        if (args.compare) {
            fOtherPath = *args.compare;
            otherProgram(args, probe, schedule, axes, clamps);
        }
        if (args.reference) {
            fReferencePath     = *args.reference;
            fReference.start    = args.skip;
            fReference.channels = readChannels(*args.reference).channels;
            fHasReference       = true;
        }
        fTolerance.abs     = args.tolerance.has ? *args.tolerance : 0.0;
        fTolerance.rel     = args.relTolerance.has  ? *args.relTolerance
                             : args.toleranceDb.has ? std::pow(10.0, *args.toleranceDb / 20.0)
                                                    : 0.0;
        fExplicitTolerance = args.tolerance.has || args.relTolerance.has || args.toleranceDb.has;
        fToleranceDb       = args.toleranceDb;
        fOutputs           = args.compareOutputs.empty() ? nullptr : &args.compareOutputs;
    }

    // What is said once, before the rows of a sweep that compares.
    std::vector<std::string> sweepHeading() const
    {
        return fOther != nullptr ? std::vector<std::string>{heading(fOtherPath)} : std::vector<std::string>();
    }

    // The columns a comparison adds to a sweep's rows; none without one.
    std::vector<std::string> header(size_t outputs) const
    {
        std::vector<std::string> columns;
        if (fOther == nullptr) {
            return columns;
        }
        std::vector<size_t> compared;
        for (size_t ch = 0; ch < outputs; ch++) {
            compared.push_back(ch);
        }
        for (size_t ch : (fOutputs != nullptr ? *fOutputs : compared)) {
            for (const char* name : {"max_abs", "max_db", "rms_db", "first_beyond"}) {
                columns.push_back(std::string(name) + "_out" + str(ch));
            }
        }
        return columns;
    }

    // The fields of header() for one point.
    static std::vector<std::string> row(const Verdict& verdict, const NumberFormat& fmt)
    {
        std::vector<std::string> fields;
        if (!verdict.comparison) {
            return fields;
        }
        for (const auto& entry : verdict.comparison.value.channels) {
            const ChannelDiff& diff = entry.second;
            fields.push_back(fmt.computed(diff.maxAbs));
            fields.push_back(fmt.computed(decibels(diff.maxRel)));
            fields.push_back(fmt.computed(decibels(diff.rmsRel)));
            fields.push_back(diff.firstBeyond ? str(diff.firstBeyond.value.frame) : "");
        }
        return fields;
    }

    // What is said once, after the rows: the largest difference of all the points, as a
    // peak and as an RMS, and where each is. Empty without a comparison.
    static std::vector<std::string> summary(const std::vector<Comparison>& comparisons, const NumberFormat& fmt)
    {
        if (comparisons.empty()) {
            return {};
        }
        if (std::all_of(comparisons.begin(), comparisons.end(), [](const Comparison& c) { return c.identical(); })) {
            return {"# compare: identical at every point"};
        }
        auto worst = [&](double ChannelDiff::*of) {
            double largest = -std::numeric_limits<double>::infinity();
            size_t row = 0, output = 0;
            for (size_t k = 0; k < comparisons.size(); k++) {
                for (const auto& entry : comparisons[k].channels) {
                    if (entry.second.*of > largest) {
                        largest = entry.second.*of;
                        row     = k + 1;
                        output  = entry.first;
                    }
                }
            }
            return fmt.computed(decibels(largest)) + " at row " + str(row) + ", out" + str(output);
        };
        return {"# compare: largest max_db=" + worst(&ChannelDiff::maxRel) +
                "; largest rms_db=" + worst(&ChannelDiff::rmsRel)};
    }

    // Judges one render. 'context' explains a frame, as for a failed render. The first
    // failure is kept, and reported after the output, which carries the details.
    Verdict judge(const Subject& subject, const Samples& render, const FrameContext& context)
    {
        Verdict verdict;
        if (!requested) {
            return verdict;
        }
        const NumberFormat& fmt    = subject.fmt;
        auto                failed = [&](const std::string& what, const Comparison& comparison) {
            auto first = comparison.firstBeyond();
            if (!verdict.failure && first) {
                const Disagreement& d = first.value.second;
                Disagrees           failure;
                failure.what    = what;
                failure.first   = "frame " + str(d.frame) + ", out" + str(first.value.first) + ": " +
                                fmt.sample(d.value) + " vs " + fmt.sample(d.reference) + context(d.frame);
                verdict.failure = failure;
            }
        };
        std::string name;
        Samples     reference;
        bool        hasReference = false;
        if (fOther != nullptr) {
            Assignments sets = fOtherSets;
            sets.insert(sets.end(), subject.point.assignments.begin(), subject.point.assignments.end());
            name         = fOtherPath;
            reference    = renderForComparison(*fOther, subject.spec, sets, "`" + fOtherPath + "`");
            hasReference = true;
        } else if (fHasReference) {
            name         = fReferencePath;
            reference    = fReference;
            hasReference = true;
        }
        if (hasReference) {
            Comparison comparison;
            try {
                comparison = compare(render, reference, fTolerance, fOutputs);
            } catch (const Failure& failure) {
                throw Failure("cannot compare with `" + name + "`: " + failure.what());
            }
            verdict.lines.push_back(heading(name));
            for (const std::string& line : comparisonLines("compare", comparison, true, inDb(), fmt)) {
                verdict.lines.push_back(line);
            }
            verdict.json.set("compare", comparisonJson(comparison, inDb()).set("reference", name));
            if (!comparison.agrees()) {
                failed("the render differs from `" + name + "` beyond the tolerance", comparison);
            }
            verdict.comparison = comparison;
        }
        Json checksJson = Json::array();
        for (const Check& check : fChecks) {
            std::string tag = "check " + check.name();
            Samples     samples;
            bool        gate = true;
            Tolerance   limit = fTolerance;
            renderAgain(check, tag, subject, verdict.lines, samples, gate, limit);
            Comparison comparison;
            try {
                comparison = compare(render, samples, limit, fOutputs);
            } catch (const Failure& failure) {
                throw Failure(tag + ": " + failure.what());
            }
            for (const std::string& line : comparisonLines(tag, comparison, gate, inDb(), fmt)) {
                verdict.lines.push_back(line);
            }
            checksJson.push(comparisonJson(comparison, inDb()).set("check", check.name()).set("gate", gate));
            if (gate && !comparison.agrees()) {
                failed("--" + tag + " failed: the render is not the same", comparison);
            }
        }
        if (!checksJson.empty()) {
            verdict.json.set("checks", checksJson);
        }
        return verdict;
    }

   private:
    Tolerance                  fTolerance;  // --tolerance, --rel-tolerance or --tolerance-db
    bool                       fExplicitTolerance = false;  // makes --check width a gate
    Optional<double>           fToleranceDb;  // --tolerance-db, as given
    const std::vector<size_t>* fOutputs           = nullptr;  // --compare-outputs; null for all
    std::vector<Check>         fChecks;  // --check
    std::unique_ptr<Probe>     fOther;  // --compare: the second program
    std::string                fOtherPath;
    Assignments                fOtherSets;  // --set and --set-b
    std::string                fReferencePath;
    Samples                    fReference;  // --ref: the render saved earlier
    bool                       fHasReference = false;
    bool                       fSweeping     = false;  // the render is one of a sweep's

    // Whether max_db and rms_db go with a comparison.
    bool inDb() const { return fToleranceDb.has || fSweeping; }

    // The line that names the reference and the tolerance.
    std::string heading(const std::string& name) const
    {
        return "# compare: against " + name + ", tolerance abs=" + plainNumber(fTolerance.abs) +
               (fToleranceDb ? " db=" + plainNumber(fToleranceDb.value) : " rel=" + plainNumber(fTolerance.rel));
    }

    // The second program of --compare: compiled, of the same arity, its writes checked.
    void otherProgram(const Args& args, Probe& probe, const Schedule& schedule, const std::vector<Axis>& axes,
                      Clamps& clamps)
    {
        std::shared_ptr<Factory> factory;
        try {
            factory = Factory::compileFile(fOtherPath, args.importDirs, args.compile.argv(), args.compile.isDouble,
                                           args.optLevel);
        } catch (const Failure& failure) {
            throw Failure("--compare: " + std::string(failure.what()));
        }
        fOther.reset(new Probe(factory, args.sr));
        if (fOther->outputs() != probe.outputs()) {
            throw Failure("--compare: `" + args.file + "` has " + str(probe.outputs()) + " output(s) and `" +
                          fOtherPath + "` " + str(fOther->outputs()));
        }
        try {
            for (const auto& set : fOtherSets) {
                checkValue(fOther->controls(), set.first, set.second, args.clamp, clamps.fixed);
            }
            for (const ParamWrite& write : schedule.paramWrites()) {
                checkValue(fOther->controls(), write.path, write.value, args.clamp, clamps.fixed);
            }
            clamps.checkOtherAxes(fOther->controls(), axes, args.clamp);
        } catch (const Failure& failure) {
            throw Failure("--compare `" + fOtherPath + "`: " + failure.what());
        }
    }

    // The second render a check compares the first with, whether a disagreement fails the
    // command, and within what tolerance.
    void renderAgain(const Check& check, const std::string& tag, const Subject& subject, std::vector<std::string>& lines,
                     Samples& samples, bool& gate, Tolerance& limit)
    {
        const Args& args = subject.args;
        switch (check.kind) {
            case Check::Kind::Block: {
                Probe      fresh(subject.factory, args.sr);
                RenderSpec atSize = subject.spec;
                atSize.block      = check.size;
                samples           = renderForComparison(fresh, atSize, subject.fixed, tag);
                break;
            }
            case Check::Kind::Reset:
                samples = renderForComparison(subject.probe, subject.spec, subject.fixed, tag);
                break;
            case Check::Kind::Reinit: {
                // a first life at the first rate, under the same writes and schedule,
                // whatever it gives; then init at the render's rate, and the writes again,
                // as a host does
                const int firstRate = int(check.size);
                Probe     again(subject.factory, firstRate);
                for (const auto& set : subject.fixed) {
                    again.set(set.first, set.second);
                }
                again.render(subject.spec, [](size_t, const std::vector<double>&) {});
                again.init(args.sr);
                lines.push_back("# " + tag + ": " + str(subject.spec.frames) + " frames at " + str(firstRate) +
                                " Hz, then init(" + str(args.sr) + ") on the same instance");
                samples = renderAsItIs(again, subject.spec, subject.fixed, tag);
                break;
            }
            case Check::Kind::Determinism: {
                std::string key = determinismRender(args, samples);
                lines.push_back("# " + tag + ": a second compilation gives " +
                                (key == subject.factory->shaKey() ? "the same" : "ANOTHER") + " program key");
                lines.push_back("# " + tag + ": rendered in an independent process");
                // two compilations of one source owe each other the very bits
                limit = Tolerance();
                break;
            }
            case Check::Kind::Width: {
                Compiled other = compileProgram(args, !args.compile.isDouble);
                Probe    fresh(other.factory, args.sr);
                lines.push_back("# " + tag + ": this render in " + (args.compile.isDouble ? "double" : "single") +
                                " precision against the " + (args.compile.isDouble ? "single" : "double") + " one" +
                                (fExplicitTolerance ? "" : " (a report: no tolerance given)"));
                samples = renderForComparison(fresh, subject.spec, subject.fixed, tag);
                gate    = fExplicitTolerance;
                break;
            }
        }
    }
};

// One render, once it succeeded: what the outputs are made of.
struct Rendered {
    RenderStats              stats;
    Channels                 collected;
    std::vector<std::string> notes;
    std::vector<Clamped>     clamps;
    Assignments              bargraphs;
    Measured                 measured;
    bool                     dumping = false;
    Optional<NonFiniteRender> nonFinite;  // where it turned non-finite, under --non-finite report
    Optional<Passes>          passes;  // the passes of --repeat; stats.timing is then the fastest's
    std::vector<RenderStats>  segments;  // the statistics of each segment of --segment
};

// What a run will do, validated before any render.
class Run {
   public:
    Run(const Args& args, const Compiled& compiled, Probe& probe, const NumberFormat& fmt, bool impulseTest,
        const std::vector<Axis>& axes, const std::vector<Point>& points)
        : fArgs(args), fCompiled(compiled), fProbe(probe), fFmt(fmt),
          fMeasures(args, probe.outputs(), args.render > args.skip ? args.render - args.skip : 0, probe.sampleRate()),
          fAxes(axes), fPoints(points)
    {
        fSchedule = buildSchedule(args);
        if (fSchedule.needsPoly()) {
            throw Failure("--note/--chord require --nvoices > 0");
        }
        // A schedule replays at every sweep point, which is what measuring a
        // triggered instrument needs. The one genuine conflict is a schedule
        // that writes a control the sweep is also driving.
        for (const std::string& path : fSchedule.paramPaths()) {
            for (const Axis& axis : fAxes) {
                if (axis.path == path) {
                    throw Failure("--at writes `" + axis.path + "`, which " + sweepFlag(args) +
                                  " is also driving; the scheduled write would override the swept value");
                }
            }
        }
        fFixed = parseAssignments(args.sets);
        for (const auto& set : parseAssignments(args.setA)) {
            fFixed.push_back(set);
        }
        // Everything a render will write is checked before any render: the
        // scheduled writes ignore their errors inside the render loop.
        for (const auto& set : fFixed) {
            checkValue(probe.controls(), set.first, set.second, args.clamp, fClamps.fixed);
        }
        for (const ParamWrite& write : fSchedule.paramWrites()) {
            checkValue(probe.controls(), write.path, write.value, args.clamp, fClamps.fixed);
        }
        fClamps.checkAxes(probe.controls(), fAxes, args.clamp);
        checkChangeAt();
        Writes writes = {probe.controls(), fFixed, fPoints, fSchedule};
        fMeasures.ask(args.describePitch, &writes);
        if (args.bargraphs && args.format == Format::Ir) {
            throw Failure("--bargraphs cannot be combined with --format ir");
        }
        for (const auto& bargraph : probe.bargraphs()) {
            fBargraphPaths.push_back(bargraph.first);
        }
        fLabels = outputLabels(args, compiled, probe.outputs());
        if (compiled.eval != nullptr) {
            for (size_t ch = 0; ch < fLabels.size(); ch++) {
                fLegend.push_back("# eval out" + str(ch) + " = " + fLabels[ch]);
            }
        }
        bool sweeping = !fAxes.empty();
        fVerification.prepare(args, probe, fSchedule, fAxes, fClamps);

        fSpec.frames       = args.render;
        fSpec.block        = args.block;
        fSpec.input        = parseInputAt(args.input, args.sr, probe.inputs());
        fSpec.skip         = args.skip;
        fSpec.schedule     = fSchedule;
        fSpec.driveButtons = impulseTest;
        fSpec.limit        = args.failAbove;
        fSpec.time         = args.time;

        if (args.out) {
            refuse({{sweepFlag(args), sweeping}, {"--format ir", args.format == Format::Ir}, {"--every", args.every != 1}},
                   "", " cannot be combined with --out, which writes every frame of one render");
        }
        // .ir describes exactly one render and cannot hold a sweep at all
        if (sweeping && args.format == Format::Ir) {
            throw Failure(sweepFlag(args) + " cannot be combined with --format ir");
        }
        if (args.describe && args.format == Format::Ir) {
            throw Failure("--describe cannot be combined with --format ir");
        }
        if (args.segment) {
            double seconds = *args.segment;
            if (!(seconds > 0.0 && std::isfinite(seconds))) {
                throw Failure("--segment takes a positive number of seconds");
            }
            double frames = std::round(seconds * double(args.sr));
            if (frames < 1.0) {
                throw Failure("--segment " + plainNumber(seconds) + ": shorter than a frame at " +
                              std::to_string(args.sr) + " Hz");
            }
            fSegment = size_t(frames);
        }
        fSweepCsv = sweeping && args.format == Format::Csv;
    }

    // One render per point, then what closes the output.
    void run()
    {
        const Args& args      = fArgs;
        bool        report    = args.nonFinite == NonFiniteMode::Report;
        bool        rowsAlone = fSweepCsv || args.format == Format::Ir;
        if (fSweepCsv && !args.quiet) {
            writeLine(join(sweepHeader(), ","));
        }
        // under --quiet the annotations are the output; otherwise they
        // annotate a dump or a sweep's rows, which own stdout
        Sink annotate = Sink::beside(!args.quiet || rowsAlone);
        if (rowsAlone) {
            for (const Clamped& clamp : fClamps.all()) {
                annotate.say(clamp.line());
            }
        }
        if (fSweepCsv) {
            annotate.sayAll(fLegend);
            annotate.sayAll(fVerification.sweepHeading());
        }
        Json                  runs = Json::array();
        size_t                silentPoints = 0;
        std::vector<Measured> measured;
        TotalTiming           totalTiming;
        Optional<Disagrees>   verificationFailure;  // of the first point that disagrees, at this row
        size_t                failedRow = 0, disagreeing = 0;
        std::vector<Comparison> comparisons;
        size_t                nonFiniteRenders = 0;  // under --non-finite report

        for (size_t row = 0; row < fPoints.size(); row++) {
            const Point& point    = fPoints[row];
            Rendered     rendered = renderPoint(row, point);
            if (rendered.nonFinite) {
                nonFiniteRenders++;
            }
            if (!rendered.notes.empty()) {
                silentPoints++;
            }
            // after the bargraphs were read: --check reset renders again on this instance
            Verdict verdict = verify(row, point, rendered);
            if (verdict.failure) {
                disagreeing++;
                if (!verificationFailure) {
                    verificationFailure = verdict.failure;
                    failedRow           = row + 1;
                }
            }
            totalTiming.add(rendered.stats.timing);
            totalTiming.addPasses(rendered.passes);
            if (args.format == Format::Json) {
                runs.push(jsonRun(row, point, rendered, verdict));
            } else if (args.format == Format::Csv) {
                if (fSweepCsv) {
                    std::vector<std::string> fields = sweepRow(point, rendered);
                    for (const std::string& field : Verification::row(verdict, fFmt)) {
                        fields.push_back(field);
                    }
                    writeLine(join(fields, ","));
                    if (rendered.nonFinite) {
                        fflush(stdout);
                        annotate.sayAll(rendered.nonFinite.value.lines("row " + str(row + 1) + ": "));
                    }
                } else {
                    statistics(rendered, verdict);
                }
            }
            measured.push_back(rendered.measured);
            if (verdict.comparison) {
                comparisons.push_back(verdict.comparison.value);
            }
        }
        if (rowsAlone) {
            annotate.sayAll(totalTiming.lines(fCompiled.seconds, fPoints.size()));
        }
        // A sweep's rows show their zeros; what they do not show is why.
        if (fSweepCsv && silentPoints == fPoints.size()) {
            for (const std::string& note : silenceNotes(fProbe, fSpec.input)) {
                annotate.say("# note: " + note + " (at every sweep point)");
            }
        }
        if (fSweepCsv) {
            annotate.sayAll(fMeasures.sweepNotes(measured));
            annotate.sayAll(Verification::summary(comparisons, fFmt));
        }
        if (args.format == Format::Json) {
            Json document = documentJson(args);
            document.set("frames", args.render);
            document.set("reduce", fMeasures.reductionJson());
            document.set("runs", runs);
            describeProgram(document, args, fCompiled.eval != nullptr ? &fLabels : nullptr, fCompiled.seconds);
            printJson(document);
        }
        // every render has its row, the non-finite ones included: the exit status says there were some
        if (report && nonFiniteRenders > 0) {
            throw Failure(fPoints.size() == 1 ? std::string("render produced non-finite samples")
                                             : str(nonFiniteRenders) + " of " + str(fPoints.size()) +
                                                   " renders produced non-finite samples");
        }
        // the output above carries the details; the verdict is the exit status
        if (verificationFailure) {
            const Disagrees& first = verificationFailure.value;
            throw Failure(fAxes.empty() ? first.text() : first.atRow(failedRow, disagreeing, fPoints.size()));
        }
    }

   private:
    const Args&       fArgs;
    const Compiled&   fCompiled;
    Probe&            fProbe;
    NumberFormat      fFmt;
    Measures          fMeasures;
    std::vector<Axis> fAxes;
    std::vector<Point> fPoints;
    Schedule          fSchedule;
    Assignments       fFixed;
    Clamps            fClamps;
    std::vector<std::string> fBargraphPaths;  // for the headers
    std::vector<std::string> fLabels;  // what each output is
    std::vector<std::string> fLegend;  // the # eval lines
    Verification      fVerification;
    RenderSpec        fSpec;
    bool              fSweepCsv = false;  // a sweep printed as CSV: the rows are the output, no per-frame dump
    Optional<size_t>  fSegment;  // --segment, in frames

    // Refuses a --change-at that would change nothing, or what a render that changes cannot
    // be measured by.
    void checkChangeAt() const
    {
        if (!fArgs.changeAt) {
            return;
        }
        size_t frame = *fArgs.changeAt;
        if (fPoints.size() < 2) {
            throw Failure(
                "--change-at goes from a point to the next: it needs two points or more, of --points, --sweep or "
                "--random");
        }
        if (frame == 0 || frame >= fArgs.render) {
            throw Failure("--change-at " + str(frame) + ": it takes a frame of the render after the first, 1 to " +
                          str(fArgs.render > 0 ? fArgs.render - 1 : 0));
        }
        double hz;
        if (fArgs.describePitch && !parseDouble(*fArgs.describePitch, hz)) {
            throw Failure("--change-at cannot be combined with a control as --describe-pitch: give a frequency");
        }
    }

    // The point 'row' goes to at --change-at: the next one, the first after the last.
    const Point& nextPoint(size_t row) const { return fPoints[(row + 1) % fPoints.size()]; }

    // What the render of the point 'row' runs under: its schedule holds the writes of
    // --change-at.
    RenderSpec specOf(size_t row) const
    {
        RenderSpec spec = fSpec;
        if (fArgs.changeAt) {
            for (const auto& set : nextPoint(row).assignments) {
                Event event;
                event.path  = set.first;
                event.value = set.second;
                spec.schedule.push(*fArgs.changeAt, event);
            }
        }
        return spec;
    }

    // Whether a sweep's rows hold measures: a comparison takes the place of the three
    // statistics, not of a reduction or of descriptors.
    bool measuresInRows() const { return !fVerification.requested || fArgs.reduce.has || fArgs.describe.has; }

    // The swept controls, the measures, the bargraphs, the comparison.
    std::vector<std::string> sweepHeader() const
    {
        std::vector<std::string> header;
        for (const Axis& axis : fAxes) {
            header.push_back(axis.path);
        }
        if (measuresInRows()) {
            for (const std::string& column : fMeasures.header(fProbe.outputs())) {
                header.push_back(column);
            }
        }
        if (fArgs.bargraphs) {
            header.insert(header.end(), fBargraphPaths.begin(), fBargraphPaths.end());
        }
        if (fArgs.nonFinite == NonFiniteMode::Report) {
            header.push_back("non_finite_frame");
            header.push_back("non_finite_out");
        }
        for (const std::string& column : fVerification.header(fProbe.outputs())) {
            header.push_back(column);
        }
        return header;
    }

    // The header of the per-frame dump.
    void printFramesHeader() const
    {
        if (fArgs.format == Format::Csv) {
            std::string line = "frame";
            for (const std::string& label : fLabels) {
                line += "," + csvField(label);
            }
            if (fArgs.bargraphs) {
                for (const std::string& path : fBargraphPaths) {
                    line += "," + path;
                }
            }
            writeLine(line);
        } else if (fArgs.format == Format::Ir) {
            fputs(irHeader(fProbe.inputs(), fProbe.outputs(), fArgs.render).c_str(), stdout);
        }
    }

    // One frame of the dump.
    void printFrame(size_t frame, const std::vector<double>& samples) const
    {
        if (fArgs.format == Format::Csv) {
            std::string line = str(frame);
            for (double value : samples) {
                line += ',';
                line += fFmt.sample(value);
            }
            if (fArgs.bargraphs) {
                // read after the block this frame belongs to was computed
                for (const auto& bargraph : fProbe.bargraphs()) {
                    line += ',';
                    line += fFmt.sample(bargraph.second);
                }
            }
            writeLine(line);
        } else if (fArgs.format == Format::Ir) {
            fputs(irLine(frame, samples).c_str(), stdout);
        }
    }

    // One render from a cleared instance, its rows streamed as they come; a Failure if it fails.
    Rendered renderPoint(size_t row, const Point& point)
    {
        const Args&      args = fArgs;
        const RenderSpec spec = specOf(row);
        // --repeat N: N - 1 passes timed only, before the render that is reported,
        // each from the same state
        std::vector<Timing> timings;
        for (size_t pass = 1; pass < (args.repeat ? *args.repeat : 1); pass++) {
            prime(fProbe, fFixed, point);
            RenderStats stats = fProbe.render(spec, [](size_t, const std::vector<double>&) {});
            if (stats.timing) {
                timings.push_back(*stats.timing);
            }
        }
        prime(fProbe, fFixed, point);

        std::unique_ptr<SampleWriter> writer;
        if (args.out) {
            writer.reset(new SampleWriter(*args.out, fProbe.outputs(), args.render > args.skip ? args.render - args.skip : 0,
                                          args.compile.isDouble, args.sr));
        }
        Rendered rendered;
        rendered.dumping = !args.quiet && writer == nullptr;
        bool streaming   = rendered.dumping && args.format != Format::Json && !fSweepCsv;
        if (streaming) {
            printFramesHeader();
        }
        // the samples are collected only when something needs them
        bool wantSamples = fVerification.requested || fMeasures.needsSamples();
        if (wantSamples) {
            rendered.collected.assign(fProbe.outputs(), std::vector<double>());
        }
        size_t                     every = std::max<size_t>(args.every, 1);
        std::unique_ptr<Segmenter> segmenter;
        if (fSegment) {
            segmenter.reset(new Segmenter(*fSegment, fProbe.outputs(), args.compile.isDouble));
        }
        rendered.stats = fProbe.render(spec, [&](size_t frame, const std::vector<double>& samples) {
            if (segmenter != nullptr) {
                segmenter->push(frame, samples);
            }
            if (wantSamples) {
                for (size_t ch = 0; ch < samples.size(); ch++) {
                    rendered.collected[ch].push_back(samples[ch]);
                }
            }
            if (writer != nullptr) {
                writer->push(samples);
            }
            if (streaming && (frame - spec.skip) % every == 0) {
                printFrame(frame, samples);
            }
        });
        if (writer != nullptr) {
            writer->finish();
        }
        if (segmenter != nullptr) {
            rendered.segments = segmenter->finish();
        }
        // A non-finite sample invalidates a measurement, so the free path
        // fails on it. The .ir path must not: the reference corpus holds DSPs
        // whose expected output has NaN in it, and the artifact is what
        // filesCompare judges.
        Optional<std::pair<size_t, Located>> nonFinite;
        if (args.format != Format::Ir) {
            nonFinite = rendered.stats.firstNonFinite();
        }
        // under --non-finite report a non-finite render is a result, unless a runaway
        // that --fail-above sees comes first
        Optional<std::pair<size_t, Located>> above = rendered.stats.firstAbove();
        bool runawayFirst = above && (!nonFinite || above.value.second.frame <= nonFinite.value.second.frame);
        if (nonFinite && args.nonFinite == NonFiniteMode::Report && !runawayFirst) {
            NonFiniteRender reported;
            reported.channel   = nonFinite.value.first;
            reported.first     = nonFinite.value.second;
            reported.frames    = rendered.stats.nonFiniteFrames;
            reported.of        = args.render;
            reported.by        = writtenBy(reported.first.frame, written(fProbe.controls(), fFixed, point), spec.schedule,
                                           fProbe.controls());
            rendered.nonFinite = reported;
        } else {
            Optional<std::string> failure =
                renderFailure(rendered.stats, nonFinite, args.failAbove, args.render, fFmt,
                              [&](size_t frame) { return context(point, spec.schedule, frame); });
            if (failure) {
                throw Failure(*failure);
            }
        }
        // the cost reported is the fastest pass's
        if (!timings.empty()) {
            if (rendered.stats.timing) {
                timings.push_back(*rendered.stats.timing);
            }
            size_t fastest = 0;
            rendered.passes = Passes::of(timings, fastest);
            if (rendered.passes) {
                rendered.stats.timing = timings[fastest];
            }
        }
        // Exact silence is nearly always a gate never pressed or an input never fed.
        if (rendered.stats.isSilent()) {
            rendered.notes = silenceNotes(fProbe, spec.input);
        }
        rendered.measured  = fMeasures.measure(rendered.stats, rendered.collected, row);
        rendered.clamps    = fClamps.ofPoint(point);
        rendered.bargraphs = fProbe.bargraphs();
        return rendered;
    }

    // What a failure at a frame of this point is explained with.
    std::string context(const Point& point, const Schedule& schedule, size_t frame) const
    {
        return failureContext(frame, written(fProbe.controls(), fFixed, point), schedule, fProbe.controls());
    }

    // --compare, --ref and --check on one render, that of the point 'row'.
    Verdict verify(size_t row, const Point& point, const Rendered& rendered)
    {
        if (!fVerification.requested) {
            return Verdict();
        }
        Samples render;
        render.start    = fSpec.skip;
        render.channels = rendered.collected;
        const RenderSpec spec    = specOf(row);
        Subject          subject = {fArgs, fCompiled.factory, fProbe, spec, fFixed, point, fFmt};
        return fVerification.judge(subject, render, [&](size_t frame) { return context(point, spec.schedule, frame); });
    }

    // One render, as an entry of the document's runs.
    Json jsonRun(size_t row, const Point& point, const Rendered& rendered, const Verdict& verdict) const
    {
        Json entry = verdict.json;
        if (fArgs.nonFinite == NonFiniteMode::Report) {
            entry.set("non_finite", rendered.nonFinite ? rendered.nonFinite.value.json() : Json());
        }
        auto values = [&](const Point& of) {
            Json set = Json::object();
            for (const auto& value : applied(fProbe.controls(), of)) {
                set.set(value.first, value.second);
            }
            return set;
        };
        entry.set("set", values(point));
        if (fArgs.changeAt) {
            entry.set("change", Json::object().set("frame", *fArgs.changeAt).set("set", values(nextPoint(row))));
        }
        if (!rendered.clamps.empty()) {
            Json clamped = Json::array();
            for (const Clamped& clamp : rendered.clamps) {
                clamped.push(clamp.json());
            }
            entry.set("clamped", clamped);
        }
        if (!rendered.notes.empty()) {
            entry.set("notes", Json::strings(rendered.notes));
        }
        entry.set("window", windowJson(rendered.stats));
        // without an explicit reduction, the full statistics: a sweep with no
        // numbers is useless
        if (!fMeasures.addReduced(entry, rendered.measured)) {
            entry.set("channels", channelsJson(rendered.stats));
        }
        if (fSegment) {
            entry.set("segments", segmentsJson(rendered.segments));
        }
        fMeasures.addDescribed(entry, rendered.measured);
        if (!rendered.bargraphs.empty()) {
            Json shown = Json::object();
            for (const auto& bargraph : rendered.bargraphs) {
                shown.set(bargraph.first, bargraph.second);
            }
            entry.set("bargraphs", shown);
        }
        if (rendered.stats.timing) {
            Json timing = timingJson(*rendered.stats.timing);
            if (rendered.passes) {
                timing.set("passes", passesJson(*rendered.passes));
            }
            entry.set("timing", timing);
        }
        return entry;
    }

    // One render, as a row of a sweep.
    std::vector<std::string> sweepRow(const Point& point, const Rendered& rendered) const
    {
        // the value the render used: under --clamp the row must not claim the requested one
        std::vector<std::string> row;
        for (const auto& value : applied(fProbe.controls(), point)) {
            row.push_back(plainNumber(value.second));
        }
        if (measuresInRows()) {
            for (const std::string& column : fMeasures.row(rendered.measured, rendered.stats, fFmt)) {
                row.push_back(column);
            }
        }
        if (fArgs.bargraphs) {
            for (const auto& bargraph : rendered.bargraphs) {
                row.push_back(fFmt.sample(bargraph.second));
            }
        }
        if (fArgs.nonFinite == NonFiniteMode::Report) {
            row.push_back(rendered.nonFinite ? str(rendered.nonFinite.value.first.frame) : "");
            row.push_back(rendered.nonFinite ? str(rendered.nonFinite.value.channel) : "");
        }
        return row;
    }

    // One render, as the statistics block.
    void statistics(const Rendered& rendered, const Verdict& verdict) const
    {
        const RenderStats& stats = rendered.stats;
        // with --quiet or --out the statistics are the whole output; otherwise
        // they annotate a dump that already owns stdout
        Sink sink = Sink::beside(rendered.dumping);
        sink.say("# frames=" + str(fArgs.render) + " sr=" + std::to_string(fArgs.sr) + " window=" +
                 str(stats.windowStart) + ".." + str(stats.windowStart + stats.windowLength) + " (" +
                 str(stats.windowLength) + " frames)");
        sink.sayAll(fLegend);
        sink.sayAll(channelLines(stats, fFmt));
        if (rendered.nonFinite) {
            sink.sayAll(rendered.nonFinite.value.lines(""));
        }
        sink.sayAll(segmentLines(rendered.segments, fFmt));
        sink.sayAll(fMeasures.lines(rendered.measured, fFmt));
        for (const auto& bargraph : rendered.bargraphs) {
            sink.say("# bargraph " + bargraph.first + "=" + fFmt.sample(bargraph.second));
        }
        for (const Clamped& clamp : rendered.clamps) {
            sink.say(clamp.line());
        }
        for (const std::string& note : rendered.notes) {
            sink.say("# note: " + note);
        }
        sink.sayAll(verdict.lines);
        if (stats.timing) {
            sink.sayAll(renderTimeLines(fCompiled.seconds, *stats.timing));
        }
        if (rendered.passes) {
            sink.say(passesLine(*rendered.passes));
        }
    }
};

}  // namespace

// Compiled first: --list-params needs nothing else. The points come before the
// measures, so that the first of two errors does not depend on the program.
void runRender(const Args& args, bool impulseTest)
{
    Compiled     compiled = compileTimed(args);
    Probe        probe(compiled.factory, args.sr);
    NumberFormat fmt = numberFormat(args);
    if (args.listParams) {
        if (args.format == Format::Json) {
            Json document = documentJson(args);
            document.set("inputs", probe.inputs());
            document.set("outputs", probe.outputs());
            document.set("controls", controlsJson(probe.controls(), args.compile.isDouble));
            printJson(document);
            return;
        }
        printControls("path", probe.controls(), fmt);
        return;
    }
    std::vector<Axis>  axes;
    std::vector<Point> points;
    if (args.random) {
        drawnPoints(args, probe.controls(), buildSchedule(args), axes, points);
    } else {
        sweepPoints(args, axes, points);
    }
    Run run(args, compiled, probe, fmt, impulseTest, axes, points);
    run.run();
}
