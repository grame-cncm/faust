/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "report.h"
#include "provenance.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>

// ---------------------------------------------------------------- setup

// A compile error under --eval is rewritten for the person who typed the expressions.
Compiled compileProgram(const Args& args, bool isDouble)
{
    Compiled compiled;
    if (args.evals.empty()) {
        compiled.factory = Factory::compileFile(args.file, args.importDirs, args.compile.argv(), isDouble, args.optLevel);
        return compiled;
    }
    compiled.eval = std::make_shared<EvalProgram>(readTextFile(args.file), args.evals);
    // named after the file: that is what a control's path starts with
    std::string name = stemOf(args.file);
    try {
        compiled.factory = Factory::compileString(name, args.file, compiled.eval->source(), args.importDirs,
                                                  args.compile.argv(), isDouble, args.optLevel);
    } catch (const Failure& failure) {
        throw Failure(compiled.eval->explain(name, failure.what()));
    }
    return compiled;
}

// See report.h.
Compiled compileTimed(const Args& args)
{
    uint64_t started  = nowNanos();
    Compiled compiled = compileProgram(args, args.compile.isDouble);
    compiled.seconds  = secondsSince(started);
    return compiled;
}

// Splits at the first =: a path holds none, a value may be negative or NaN.
std::pair<std::string, double> parseAssignment(const std::string& text)
{
    size_t equal = text.find('=');
    if (equal == std::string::npos) {
        throw Failure("expected PATH=VALUE, got `" + text + "`");
    }
    std::string value = text.substr(equal + 1);
    double      parsed;
    if (!parseDouble(value, parsed)) {
        throw Failure("`" + value + "` is not a number in `" + text + "`");
    }
    return std::make_pair(text.substr(0, equal), parsed);
}

// Several of them, the first malformed one reported.
Assignments parseAssignments(const std::vector<std::string>& texts)
{
    Assignments assignments;
    for (const std::string& text : texts) {
        assignments.push_back(parseAssignment(text));
    }
    return assignments;
}

// In the order given.
std::vector<Axis> sweepAxes(const Args& args)
{
    std::vector<Axis> axes;
    for (const std::string& text : args.sweeps) {
        axes.push_back(parseAxis(text));
    }
    return axes;
}

// For the messages.
std::string sweepFlag(const Args& args)
{
    return args.points.has ? "--points" : (args.random.has ? "--random" : "--sweep");
}

// The points of --points FILE, else the cartesian product of the --sweep axes.
void sweepPoints(const Args& args, std::vector<Axis>& axes, std::vector<Point>& points)
{
    if (args.points.has) {
        const std::string& path = *args.points;
        try {
            // opened first for the system's word on why it cannot be
            FILE* file = fopen(path.c_str(), "rb");
            if (file == nullptr) {
                throw Failure(strerror(errno));
            }
            fclose(file);
            parsePoints(readTextFile(path), axes, points);
        } catch (const Failure& failure) {
            throw Failure("--points " + path + ": " + failure.what());
        }
    } else {
        axes   = sweepAxes(args);
        points = cartesian(axes);
    }
}

// A control's path without its first group, which is the program's own name when it
// declares none: two versions of a program differ there and nowhere else. The whole path
// when that would name two controls.
static std::string rootless(const Control& control, const ControlMap& controls)
{
    size_t start = control.path.find_first_not_of('/');
    size_t slash = start == std::string::npos ? start : control.path.find('/', start);
    if (slash == std::string::npos) {
        return control.path;
    }
    std::string rest = control.path.substr(slash + 1);
    return controls.resolve(rest, nullptr) != nullptr ? rest : control.path;
}

// A query that names nothing is reported by the checks that follow, as without --random.
void drawnPoints(const Args& args, const ControlMap& controls, const Schedule& schedule, std::vector<Axis>& axes,
                 std::vector<Point>& points)
{
    size_t   count;
    uint64_t seed;
    try {
        parseRandom(*args.random, count, seed);
    } catch (const Failure& failure) {
        throw Failure("--random " + *args.random + ": " + failure.what());
    }
    std::set<std::string> written;
    auto                  write = [&](const std::string& query) {
        if (const Control* control = controls.resolve(query, nullptr)) {
            written.insert(control->path);
        }
    };
    for (const auto* sets : {&args.sets, &args.setA, &args.setB}) {
        for (const auto& set : parseAssignments(*sets)) {
            write(set.first);
        }
    }
    for (const std::string& path : schedule.paramPaths()) {
        write(path);
    }
    std::vector<Range> ranges;
    for (const auto& entry : controls.all()) {
        const Control& control = entry.second;
        // one value to draw from is none (and one compiler of two keeps such a control)
        bool drawable = control.kind != ControlKind::Bargraph && control.max > control.min;
        if (!drawable || written.count(control.path) != 0) {
            continue;
        }
        Range range;
        range.path   = rootless(control, controls);
        range.toggle = control.kind == ControlKind::Button || control.kind == ControlKind::CheckButton;
        range.min    = control.min;
        range.max    = control.max;
        range.step   = control.step;
        ranges.push_back(range);
    }
    if (ranges.empty()) {
        throw Failure("--random: the program has no control left to draw");
    }
    randomPoints(ranges, count, seed, axes, points);
}

