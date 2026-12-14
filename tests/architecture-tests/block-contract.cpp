// check-block-contract: the contract of every object of the architecture that
// computes in blocks, checked the same way on each.
//
// Each object of the list decorates probes: DSPs with a state (a recursion and
// a delay), which record the longest block they receive. For blocks of 1,
// B - 1, B, B + 1, 2B + 1 and 10000 frames, B being the buffer of the object
// (4096 when it has none), two such blocks in a row must
//
// - read and write only the host buffers: the frames after the outputs keep a
//   sentinel, the inputs are not changed, and the test runs under
//   AddressSanitizer;
// - give exactly the samples of the same frames computed in short blocks, for
//   the objects whose output does not depend on how the block is cut (a
//   down-sampler cuts in multiples of its factor);
// - never give a probe more than B frames at once, when the object has buffers;
// - change nothing on an empty block: with an empty block before each block,
//   plain or dated, the samples are the same, and the empty block reads no
//   input and writes no output.
//
// A new object of the architecture is checked by adding one line to the list.
// With an argument, only the objects whose name contains it are checked.

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "faust/dsp/dsp-adapter.h"
#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/dsp-tools.h"
#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/proxy-dsp.h"
#include "faust/dsp/timed-dsp.h"

std::list<GUI*> GUI::fGuiList;
ztimedmap       GUI::gTimedZoneMap;

namespace {

// What the probes of one object saw
struct Trace {
    int fLongest = 0;
};

// Each output: a recursion on an input (1 without inputs), plus the same value
// delayed by 3 frames. A slice computed on the wrong frames, or a state that
// does not carry from one slice to the next, changes the output.
struct Probe : default_dsp {
    int                 fInputs;
    int                 fOutputs;
    Trace*              fTrace;
    std::vector<double> fState;
    std::vector<double> fDelay;  // 3 frames per output
    int                 fPos = 0;

    Probe(int inputs, int outputs, Trace* trace)
        : fInputs(inputs), fOutputs(outputs), fTrace(trace), fState(outputs), fDelay(3 * outputs)
    {}

    int  getNumInputs() override { return fInputs; }
    int  getNumOutputs() override { return fOutputs; }
    int  getSampleRate() override { return 48000; }
    void init(int) override { instanceClear(); }
    void instanceInit(int) override { instanceClear(); }
    void instanceClear() override
    {
        std::fill(fState.begin(), fState.end(), 0.);
        std::fill(fDelay.begin(), fDelay.end(), 0.);
        fPos = 0;
    }
    Probe* clone() override { return new Probe(fInputs, fOutputs, fTrace); }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        fTrace->fLongest = (std::max)(fTrace->fLongest, count);
        for (int i = 0; i < count; ++i) {
            for (int chan = 0; chan < fOutputs; ++chan) {
                double in    = (fInputs > 0) ? double(inputs[chan % fInputs][i]) : 1.;
                fState[chan] = 0.5 * fState[chan] + in + 0.125 * chan;
                double old   = fDelay[3 * chan + fPos];
                fDelay[3 * chan + fPos] = fState[chan];
                outputs[chan][i] = FAUSTFLOAT(fState[chan] + 0.25 * old);
            }
            fPos = (fPos + 1) % 3;
        }
    }
    void compute(double, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        compute(count, inputs, outputs);
    }
};

// The host samples of the sample adapter have the other precision
typedef std::conditional<std::is_same<FAUSTFLOAT, float>::value, double, float>::type OTHER;

// mydsp_poly with MIDI-controlled voices, a note played then released at its init: the voice in
// release is freed only when its level falls, which the probe never lets happen
struct ReleasedNote : decorator_dsp {
    mydsp_poly* fPoly;
    explicit ReleasedNote(mydsp_poly* poly) : decorator_dsp(poly), fPoly(poly) {}
    void init(int sample_rate) override
    {
        decorator_dsp::init(sample_rate);
        fPoly->keyOn(0, 60, 100);
        fPoly->keyOff(0, 60);
    }
};

struct Entry {
    const char*                     name;
    int                             buffer;       // frames of its buffers, 0 without
    int                             granularity;  // the short blocks of the reference
    bool                            other;        // host samples of the other precision
    std::function<::dsp*(Trace*)>   make;
};

int gCases = 0, gFailures = 0;

void fail(const std::string& what)
{
    if (gFailures++ < 20) std::printf("FAIL %s\n", what.c_str());
}

const int   kGuard    = 8;
const float kSentinel = -12345.f;

// The host input of channel 'chan' at frame 'frame'
double input(int chan, int frame)
{
    unsigned x = unsigned(frame) * 2654435761u + unsigned(chan) * 40503u;
    return double((x >> 9) % 2001) / 1000. - 1.;
}