// MODE or MODE:ARGUMENT. A default pitch or path would measure the wrong thing: refused.
InputMode parseInput(const std::string& spec)
{
    size_t      colon   = spec.find(':');
    bool        hasTail = colon != std::string::npos;
    std::string head    = spec.substr(0, colon);
    std::string tail    = hasTail ? spec.substr(colon + 1) : "";
    InputMode   mode;
    if (head == "zero" && !hasTail) {
        mode.kind = InputMode::Kind::Zero;
    } else if (head == "impulse" && !hasTail) {
        mode.kind = InputMode::Kind::Impulse;
    } else if (head == "impulse") {
        mode.kind = InputMode::Kind::ImpulseChannel;
        if (!parseSize(tail, mode.channel)) {
            throw Failure("invalid channel in `--in impulse:" + tail + "`");
        }
    } else if (head == "dc" && !hasTail) {
        mode.kind = InputMode::Kind::Dc;
    } else if (head == "white") {
        mode.kind = InputMode::Kind::White;
        if (hasTail) {
            size_t seed;
            if (!parseSize(tail, seed)) {
                throw Failure("invalid seed in `--in white:" + tail + "`");
            }
            mode.seed = seed;
        }
    } else if (head == "sine") {
        if (!hasTail) {
            throw Failure("`--in sine` needs a frequency, e.g. sine:440");
        }
        mode.kind = InputMode::Kind::Sine;
        if (!parseDouble(tail, mode.hz)) {
            throw Failure("invalid frequency in `--in sine:" + tail + "`");
        }
    } else if (head == "file") {
        if (!hasTail) {
            throw Failure("`--in file` needs a path, e.g. file:target.wav");
        }
        // file:PATH or file:PATH:CH: a trailing :N is a channel
        std::string      path = tail;
        Optional<size_t> channel;
        size_t           last = tail.rfind(':');
        size_t           parsed;
        if (last != std::string::npos && parseSize(tail.substr(last + 1), parsed)) {
            path    = tail.substr(0, last);
            channel = parsed;
        }
        return InputMode::fromFile(path, channel);
    } else {
        throw Failure("unknown input mode `" + spec + "`");
    }
    return mode;
}

// See report.h.
void checkImpulseChannel(const InputMode& input, size_t inputs)
{
    if (input.kind != InputMode::Kind::ImpulseChannel || input.channel < inputs) {
        return;
    }
    std::string says;
    if (inputs == 0) {
        says = "the program has no input";
    } else if (inputs == 1) {
        says = "the program has one input, channel 0";
    } else {
        says = "the program has " + str(inputs) + " inputs, channels 0 to " + str(inputs - 1);
    }
    throw Failure("--in impulse:" + str(input.channel) + ": " + says);
}

// A file at another rate is read as if it were at --sr: said on stderr, not refused.
InputMode parseInputAt(const std::string& spec, int sr, size_t inputs)
{
    InputMode input = parseInput(spec);
    checkImpulseChannel(input, inputs);
    if (input.kind == InputMode::Kind::File && input.fileSampleRate && *input.fileSampleRate != sr) {
        fprintf(stderr, "warning: `--in %s` is recorded at %d Hz, the program runs at %d Hz (--sr)\n", spec.c_str(),
                *input.fileSampleRate, sr);
    }
    return input;
}

// With several expressions the columns are attributed by the number of outputs
// of each, which a second, tiny program computes.
// See report.h.
std::vector<std::string> outputLabels(const Args& args, const Compiled& compiled, size_t outputs)
{
    if (compiled.eval == nullptr) {
        std::vector<std::string> labels;
        for (size_t ch = 0; ch < outputs; ch++) {
            labels.push_back("out" + str(ch));
        }
        return labels;
    }
    const EvalProgram& eval = *compiled.eval;
    if (eval.exprs().size() == 1) {
        return eval.labels(std::vector<size_t>(1, outputs), outputs);
    }
    std::string              name = stemOf(args.file);
    std::shared_ptr<Factory> factory;
    try {
        factory = Factory::compileString(name, args.file, eval.aritySource(), args.importDirs, args.compile.argv(),
                                         true, 0);
    } catch (const Failure& failure) {
        throw Failure(eval.explain(name, failure.what()));
    }
    Probe      probe(factory, args.sr);
    RenderSpec spec;
    spec.frames     = 1;
    spec.input.kind = InputMode::Kind::Zero;
    std::vector<size_t> arities;
    probe.render(spec, [&arities](size_t, const std::vector<double>& samples) {
        arities.clear();
        for (double count : samples) {
            arities.push_back(static_cast<size_t>(count));
        }
    });
    return eval.labels(arities, outputs);
}

// Fails on a --precision that is neither `full` nor a count.
NumberFormat numberFormat(const Args& args)
{
    NumberFormat format;
    if (args.precision) {
        format.precision = Precision::parse(*args.precision);
    }
    format.isDouble = args.compile.isDouble;
    return format;
}

// A frame keeps the order of the flags.
Schedule buildSchedule(const Args& args)
{
    Schedule schedule;
    for (size_t i = 0; i + 1 < args.ats.size(); i += 2) {
        std::pair<size_t, Event> at = parseAt(args.ats[i], args.ats[i + 1]);
        schedule.push(at.first, at.second);
    }
    for (const std::string& text : args.notes) {
        for (const auto& note : parseNote(text)) {
            schedule.push(note.first, note.second);
        }
    }
    for (const std::string& text : args.chords) {
        for (const auto& note : parseChord(text)) {
            schedule.push(note.first, note.second);
        }
    }
    return schedule;
}

// ---------------------------------------------------------------- writes

std::string Clamped::line() const
{
    return "# clamped " + path + ": " + plainNumber(requested) + " -> " + plainNumber(applied);
}

Json Clamped::json() const
{
    return Json::object().set("path", path).set("requested", requested).set("applied", applied);
}

// NaN != NaN: a clamp of NaN must still find its point.
static bool sameBits(double a, double b)
{
    return memcmp(&a, &b, sizeof(double)) == 0;
}

bool Clamped::operator==(const Clamped& other) const
{
    return path == other.path && requested == other.requested && applied == other.applied;
}

// See report.h.
double checkValue(const ControlMap& controls, const std::string& query, double value, bool clamp,
                  std::vector<Clamped>& clamped)
{
    Write write = controls.checkWrite(query, value);
    if (!write.inRange()) {
        if (!clamp) {
            throw Failure(write.rangeError(query) + " (--clamp accepts it, clamped to the range)");
        }
        clamped.push_back({write.control->path, value, write.applied});
    }
    return write.applied;
}

// Each control a write reaches is checked against its own range.
void checkPolyValue(const PolyProbe& poly, const std::string& query, double value, bool clamp,
                    std::vector<Clamped>& clamped)
{
    for (const PolyWrite& write : poly.checkWrite(query, value)) {
        if (write.write.inRange()) {
            continue;
        }
        if (!clamp) {
            throw Failure(write.write.rangeError(query) + " " + write.place() +
                          " (--clamp accepts it, clamped to the range)");
        }
        Clamped record = {write.write.control->path, value, write.write.applied};
        // a control written by --set and again by an --at is one clamp
        if (std::find(clamped.begin(), clamped.end(), record) == clamped.end()) {
            clamped.push_back(record);
        }
    }
}

// A clamp remembers the index of its axis: ofPoint() matches it to a point's value.
void Clamps::checkAxes(const ControlMap& controls, const std::vector<Axis>& sweep, bool clamp)
{
    for (size_t index = 0; index < sweep.size(); index++) {
        std::vector<Clamped> ofAxis;
        for (double value : sweep[index].values) {
            checkValue(controls, sweep[index].path, value, clamp, ofAxis);
        }
        for (const Clamped& record : ofAxis) {
            axes.push_back(std::make_pair(index, record));
        }
    }
}

void Clamps::checkOtherAxes(const ControlMap& controls, const std::vector<Axis>& sweep, bool clamp)
{
    Clamps other;
    other.checkAxes(controls, sweep, clamp);
    for (const auto& record : other.axes) {
        if (std::find(axes.begin(), axes.end(), record) == axes.end()) {
            axes.push_back(record);
        }
    }
}

std::vector<Clamped> Clamps::all() const
{
    std::vector<Clamped> all = fixed;
    for (const auto& axis : axes) {
        all.push_back(axis.second);
    }
    return all;
}

std::vector<Clamped> Clamps::ofPoint(const Point& point) const
{
    std::vector<Clamped> clamps = fixed;
    for (const auto& axis : axes) {
        if (axis.first < point.assignments.size() &&
            sameBits(point.assignments[axis.first].second, axis.second.requested)) {
            clamps.push_back(axis.second);
        }
    }
    return clamps;
}

// A query that does not resolve keeps its value: the checks have reported it.
Assignments applied(const ControlMap& controls, const Point& point)
{
    Assignments values;
    for (const auto& assignment : point.assignments) {
        double value = assignment.second;
        try {
            value = controls.checkWrite(assignment.first, value).applied;
        } catch (const Failure&) {
        }
        values.push_back(std::make_pair(assignment.first, value));
    }
    return values;
}

// --set then the point, in order, what does not resolve left out.
Assignments written(const ControlMap& controls, const Assignments& fixed, const Point& point)
{
    Assignments all = fixed;
    all.insert(all.end(), point.assignments.begin(), point.assignments.end());
    Assignments values;
    for (const auto& assignment : all) {
        try {
            Write write = controls.checkWrite(assignment.first, assignment.second);
            values.push_back(std::make_pair(write.control->path, write.applied));
        } catch (const Failure&) {
        }
    }
    return values;
}

// See report.h.
void prime(Probe& probe, const Assignments& fixed, const Point& point)
{
    probe.reset();
    for (const auto& assignment : fixed) {
        probe.set(assignment.first, assignment.second);
    }
    for (const auto& assignment : point.assignments) {
        probe.set(assignment.first, assignment.second);
    }
}

// ---------------------------------------------------------------- said

// fwrite: a line may hold anything, NUL excepted.
void writeLine(const std::string& line)
{
    fwrite(line.data(), 1, line.size(), stdout);
    fputc('\n', stdout);
}

void Sink::say(const std::string& line) const
{
    if (fStderr) {
        fprintf(stderr, "%s\n", line.c_str());
    } else {
        writeLine(line);
    }
}

void Sink::sayAll(const std::vector<std::string>& lines) const
{
    for (const std::string& line : lines) {
        say(line);
    }
}

// A text in a column of that width.
static std::string padded(const std::string& text, size_t width, bool left)
{
    std::string padding(text.size() < width ? width - text.size() : 0, ' ');
    return left ? text + padding : padding + text;
}

// One row of --list-params.
static std::string controlRow(const std::string& path, const std::string& kind, const std::string& init,
                              const std::string& min, const std::string& max, const std::string& step)
{
    return padded(path, 44, true) + " " + padded(kind, 9, true) + " " + padded(init, 10, false) + " " +
           padded(min, 10, false) + " " + padded(max, 10, false) + " " + padded(step, 10, false);
}

// A control's numbers live at the program's width: sample(), not computed().
void printControls(const std::string& title, const ControlMap& controls, const NumberFormat& fmt)
{
    writeLine(controlRow(title, "kind", "init", "min", "max", "step"));
    for (const auto& entry : controls.all()) {
        const Control& control = entry.second;
        // a control's numbers live at the program's width
        writeLine(controlRow(control.path, controlKindName(control.kind), fmt.sample(control.init),
                             fmt.sample(control.min), fmt.sample(control.max), fmt.sample(control.step)));
    }
}

// The shortest text at the program's width, read back as a number, whatever --precision says.
Json controlsJson(const ControlMap& controls, bool isDouble)
{
    NumberFormat width;
    width.isDouble = isDouble;
    auto number    = [&width](double value) {
        double parsed;
        return Json(parseDouble(width.sample(value), parsed) ? parsed : value);
    };
    Json list = Json::array();
    for (const auto& entry : controls.all()) {
        const Control& control = entry.second;
        list.push(Json::object()
                      .set("path", control.path)
                      .set("kind", controlKindName(control.kind))
                      .set("init", number(control.init))
                      .set("min", number(control.min))
                      .set("max", number(control.max))
                      .set("step", number(control.step)));
    }
    return list;
}

// peak_at comes after the older fields, for readers keyed on them.
std::vector<std::string> channelLines(const RenderStats& stats, const NumberFormat& fmt)
{
    std::vector<std::string> lines;
    for (size_t ch = 0; ch < stats.channels.size(); ch++) {
        const ChannelStats& channel = stats.channels[ch];
        // peak_at comes last, and subnormal only when there is one
        std::string line = "# out" + str(ch) + ": peak=" + fmt.sample(channel.peak) + " rms=" +
                           fmt.computed(channel.rms) + " dc=" + fmt.computed(channel.dc) +
                           " finite=" + (channel.finite ? "yes" : "no") +
                           " peak_at=" + (channel.peakAt ? str(*channel.peakAt) : "none");
        if (channel.subnormalAt) {
            line += " subnormal=" + str(channel.subnormal) + " subnormal_at=" + str(*channel.subnormalAt);
        }
        lines.push_back(line);
    }
    return lines;
}