// An empty block, plain or dated, given buffers of kGuard frames: a computed frame would read
// their inputs, which would change the state of a probe, and write their outputs
template <typename HOST>
void emptyBlock(::dsp* object, bool dated, const std::string& name)
{
    int ins = object->getNumInputs(), outs = object->getNumOutputs();
    std::vector<std::vector<HOST>> in(ins, std::vector<HOST>(kGuard, HOST(0.75)));
    std::vector<std::vector<HOST>> out(outs, std::vector<HOST>(kGuard, HOST(kSentinel)));
    std::vector<HOST*> in_ptrs, out_ptrs;
    for (int chan = 0; chan < ins; ++chan) in_ptrs.push_back(in[chan].data());
    for (int chan = 0; chan < outs; ++chan) out_ptrs.push_back(out[chan].data());
    FAUSTFLOAT** inputs  = reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data());
    FAUSTFLOAT** outputs = reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data());
    if (dated) {
        object->compute(-1, 0, inputs, outputs);
    } else {
        object->compute(0, inputs, outputs);
    }
    for (int chan = 0; chan < ins; ++chan) {
        if (std::count(in[chan].begin(), in[chan].end(), HOST(0.75)) != kGuard) {
            fail(name + ": an empty block changed input " + std::to_string(chan));
            break;
        }
    }
    for (int chan = 0; chan < outs; ++chan) {
        if (std::count(out[chan].begin(), out[chan].end(), HOST(kSentinel)) != kGuard) {
            fail(name + ": an empty block wrote output " + std::to_string(chan));
            break;
        }
    }
}

// 'frames' frames through 'object', in blocks of 'block' frames, each one after an empty block
// when 'empties' is true: the outputs, by channel
template <typename HOST>
std::vector<std::vector<HOST>> render(::dsp* object, int frames, int block, const std::string& name,
                                      bool empties = false)
{
    int ins = object->getNumInputs(), outs = object->getNumOutputs();
    std::vector<std::vector<HOST>> result(outs, std::vector<HOST>(frames));
    for (int offset = 0; offset < frames; offset += block) {
        int count = (std::min)(block, frames - offset);
        // Plain and dated in turn
        if (empties) emptyBlock<HOST>(object, (offset / block) % 2 == 1, name);
        std::vector<std::vector<HOST>> in(ins, std::vector<HOST>(count));
        std::vector<std::vector<HOST>> out(outs, std::vector<HOST>(count + kGuard, HOST(kSentinel)));
        std::vector<HOST*> in_ptrs, out_ptrs;
        for (int chan = 0; chan < ins; ++chan) {
            for (int i = 0; i < count; ++i) in[chan][i] = HOST(input(chan, offset + i));
            in_ptrs.push_back(in[chan].data());
        }
        for (int chan = 0; chan < outs; ++chan) out_ptrs.push_back(out[chan].data());
        object->compute(count, reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data()),
                        reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data()));
        for (int chan = 0; chan < ins; ++chan) {
            for (int i = 0; i < count; ++i) {
                if (in[chan][i] != HOST(input(chan, offset + i))) {
                    fail(name + ": block of " + std::to_string(count) + " frames changed input " + std::to_string(chan));
                    break;
                }
            }
        }
        for (int chan = 0; chan < outs; ++chan) {
            for (int i = count; i < count + kGuard; ++i) {
                if (out[chan][i] != HOST(kSentinel)) {
                    fail(name + ": block of " + std::to_string(count) + " frames wrote past output " + std::to_string(chan));
                    break;
                }
            }
            std::copy(out[chan].begin(), out[chan].begin() + count, result[chan].begin() + offset);
        }
    }
    return result;
}

template <typename HOST>
void check(const Entry& entry)
{
    int buffer = entry.buffer ? entry.buffer : 4096;
    for (int length : {1, buffer - 1, buffer, buffer + 1, 2 * buffer + 1, 10000}) {
        // A length the object can cut like the reference
        length = (std::max)(entry.granularity, length - length % entry.granularity);
        std::string name = std::string(entry.name) + ", blocks of " + std::to_string(length);

        Trace trace, ref_trace, empty_trace;
        std::unique_ptr<::dsp> object(entry.make(&trace));
        std::unique_ptr<::dsp> reference(entry.make(&ref_trace));
        std::unique_ptr<::dsp> with_empties(entry.make(&empty_trace));
        object->init(48000);
        reference->init(48000);
        with_empties->init(48000);

        auto got      = render<HOST>(object.get(), 2 * length, length, name);
        auto expected = render<HOST>(reference.get(), 2 * length, entry.granularity, name + " (reference)");
        auto empties  = render<HOST>(with_empties.get(), 2 * length, length, name + ", after empty blocks", true);

        for (const auto* outputs : {&got, &empties}) {
            ++gCases;
            const char* what = (outputs == &got) ? "" : ", after empty blocks";
            for (size_t chan = 0; chan < outputs->size(); ++chan) {
                const auto& out  = (*outputs)[chan];
                auto        diff = std::mismatch(out.begin(), out.end(), expected[chan].begin());
                if (diff.first != out.end()) {
                    size_t frame = size_t(diff.first - out.begin());
                    fail(name + what + ": channel " + std::to_string(chan) + ", frame " + std::to_string(frame) +
                         ": " + std::to_string(double(*diff.first)) + " instead of " +
                         std::to_string(double(*diff.second)));
                    break;
                }
            }
        }
        if (entry.buffer) {
            ++gCases;
            if (trace.fLongest > entry.buffer) {
                fail(name + ": a probe received " + std::to_string(trace.fLongest) + " frames at once, buffers of " +
                     std::to_string(entry.buffer));
            }
        }
    }
}

}  // namespace