// One object per output.
Json channelsJson(const RenderStats& stats)
{
    Json channels = Json::array();
    for (const ChannelStats& c : stats.channels) {
        channels.push(Json::object()
                          .set("peak", c.peak)
                          .set("rms", c.rms)
                          .set("dc", c.dc)
                          .set("peak_at", c.peakAt)
                          .set("subnormal", c.subnormal)
                          .set("subnormal_at", c.subnormalAt));
    }
    return channels;
}

// See report.h.
std::vector<std::string> segmentLines(const std::vector<RenderStats>& segments, const NumberFormat& fmt)
{
    std::vector<std::string> lines;
    for (size_t k = 0; k < segments.size(); k++) {
        const RenderStats&       segment  = segments[k];
        std::string              head     = "# segment " + str(k) + " " + str(segment.windowStart) + ".." +
                               str(segment.windowStart + segment.windowLength) + " ";
        std::vector<std::string> channels = channelLines(segment, fmt);
        for (size_t ch = 0; ch < channels.size(); ch++) {
            const ChannelStats& channel = segment.channels[ch];
            lines.push_back(head + channels[ch].substr(2) +
                            (channel.firstNonFinite ? " non_finite_at=" + str(channel.firstNonFinite.value.frame) : ""));
        }
    }
    return lines;
}

// See report.h.
Json segmentsJson(const std::vector<RenderStats>& segments)
{
    Json all = Json::array();
    for (const RenderStats& segment : segments) {
        Json channels = Json::array();
        for (const ChannelStats& c : segment.channels) {
            Optional<size_t> firstNonFinite;
            if (c.firstNonFinite) {
                firstNonFinite = c.firstNonFinite.value.frame;
            }
            channels.push(Json::object()
                              .set("peak", c.peak)
                              .set("rms", c.rms)
                              .set("dc", c.dc)
                              .set("peak_at", c.peakAt)
                              .set("subnormal", c.subnormal)
                              .set("subnormal_at", c.subnormalAt)
                              .set("first_non_finite", firstNonFinite));
        }
        all.push(Json::object()
                     .set("start", segment.windowStart)
                     .set("frames", segment.windowLength)
                     .set("non_finite_frames", segment.nonFiniteFrames)
                     .set("channels", channels));
    }
    return all;
}

// The window the statistics are over.
Json windowJson(const RenderStats& stats)
{
    return Json::object().set("start", stats.windowStart).set("frames", stats.windowLength);
}

// The version of the format, what was probed, at what rate.
Json documentJson(const Args& args)
{
    return Json::object()
        .set("schema_version", 1)
        .set("provenance", provenanceJson())
        .set("dsp", args.file)
        .set("sr", args.sr);
}

// See report.h.
void describeProgram(Json& document, const Args& args, const std::vector<std::string>* evalLabels,
                     double compileSeconds)
{
    if (evalLabels != nullptr) {
        document.set("eval", Json::strings(*evalLabels));
    }
    if (args.time) {
        document.set("timing", Json::object().set("compile_s", compileSeconds));
    }
}

// See report.h.
void printJson(const Json& document)
{
    writeLine(document.pretty());
}

// See report.h. Nothing computed: the compilation alone.
std::vector<std::string> timeLines(double compileSeconds, const Timing& timing,
                                   const std::function<std::string(const WorstBlock&)>& worstName)
{
    std::vector<std::string> lines = {"# time: compile " + humanSeconds(compileSeconds)};
    if (timing.blocks == 0) {
        return lines;
    }
    lines.push_back("# time: compute " + humanSeconds(timing.computeSeconds) + " for " +
                    humanSeconds(timing.audioSeconds()) + " of audio (" + str(timing.frames) + " frames in " +
                    str(timing.blocks) + " block" + (timing.blocks == 1 ? "" : "s") + "): " +
                    threeDigits(timing.realtimeFactor()) + "x real time");
    if (timing.worst) {
        const WorstBlock& worst = *timing.worst;
        lines.push_back("# time: worst block: " + worstName(worst) + ", " + str(worst.frames) + " frames in " +
                        humanSeconds(worst.seconds) + ", " +
                        threeDigits(100.0 * *timing.worstBudgetFraction()) + "% of its " +
                        humanSeconds(timing.budgetSeconds(worst.frames)) + " budget");
    }
    return lines;
}

// A render names its worst block by frame.
std::vector<std::string> renderTimeLines(double compileSeconds, const Timing& timing)
{
    return timeLines(compileSeconds, timing, [](const WorstBlock& worst) { return "frame " + str(worst.frame); });
}

// worst_block is null when nothing was computed.
Json timingJson(const Timing& timing, const Optional<double>& compileSeconds)
{
    Json json = Json::object()
                    .set("compute_s", timing.computeSeconds)
                    .set("audio_s", timing.audioSeconds())
                    .set("frames", timing.frames)
                    .set("blocks", timing.blocks)
                    .set("realtime_factor", timing.realtimeFactor());
    if (timing.worst) {
        const WorstBlock& worst = *timing.worst;
        json.set("worst_block", Json::object()
                                    .set("frame", worst.frame)
                                    .set("frames", worst.frames)
                                    .set("seconds", worst.seconds)
                                    .set("budget_s", timing.budgetSeconds(worst.frames))
                                    .set("budget_fraction", *timing.worstBudgetFraction()));
    } else {
        json.set("worst_block", Json());
    }
    if (compileSeconds) {
        json.set("compile_s", *compileSeconds);
    }
    return json;
}

// See report.h.
std::string passesLine(const Passes& passes)
{
    return "# time: " + str(passes.count) + " passes: compute min " + humanSeconds(passes.min) + ", median " +
           humanSeconds(passes.median) + ", max " + humanSeconds(passes.max) + ", spread " +
           threeDigits(100.0 * passes.spread()) + "%";
}

// See report.h.
Json passesJson(const Passes& passes)
{
    return Json::object()
        .set("count", passes.count)
        .set("min_s", passes.min)
        .set("median_s", passes.median)
        .set("max_s", passes.max)
        .set("spread", passes.spread());
}

void TotalTiming::addPasses(const Optional<Passes>& passes)
{
    if (passes) {
        fPasses = passes;
    }
}

// A render that was not timed adds nothing.
void TotalTiming::add(const Optional<Timing>& timing)
{
    if (!timing) {
        return;
    }
    if (fTotal) {
        fTotal.value.absorb(*timing);
    } else {
        fTotal = *timing;
    }
}

std::vector<std::string> TotalTiming::lines(double compileSeconds, size_t renders) const
{
    std::vector<std::string> lines;
    if (!fTotal) {
        return lines;
    }
    if (renders > 1) {
        lines.push_back("# time: " + str(renders) + " renders");
    }
    for (const std::string& line : renderTimeLines(compileSeconds, *fTotal)) {
        lines.push_back(line);
    }
    if (fPasses) {
        lines.push_back(passesLine(*fPasses));
    }
    return lines;
}

// Facts, not guesses: a gate never pressed, an input never fed.
std::vector<std::string> silenceNotes(const Probe& probe, const InputMode& input)
{
    std::vector<std::string> notes = {"every output is exactly zero over the window"};
    std::vector<std::string> released;
    for (const auto& entry : probe.controlValues()) {
        ControlKind kind = entry.first->kind;
        if ((kind == ControlKind::Button || kind == ControlKind::CheckButton) && entry.second == 0.0) {
            released.push_back(entry.first->path);
        }
    }
    if (!released.empty()) {
        notes.push_back("buttons and checkboxes at 0: " + join(released, " "));
    }
    if (input.kind == InputMode::Kind::Zero && probe.inputs() > 0) {
        notes.push_back("input is `zero` and the program has " + str(probe.inputs()) + " input(s)");
    }
    return notes;
}

// ---------------------------------------------------------------- failures

// See report.h.
Optional<std::string> renderFailure(const RenderStats& stats, const Optional<std::pair<size_t, Located>>& nonFinite,
                                    const Optional<double>& failAbove, size_t frames, const NumberFormat& fmt,
                                    const FrameContext& context)
{
    Optional<std::pair<size_t, Located>> above = stats.firstAbove();
    if (above && (!nonFinite || above.value.second.frame <= nonFinite.value.second.frame)) {
        std::string later;
        if (nonFinite) {
            later = "\n  the render turns non-finite at frame " + str(nonFinite.value.second.frame) + ", out" +
                    str(nonFinite.value.first) + " (" + nonFiniteName(nonFinite.value.second.value) + ")";
        }
        const Located& located = above.value.second;
        return std::string("a sample exceeds --fail-above " + plainNumber(failAbove.has ? *failAbove : 0.0) +
                           "\n  first: frame " + str(located.frame) + ", out" + str(above.value.first) + " = " +
                           fmt.sample(located.value) + later + context(located.frame));
    }
    if (!nonFinite) {
        return Optional<std::string>();
    }
    const Located& located = nonFinite.value.second;
    return std::string("render produced non-finite samples\n  first: frame " + str(located.frame) + ", out" +
                       str(nonFinite.value.first) + " (" + nonFiniteName(located.value) + "); " +
                       str(stats.nonFiniteFrames) + " of " + str(frames) + " frames affected" +
                       context(located.frame));
}

// See report.h.
void WrittenBy::record(const std::string& path, double value)
{
    for (auto& entry : then) {
        if (entry.first == path) {
            entry.second = value;
            return;
        }
    }
    then.push_back(std::make_pair(path, value));
}

void WrittenBy::scheduled(size_t at, const std::string& path, double value)
{
    record(path, value);
    Event event;
    event.frame = at;
    event.path  = path;
    event.value = value;
    lastEvent   = event;
}

std::vector<std::string> WrittenBy::lines() const
{
    std::vector<std::string> out;
    if (then.empty()) {
        out.push_back("controls then: all at their initial values");
    } else {
        std::vector<std::string> listed;
        for (const auto& entry : then) {
            listed.push_back(entry.first + "=" + plainNumber(entry.second));
        }
        out.push_back("controls written by then: " + join(listed, " "));
    }
    if (lastEvent) {
        out.push_back("last scheduled write before it: frame " + str(lastEvent.value.frame) + ", " +
                      lastEvent.value.path + "=" + plainNumber(lastEvent.value.value));
    }
    return out;
}

std::string WrittenBy::text() const
{
    std::string out;
    for (const std::string& line : lines()) {
        out += "\n  " + line;
    }
    return out;
}

// See report.h.
std::vector<std::string> NonFiniteRender::lines(const std::string& tag) const
{
    std::vector<std::string> out = {"# non-finite: " + tag + "frame " + str(first.frame) + ", out" + str(channel) +
                                    " (" + nonFiniteName(first.value) + "); " + str(frames) + " of " + str(of) +
                                    " frames affected"};
    for (const std::string& line : by.lines()) {
        out.push_back("# non-finite: " + tag + line);
    }
    return out;
}

Json NonFiniteRender::json() const
{
    Json controls = Json::object();
    for (const auto& entry : by.then) {
        controls.set(entry.first, entry.second);
    }
    Json last;
    if (by.lastEvent) {
        last = Json::object()
                   .set("frame", by.lastEvent.value.frame)
                   .set("path", by.lastEvent.value.path)
                   .set("value", by.lastEvent.value.value);
    }
    return Json::object()
        .set("frame", first.frame)
        .set("output", channel)
        .set("value", nonFiniteName(first.value))
        .set("frames", frames)
        .set("controls", controls)
        .set("last_scheduled_write", last);
}

// Written controls first, then the scheduled writes up to the frame.
std::string failureContext(size_t frame, const Assignments& writtenBefore, const Schedule& schedule,
                           const ControlMap& controls)
{
    return writtenBy(frame, writtenBefore, schedule, controls).text();
}

// See report.h.
WrittenBy writtenBy(size_t frame, const Assignments& writtenBefore, const Schedule& schedule,
                    const ControlMap& controls)
{
    WrittenBy by;
    for (const auto& entry : writtenBefore) {
        by.record(entry.first, entry.second);
    }
    for (const ParamWrite& write : schedule.paramWrites()) {
        if (write.frame > frame) {
            break;
        }
        try {
            Write checked = controls.checkWrite(write.path, write.value);
            by.scheduled(write.frame, checked.control->path, checked.applied);
        } catch (const Failure&) {
        }
    }
    return by;
}