// With an argument, only the objects whose name contains it
int main(int argc, char* argv[])
{
    const std::vector<Entry> entries = {
        {"dsp_sequencer", 4096, 1, false,
         [](Trace* t) { return new dsp_sequencer(new Probe(2, 2, t), new Probe(2, 2, t)); }},
        {"dsp_parallelizer", 0, 1, false,
         [](Trace* t) { return new dsp_parallelizer(new Probe(1, 2, t), new Probe(2, 1, t)); }},
        {"dsp_splitter", 4096, 1, false,
         [](Trace* t) { return new dsp_splitter(new Probe(1, 2, t), new Probe(4, 2, t)); }},
        {"dsp_merger", 4096, 1, false,
         [](Trace* t) { return new dsp_merger(new Probe(1, 4, t), new Probe(2, 2, t)); }},
        {"dsp_recursiver", 1, 1, false,
         [](Trace* t) { return new dsp_recursiver(new Probe(2, 2, t), new Probe(1, 1, t)); }},
        {"dsp_crossfader", 4096, 1, false,
         [](Trace* t) { return new dsp_crossfader(new Probe(2, 2, t), new Probe(2, 2, t)); }},
        {"dsp_adapter (host 1 x 1, DSP 2 x 2)", 4096, 1, false,
         [](Trace* t) { return new dsp_adapter(new Probe(2, 2, t), 1, 1, 4096); }},
        {"dsp_adapter (host 3 x 3, DSP 2 x 2)", 0, 1, false,
         [](Trace* t) { return new dsp_adapter(new Probe(2, 2, t), 3, 3, 4096); }},
        {"dsp_sample_adapter (host of the other precision)", 4096, 1, true,
         [](Trace* t) { return new dsp_sample_adapter<FAUSTFLOAT, OTHER>(new Probe(2, 2, t)); }},
        {"createChannelAdapter (host 1 x 1 of the other precision, DSP 2 x 2)", 64, 1, true,
         [](Trace* t) { return createChannelAdapter<OTHER>(new Probe(2, 2, t), 1, 1, 64); }},
        {"dsp_down_sampler x2", 4096, 2, false,
         [](Trace* t) { std::string e; return createSRAdapter<FAUSTFLOAT>(new Probe(2, 2, t), e, 2, 0, 1); }},
        {"dsp_up_sampler x4", 4096, 1, false,
         [](Trace* t) { std::string e; return createSRAdapter<FAUSTFLOAT>(new Probe(2, 2, t), e, 0, 4, 1); }},
        {"mydsp_poly (2 voices always on)", 4096, 1, false,
         [](Trace* t) { return new mydsp_poly(new Probe(2, 2, t), 2, false, true); }},
        {"mydsp_poly followed by an effect", 4096, 1, false,
         [](Trace* t) {
             return new dsp_sequencer(new mydsp_poly(new Probe(2, 2, t), 2, false, true), new Probe(2, 2, t));
         }},
        {"mydsp_poly (a note released)", 4096, 1, false,
         [](Trace* t) { return new ReleasedNote(new mydsp_poly(new Probe(2, 2, t), 2, true, true)); }},
        {"timed_dsp", 0, 1, false, [](Trace* t) { return new timed_dsp(new Probe(2, 2, t)); }},
        {"smoothing_dsp", 0, 1, false, [](Trace* t) { return new smoothing_dsp_linear(new Probe(2, 2, t), 0.01, 4); }},
    };

    int checked = 0;
    for (const Entry& entry : entries) {
        if (argc > 1 && std::string(entry.name).find(argv[1]) == std::string::npos) continue;
        ++checked;
        int failures = gFailures;
        if (entry.other) {
            check<OTHER>(entry);
        } else {
            check<FAUSTFLOAT>(entry);
        }
        std::printf("%s %s\n", gFailures == failures ? "ok  " : "FAIL", entry.name);
    }
    std::printf("%d objects, %d cases, %d failures\n", checked, gCases, gFailures);
    return gFailures ? 1 : 0;
}