// See report.h.
std::string polyFailureContext(size_t frame, const Assignments& fixed, const Schedule& schedule, const PolyProbe& poly)
{
    // where a broadcast write lands: every voice's control, the effect's, or both
    auto landing = [&poly](const std::string& query, double value) {
        Assignments lands;
        try {
            for (const PolyWrite& write : poly.checkWrite(query, value)) {
                lands.push_back(std::make_pair(write.write.control->path, write.write.applied));
            }
        } catch (const Failure&) {
        }
        return lands;
    };
    WrittenBy by;
    for (const auto& entry : fixed) {
        for (const auto& land : landing(entry.first, entry.second)) {
            by.record(land.first, land.second);
        }
    }
    for (const ParamWrite& write : schedule.paramWrites()) {
        if (write.frame > frame) {
            break;
        }
        for (const auto& land : landing(write.path, write.value)) {
            by.scheduled(write.frame, land.first, land.second);
        }
    }
    std::string text = by.text();
    auto        held = schedule.notesHeldAt(frame);
    if (held.empty()) {
        text += "\n  notes held then: none";
    } else {
        std::vector<std::string> listed;
        for (const auto& note : held) {
            listed.push_back(std::to_string(note.first) + " (on at frame " + str(note.second) + ")");
        }
        text += "\n  notes held then: " + join(listed, ", ");
    }
    return text;
}

// ---------------------------------------------------------------- measures

// See report.h.
Measures::Measures(const Args& args, size_t outputs, size_t window, int sampleRate)
    : fF0(args.f0), fSampleRate(sampleRate), fWindow(window), fSkip(args.skip), fEvery(args.describeEvery)
{
    if (args.reduce) {
        fReduction = parseReduction(*args.reduce);
    }
    fSettings.hopSeconds = args.describeHop;
    fSettings.fft        = args.describeFft;
    fSettings.spl        = args.describeSpl;
    if (!args.lufsWeights.empty()) {
        fSettings.weights = args.lufsWeights;
    }
    if (args.describe) {
        fDescriptors = parseDescriptors(*args.describe);
        checkDescriptors(fDescriptors, fSettings, outputs, window, fSampleRate);
        auto compared = std::find_if(fDescriptors.begin(), fDescriptors.end(),
                                     [](const Descriptor& descriptor) { return descriptor.needsPitch(); });
        if (compared != fDescriptors.end() && !args.describePitch) {
            throw Failure("`" + compared->name() +
                          "` compares the render with the pitch asked: give it with --describe-pitch, in Hz or as "
                          "the control that asks for it");
        }
        if (compared == fDescriptors.end() && args.describePitch) {
            throw Failure(
                "--describe-pitch is the pitch `pitch`, `clarity`, `noise`, `noise-band`, `vibrato` and "
                "`vibrato-rate` compare the render with; none is asked");
        }
        if (fEvery) {
            checkEvery(fDescriptors, *fEvery, window, fSampleRate);
        }
    }
}

// See report.h.
void Measures::ask(const Optional<std::string>& pitch, const Writes* writes)
{
    if (!pitch) {
        return;
    }
    double hz;
    if (parseDouble(*pitch, hz)) {
        fInitial.assign(writes != nullptr ? writes->points.size() : 1, hz);
    } else if (writes != nullptr) {
        askControl(*pitch, *writes);
    } else {
        throw Failure("--describe-pitch `" + *pitch +
                      "` is not a frequency in Hz: with --nvoices, every voice has its own controls");
    }
    // every pitch asked in the window, over all the points
    auto within = [this](size_t frame) { return std::min(frame > fSkip ? frame - fSkip : 0, fWindow); };
    std::vector<AskedPitch> asked;
    for (double initial : fInitial) {
        AskedPitch one = {0, fWindow, initial};
        for (const auto& write : fPitchWrites) {
            one.to = within(write.first);
            asked.push_back(one);
            one = {one.to, fWindow, write.second};
        }
        asked.push_back(one);
    }
    checkPitch(fDescriptors, asked, fWindow, fSampleRate);
}

// The control that asks for the pitch, with its unit before it or told by its name: key,
// note and midi are MIDI keys.
void Measures::askControl(const std::string& pitch, const Writes& writes)
{
    std::string query = pitch;
    bool        hertz = startsWith(pitch, "hz:"), midi = startsWith(pitch, "midi:");
    if (hertz || midi) {
        query = pitch.substr(pitch.find(':') + 1);
    }
    const Control* control;
    try {
        control = &writes.controls.writable(query);
    } catch (const Failure& failure) {
        throw Failure("--describe-pitch: " + std::string(failure.what()));
    }
    if (!hertz && !midi) {
        std::string label = lower(control->path.substr(control->path.rfind('/') + 1));
        midi              = label == "key" || label == "note" || label == "midi";
    }
    auto hz = [midi](double value) { return midi ? 440.0 * exp2((value - 69.0) / 12.0) : value; };
    // the values the control takes, clamped as the render clamps them
    auto written = [&](const std::string& path, double value, double& asked) {
        Write write = writes.controls.checkWrite(path, value);
        if (write.control->path != control->path) {
            return false;
        }
        asked = hz(write.applied);
        return true;
    };
    double before = hz(control->init);
    for (const auto& set : writes.fixed) {
        written(set.first, set.second, before);
    }
    for (const Point& point : writes.points) {
        double asked = before;
        for (const auto& set : point.assignments) {
            written(set.first, set.second, asked);
        }
        fInitial.push_back(asked);
    }
    for (const ParamWrite& write : writes.schedule.paramWrites()) {
        double asked;
        if (written(write.path, write.value, asked)) {
            fPitchWrites.push_back(std::make_pair(write.frame, asked));
        }
    }
}

std::vector<double> Measures::asked(size_t point) const
{
    std::vector<double> track;
    if (fInitial.empty()) {
        return track;
    }
    double hz   = fInitial[point];
    size_t next = 0;
    for (size_t frame = fSkip; frame < fSkip + fWindow; frame++) {
        for (; next < fPitchWrites.size() && fPitchWrites[next].first <= frame; next++) {
            hz = fPitchWrites[next].second;
        }
        track.push_back(hz);
    }
    return track;
}

// Without the last digits of a product: 0.15, not 0.15000000000000002.
double Measures::startOf(size_t k) const
{
    return round(double(k) * *fEvery * 1e9) / 1e9;
}

// What a sweep's row says of a followed descriptor, after its name, before the number of
// stretches without a value (missing).
static const char* kExtremes[] = {"min", "min_at", "max", "max_at"};

std::vector<double> Measures::extremes(const Followed& followed) const
{
    std::pair<size_t, double> least, most;
    if (!followed.extremes(least, most)) {
        return std::vector<double>(4, std::numeric_limits<double>::quiet_NaN());
    }
    return {least.second, startOf(least.first), most.second, startOf(most.first)};
}

// null without a reduction.
Json Measures::reductionJson() const
{
    return fReduction ? Json(reductionName(*fReduction)) : Json();
}

bool Measures::needsSamples() const
{
    if (!fDescriptors.empty()) {
        return true;
    }
    return fReduction && (*fReduction == Reduction::F0 || *fReduction == Reduction::Sfdr ||
                          *fReduction == Reduction::Thd);
}

std::vector<std::string> Measures::header(size_t outputs) const
{
    std::vector<std::string> header;
    for (size_t ch = 0; ch < outputs; ch++) {
        if (fReduction) {
            header.push_back(std::string(reductionName(*fReduction)) + "_out" + str(ch));
        } else if (fDescriptors.empty()) {
            header.push_back("peak_out" + str(ch));
            header.push_back("rms_out" + str(ch));
            header.push_back("dc_out" + str(ch));
        }
    }
    for (const Descriptor& descriptor : fDescriptors) {
        header.push_back(descriptor.name());
    }
    for (const Descriptor& descriptor : fDescriptors) {
        if (fEvery && descriptor.isFollowed()) {
            for (const char* of : kExtremes) {
                header.push_back(descriptor.name() + "_" + of);
            }
            header.push_back(descriptor.name() + "_missing");
        }
    }
    return header;
}

// One output, reduced to one number: the JSON and CSV paths cannot disagree.
static double reduceChannel(Reduction reduction, const RenderStats& stats, size_t ch, const Channels& collected,
                            double sr, const Optional<double>& f0)
{
    double fundamental = f0.has ? *f0 : 0.0;
    switch (reduction) {
        case Reduction::Rms:
            return stats.channels[ch].rms;
        case Reduction::Peak:
            return stats.channels[ch].peak;
        case Reduction::Energy:
            return stats.channels[ch].rms * stats.channels[ch].rms * double(stats.windowLength);
        case Reduction::Dc:
            return stats.channels[ch].dc;
        case Reduction::F0:
            return dominantFrequency(collected[ch], sr);
        case Reduction::Sfdr:
            return sfdrDb(collected[ch], sr, fundamental);
        default:
            return thdDb(collected[ch], sr, fundamental);
    }
}

Measured Measures::measure(const RenderStats& stats, const Channels& collected, size_t point) const
{
    Measured measured;
    if (fReduction) {
        std::vector<double> values;
        for (size_t ch = 0; ch < stats.channels.size(); ch++) {
            values.push_back(reduceChannel(*fReduction, stats, ch, collected, fSampleRate, fF0));
        }
        measured.reduced = values;
    }
    if (!fDescriptors.empty()) {
        std::vector<double> pitch = asked(point);
        measured.described        = describe(collected, fSampleRate, fDescriptors, fSettings, pitch);
        if (fEvery) {
            measured.followed = follow(collected, fSampleRate, fDescriptors, fSettings, pitch, *fEvery);
        }
    }
    return measured;
}

// See report.h.
std::vector<std::string> Measures::row(const Measured& measured, const RenderStats& stats,
                                       const NumberFormat& fmt) const
{
    std::vector<std::string> row;
    if (measured.reduced && fReduction) {
        // a peak is a sample's magnitude; the others are computed
        for (double value : *measured.reduced) {
            row.push_back(*fReduction == Reduction::Peak ? fmt.sample(value) : fmt.computed(value));
        }
    } else if (fDescriptors.empty()) {
        for (const ChannelStats& channel : stats.channels) {
            row.push_back(fmt.sample(channel.peak));
            row.push_back(fmt.computed(channel.rms));
            row.push_back(fmt.computed(channel.dc));
        }
    }
    for (double value : measured.described) {
        row.push_back(fmt.computed(value));
    }
    for (const Followed& followed : measured.followed) {
        for (double value : extremes(followed)) {
            row.push_back(fmt.computed(value));
        }
        row.push_back(str(followed.missing()));
    }
    return row;
}

bool Measures::addReduced(Json& entry, const Measured& measured) const
{
    if (!fReduction || !measured.reduced) {
        return false;
    }
    entry.set(reductionName(*fReduction), Json::numbers(*measured.reduced));
    return true;
}

void Measures::addDescribed(Json& entry, const Measured& measured) const
{
    if (fDescriptors.empty()) {
        return;
    }
    Json object = Json::object();
    for (size_t k = 0; k < fDescriptors.size(); k++) {
        object.set(fDescriptors[k].name(), measured.described[k]);
    }
    entry.set("describe", object);
    if (!fEvery) {
        return;
    }
    Json starts = Json::array(), descriptors = Json::object(), every = Json::object();
    for (size_t k = 0; k < stretches(fWindow, *fEvery, fSampleRate); k++) {
        starts.push(startOf(k));
    }
    for (const Followed& followed : measured.followed) {
        Json one = Json::object(), values = Json::array();
        for (const Optional<double>& value : followed.values) {
            values.push(value);
        }
        one.set("values", values);
        std::vector<double> figures = extremes(followed);
        for (size_t k = 0; k < figures.size(); k++) {
            one.set(kExtremes[k], figures[k]);
        }
        one.set("missing", followed.missing());
        descriptors.set(followed.descriptor.name(), one);
    }
    every.set("seconds", *fEvery);
    every.set("at", starts);
    every.set("descriptors", descriptors);
    entry.set("describe_every", every);
}

// Why a descriptor has no value: NaN, or the -inf of an integrated loudness that no block
// reaches (a gate, not a level). False when it has one.
static bool whyNoValue(const Descriptor& descriptor, double value, std::string& what, std::string& why)
{
    if (descriptor.kind == Descriptor::Kind::Lufs && value == -std::numeric_limits<double>::infinity()) {
        what = "-inf";
        why  = "every 400 ms block is below the absolute gate (-70 LUFS)";
        return true;
    }
    if (!std::isnan(value)) {
        return false;
    }
    what = "NaN";
    switch (descriptor.kind) {
        case Descriptor::Kind::Decay:
            why = "not reached before the window ends (or the window is silent)";
            break;
        case Descriptor::Kind::Centroid:
            why = "its stretch holds no energy above the second bin";
            break;
        case Descriptor::Kind::Width:
            why = "both outputs are silent over its stretch";
            break;
        case Descriptor::Kind::Roughness:
            why = "nothing in its stretch is above the threshold of hearing (see --describe-spl)";
            break;
        case Descriptor::Kind::Sharpness:
            why = "its stretch has no loudness (see --describe-spl)";
            break;
        case Descriptor::Kind::Pitch:
            why = "no clear pitch within 120 cents of the one asked";
            break;
        case Descriptor::Kind::Clarity:
            why = "its stretch is silent, or asks no steady pitch";
            break;
        case Descriptor::Kind::T60:
            why = "it does not fall by 50 dB, or still rings when its stretch ends (or is silent)";
            break;
        case Descriptor::Kind::ClickAt:
            why = "no jump is 6 dB above those around it: there is no click";
            break;
        case Descriptor::Kind::Noise:
        case Descriptor::Kind::NoiseBand:
            why = "its stretch is silent, or asks no steady pitch";
            break;
        case Descriptor::Kind::Vibrato:
            why = "fewer than half of its windows have a clear pitch within 120 cents of the one asked, or "
                  "nothing moves from 0.5 to 20 Hz";
            break;
        case Descriptor::Kind::VibratoRate:
            why = "there is no vibrato of 1 cent or more to time";
            break;
        case Descriptor::Kind::Tremolo:
            why = "its stretch is silent, or nothing moves from 0.5 to 20 Hz";
            break;
        case Descriptor::Kind::TremoloRate:
            why = "there is no tremolo of 0.1 dB or more to time";
            break;
        case Descriptor::Kind::Lra:
            why = "no 3 s block is above its gates (-70 LUFS, then -20 LU)";
            break;
        default:
            why = "the window is silent";
            break;
    }
    return true;
}

std::vector<std::string> Measures::lines(const Measured& measured, const NumberFormat& fmt) const
{
    std::vector<std::string> lines;
    if (fDescriptors.empty()) {
        return lines;
    }
    std::vector<std::string> pairs;
    for (size_t k = 0; k < fDescriptors.size(); k++) {
        pairs.push_back(fDescriptors[k].name() + "=" + fmt.computed(measured.described[k]));
    }
    lines.push_back("# describe " + join(pairs, " "));
    for (size_t k = 0; k < fDescriptors.size(); k++) {
        std::string what, why;
        if (whyNoValue(fDescriptors[k], measured.described[k], what, why)) {
            lines.push_back("# note: " + fDescriptors[k].name() + " is " + what + ": " + why);
        }
    }
    if (fEvery) {
        for (const std::string& line : everyLines(measured.followed, fmt)) {
            lines.push_back(line);
        }
    }
    return lines;
}

// The values of each stretch, then the extremes of each descriptor and where they are, and
// on how many stretches it has no value.
std::vector<std::string> Measures::everyLines(const std::vector<Followed>& followed, const NumberFormat& fmt) const
{
    std::vector<std::string> lines;
    for (size_t k = 0; k < stretches(fWindow, *fEvery, fSampleRate); k++) {
        std::vector<std::string> pairs;
        for (const Followed& f : followed) {
            if (f.values[k]) {
                pairs.push_back(f.descriptor.name() + "=" + fmt.computed(*f.values[k]));
            }
        }
        if (!pairs.empty()) {
            lines.push_back("# every " + str(k) + " " + plainNumber(startOf(k)) + ".." + plainNumber(startOf(k + 1)) +
                            " " + join(pairs, " "));
        }
    }
    for (const Followed& f : followed) {
        std::string         name    = f.descriptor.name();
        std::vector<double> figures = extremes(f);
        size_t              missing = f.missing();
        if (!std::isnan(figures[0])) {
            lines.push_back("# every " + name + ": min=" + fmt.computed(figures[0]) + " at " +
                            plainNumber(figures[1]) + ", max=" + fmt.computed(figures[2]) + " at " +
                            plainNumber(figures[3]));
        }
        std::string what, why;
        if (missing > 0 && whyNoValue(f.descriptor, std::numeric_limits<double>::quiet_NaN(), what, why)) {
            size_t count = std::count_if(f.values.begin(), f.values.end(),
                                         [](const Optional<double>& value) { return value.has; });
            lines.push_back("# note: " + name + " is " + what + " on " + str(missing) + " of " + str(count) +
                            " stretch(es): " + why);
        }
    }
    return lines;
}

std::vector<std::string> Measures::sweepNotes(const std::vector<Measured>& all) const
{
    std::vector<std::string> notes;
    for (size_t k = 0; k < fDescriptors.size(); k++) {
        // the first point without a value says what and why
        size_t      count = 0;
        std::string what, why;
        for (const Measured& measured : all) {
            std::string thisWhat, thisWhy;
            if (whyNoValue(fDescriptors[k], measured.described[k], thisWhat, thisWhy)) {
                if (count++ == 0) {
                    what = thisWhat;
                    why  = thisWhy;
                }
            }
        }
        if (count > 0) {
            notes.push_back("# note: " + fDescriptors[k].name() + " is " + what + " at " + str(count) + " of " +
                            str(all.size()) + " point(s): " + why);
        }
    }
    return notes;
}
