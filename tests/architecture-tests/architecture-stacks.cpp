// check-architecture-stacks: the stacks of objects the architectures build,
// with their real classes, in each precision of FAUSTFLOAT and for the sample
// types of their hosts.
//
// A sample adapter makes the samples of a buffer depend on its place in the
// stack: above it they are the host's, below it FAUSTFLOAT. An object that
// gives buffers to the DSP it decorates must therefore be below it, unless the
// host has FAUSTFLOAT samples. Each stack below is built as its architecture
// builds it, around DSPs with a state, and computes host blocks of 1 to 10000
// frames; every sample must equal the same DSP computed directly, and no frame
// past the host buffers may be written. Run it under AddressSanitizer too: a
// buffer read with the wrong sample type is read past its end.
//
// - juce-dsp.h, portaudio-dsp.h, rtaudio-dsp.h, bela.cpp: a dsp_adapter around
//   the DSP when the device has fewer channels, with the buffer size of each
//   (4096, the device buffer, the Bela block); float hosts, float FAUSTFLOAT.
// - juce-plugin.cpp, juce-standalone.cpp: FaustHostAdapter, hosts of float and
//   double samples, in place, with fewer, as many and more channels.
// - max-msp64.cpp: a dsp_sample_adapter<FAUSTFLOAT, double> when FAUSTFLOAT is
//   float; with MC_VERSION, createChannelAdapter<double> around the DSP.
// - faustgen~: FAUSTFLOAT double, a DSP of float samples in a
//   dsp_sample_adapter<float, double>, a dsp_adapter above it.
//
// Each stack decorates a plain DSP, the polyphonic one of the -nvoices -effect
// architectures, timed_dsp(dsp_sequencer(mydsp_poly, effect)), its voices
// always on, and the one of the -nvoices architectures without -effect and
// without MIDI timestamps, mydsp_poly in a decorator_dsp, one note played then
// released at its init. Each one
// runs again with an empty block before each block, given as its architecture
// gives blocks: the samples must be the same, and the empty block must read no
// input and write no output.

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "faust/dsp/dsp-adapter.h"
#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/juce-dsp-adapter.h"
#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/timed-dsp.h"

std::list<GUI*> GUI::fGuiList;
ztimedmap       GUI::gTimedZoneMap;

namespace {

// A DSP of REAL samples, given FAUSTFLOAT** like every DSP: a recursion on an
// input, plus the same value delayed by 3 frames, on each output.
template <typename REAL>
struct Probe : dsp {
    int                 fInputs;
    int                 fOutputs;
    std::vector<double> fState;
    std::vector<double> fDelay;
    int                 fPos  = 0;
    int                 fRate = 0;

    Probe(int inputs, int outputs)
        : fInputs(inputs), fOutputs(outputs), fState(outputs), fDelay(3 * outputs)
    {
    }

    int  getNumInputs() override { return fInputs; }
    int  getNumOutputs() override { return fOutputs; }
    int  getSampleRate() override { return fRate; }
    void buildUserInterface(UI*) override {}
    void metadata(Meta*) override {}
    void init(int rate) override { instanceInit(rate); }
    void instanceInit(int rate) override
    {
        instanceConstants(rate);
        instanceClear();
    }
    void instanceConstants(int rate) override { fRate = rate; }
    void instanceResetUserInterface() override {}
    void instanceClear() override
    {
        std::fill(fState.begin(), fState.end(), 0.);
        std::fill(fDelay.begin(), fDelay.end(), 0.);
        fPos = 0;
    }
    Probe* clone() override { return new Probe(fInputs, fOutputs); }

    void compute(int count, FAUSTFLOAT** inputs_, FAUSTFLOAT** outputs_) override
    {
        REAL** inputs  = reinterpret_cast<REAL**>(inputs_);
        REAL** outputs = reinterpret_cast<REAL**>(outputs_);
        for (int i = 0; i < count; ++i) {
            for (int chan = 0; chan < fOutputs; ++chan) {
                double in               = (fInputs > 0) ? double(inputs[chan % fInputs][i]) : 1.;
                fState[chan]            = 0.5 * fState[chan] + in + 0.125 * chan;
                double old              = fDelay[3 * chan + fPos];
                fDelay[3 * chan + fPos] = fState[chan];
                outputs[chan][i]        = REAL(fState[chan] + 0.25 * old);
            }
            fPos = (fPos + 1) % 3;
        }
    }
    void compute(double, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        compute(count, inputs, outputs);
    }
};

// mydsp_poly with MIDI-controlled voices, a note played then released at its first init (the
// external of max-msp64.cpp initializes its DSP, then the channel adapter initializes it again):
// the voice in release is freed only when its level falls, which the probe never lets happen
struct ReleasedNote : decorator_dsp {
    mydsp_poly* fPoly;
    bool        fPlayed = false;
    explicit ReleasedNote(mydsp_poly* poly) : decorator_dsp(poly), fPoly(poly) {}
    void init(int sample_rate) override
    {
        decorator_dsp::init(sample_rate);
        if (!fPlayed) {
            fPoly->keyOn(0, 60, 100);
            fPoly->keyOff(0, 60);
            fPlayed = true;
        }
    }
};

// The DSPs a stack decorates, 2 inputs and 2 outputs
enum Inner { kPlain, kPoly, kReleased };

::dsp* makeInner(Inner inner)
{
    if (inner == kPlain) {
        return new Probe<FAUSTFLOAT>(2, 2);
    }
    if (inner == kPoly) {
        return new timed_dsp(
            new dsp_sequencer(new mydsp_poly(new Probe<FAUSTFLOAT>(2, 2), 2, false, true),
                              new Probe<FAUSTFLOAT>(2, 2)));
    }
    // As the -nvoices architectures without -effect and without MIDI timestamps (juce-plugin.cpp
    // keeps it in a decorator_dsp): neither a dsp_sequencer nor a timed_dsp, which give no slice
    // of an empty block, stands between the host and mydsp_poly
    return new decorator_dsp(
        new ReleasedNote(new mydsp_poly(new Probe<FAUSTFLOAT>(2, 2), 2, true, true)));
}

const char* innerName(Inner inner)
{
    return inner == kPlain ? "DSP" : inner == kPoly ? "poly + effect" : "poly, a note released";
}

// An empty block before each block
bool gEmpties = false;

// The host input of channel 'chan' at frame 'frame': exact in float
double input(int chan, int frame)
{
    return double((frame * (chan + 3)) % 17 - 8) / 8.;
}

const int  kRate     = 48000;
const int  kGuard    = 8;
const long kSentinel = -12345;

int gCases = 0, gFailures = 0;

// How a driver calls compute: without a date, with -1 (timestamps in frames), with its clock
enum { kUndated, kDatedInFrames, kDatedInUsec };

// The outputs of 'reference', computed directly in one block on the host inputs (zero beyond
// 'hw_inputs'), as REAL samples
template <typename REAL>
std::vector<std::vector<REAL>> direct(::dsp* reference, int frames, int hw_inputs)
{
    int ins = reference->getNumInputs(), outs = reference->getNumOutputs();
    std::vector<std::vector<REAL>> in(ins, std::vector<REAL>(frames)),
        out(outs, std::vector<REAL>(frames));
    std::vector<REAL*> in_ptrs, out_ptrs;
    for (int chan = 0; chan < ins; ++chan) {
        for (int i = 0; i < frames; ++i) {
            in[chan][i] = (chan < hw_inputs) ? REAL(input(chan, i)) : REAL(0);
        }
        in_ptrs.push_back(in[chan].data());
    }
    for (int chan = 0; chan < outs; ++chan) {
        out_ptrs.push_back(out[chan].data());
    }
    reference->init(kRate);
    reference->compute(frames, reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data()),
                       reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data()));
    delete reference;
    return out;
}

const std::vector<int> kBlocks = {1,   15,  16,   17,   63,   64,    65, 511,
                                  512, 513, 4095, 4096, 4097, 10000, 3};

int totalFrames()
{
    int total = 0;
    for (int block : kBlocks) {
        total += block;
    }
    return total;
}

void report(const std::string& stack, long wrong, const std::string& first)
{
    const std::string name = stack + (gEmpties ? ", after empty blocks" : "");
    ++gCases;
    if (wrong) {
        ++gFailures;
        std::printf("FAIL %s: %ld wrong samples, first at %s\n", name.c_str(), wrong,
                    first.c_str());
    } else {
        std::printf("ok   %s\n", name.c_str());
    }
}

// A stack with separate host input and output buffers of HOST samples: the outputs of the host
// are the first 'hw_outputs' outputs of 'expected'
template <typename HOST, typename REAL>
void checkSeparate(const std::string& name, ::dsp* stack, int hw_inputs, int hw_outputs,
                   const std::vector<std::vector<REAL>>& expected, int dated)
{
    stack->init(kRate);
    long        wrong = 0;
    std::string first;
    int         start = 0;
    for (int count : kBlocks) {
        if (gEmpties) {
            // A computed frame would read these inputs and write these outputs
            std::vector<std::vector<HOST>> in(hw_inputs, std::vector<HOST>(kGuard, HOST(0.75)));
            std::vector<std::vector<HOST>> out(hw_outputs,
                                               std::vector<HOST>(kGuard, HOST(kSentinel)));
            std::vector<HOST*>             in_ptrs, out_ptrs;
            for (int chan = 0; chan < hw_inputs; ++chan) {
                in_ptrs.push_back(in[chan].data());
            }
            for (int chan = 0; chan < hw_outputs; ++chan) {
                out_ptrs.push_back(out[chan].data());
            }
            FAUSTFLOAT** ins  = reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data());
            FAUSTFLOAT** outs = reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data());
            if (dated == kDatedInFrames) {
                stack->compute(-1, 0, ins, outs);
            } else if (dated == kDatedInUsec) {
                stack->compute(start * 1000000. / kRate, 0, ins, outs);
            } else {
                stack->compute(0, ins, outs);
            }
            for (int chan = 0; chan < hw_inputs; ++chan) {
                if (std::count(in[chan].begin(), in[chan].end(), HOST(0.75)) != kGuard &&
                    wrong++ == 0) {
                    first = "input " + std::to_string(chan) + " changed by an empty block";
                }
            }
            for (int chan = 0; chan < hw_outputs; ++chan) {
                if (std::count(out[chan].begin(), out[chan].end(), HOST(kSentinel)) != kGuard &&
                    wrong++ == 0) {
                    first = "output " + std::to_string(chan) + " written by an empty block";
                }
            }
        }
        std::vector<std::vector<HOST>> in(hw_inputs,
                                          std::vector<HOST>(count + kGuard, HOST(kSentinel)));
        std::vector<std::vector<HOST>> out(hw_outputs,
                                           std::vector<HOST>(count + kGuard, HOST(kSentinel)));
        std::vector<HOST*>             in_ptrs, out_ptrs;
        for (int chan = 0; chan < hw_inputs; ++chan) {
            for (int i = 0; i < count; ++i) {
                in[chan][i] = HOST(input(chan, start + i));
            }
            in_ptrs.push_back(in[chan].data());
        }
        for (int chan = 0; chan < hw_outputs; ++chan) {
            out_ptrs.push_back(out[chan].data());
        }
        FAUSTFLOAT** ins  = reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data());
        FAUSTFLOAT** outs = reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data());
        if (dated == kDatedInFrames) {
            stack->compute(-1, count, ins, outs);
        } else if (dated == kDatedInUsec) {
            stack->compute(start * 1000000. / kRate, count, ins, outs);
        } else {
            stack->compute(count, ins, outs);
        }
        for (int chan = 0; chan < hw_outputs; ++chan) {
            for (int i = 0; i < count + kGuard; ++i) {
                // The output is converted to the sample type of the host
                double want =
                    (i < count) ? double(HOST(expected[chan][start + i])) : double(kSentinel);
                if (double(out[chan][i]) != want && wrong++ == 0) {
                    first = "output " + std::to_string(chan) + ", frame " +
                            std::to_string(start + i) + (i < count ? "" : " (past the block)") +
                            ": " + std::to_string(double(out[chan][i])) + " instead of " +
                            std::to_string(want);
                }
            }
        }
        for (int chan = 0; chan < hw_inputs; ++chan) {
            if (in[chan][count] != HOST(kSentinel) && wrong++ == 0) {
                first = "input " + std::to_string(chan) + " written";
            }
        }
        start += count;
    }
    delete stack;
    report(name, wrong, first);
}

// The drivers: a dsp_adapter when the device has fewer channels than the DSP
void checkDrivers(Inner inner)
{
    // The drivers give float buffers: they compile with FAUSTFLOAT float only
    if (!std::is_same<FAUSTFLOAT, float>::value) {
        return;
    }
    struct Driver {
        const char* name;
        int         buffer;
        int         dated;
    };
    const Driver drivers[] = {{"juce-dsp.h", 4096, kDatedInFrames},
                              {"portaudio-dsp.h, rtaudio-dsp.h", 512, kDatedInUsec},
                              {"bela.cpp", 16, kUndated}};
    for (const Driver& driver : drivers) {
        for (int hw : {1, 2}) {
            auto   expected = direct<FAUSTFLOAT>(makeInner(inner), totalFrames(), hw);
            ::dsp* stack    = makeInner(inner);
            if (stack->getNumInputs() > hw || stack->getNumOutputs() > hw) {
                stack = new dsp_adapter(stack, hw, hw, driver.buffer);
            }
            checkSeparate<float>(std::string(driver.name) + ", " + innerName(inner) + ", device " +
                                     std::to_string(hw) + " x " + std::to_string(hw),
                                 stack, hw, hw, expected, driver.dated);
        }
    }
}

// max-msp64.cpp: Max gives double samples, the channels of the DSP
void checkMax(Inner inner)
{
    auto   expected = direct<FAUSTFLOAT>(makeInner(inner), totalFrames(), 2);
    ::dsp* stack    = makeInner(inner);
    if (sizeof(FAUSTFLOAT) == 4) {
        stack = new dsp_sample_adapter<FAUSTFLOAT, double>(stack);
    }
    checkSeparate<double>(std::string("max-msp64.cpp, ") + innerName(inner), stack, 2, 2, expected,
                          kUndated);

    // MC_VERSION: the external keeps the DSP, the channel adapter borrows it; the multichannel
    // input has 1 to 3 channels, the outputs are those of the DSP, the vector size 64
    for (int hw : {1, 2, 3}) {
        auto   mc_expected = direct<FAUSTFLOAT>(makeInner(inner), totalFrames(), hw);
        ::dsp* dsp         = makeInner(inner);
        dsp->init(kRate);
        ::dsp* adapter = createChannelAdapter<double>(dsp, hw, dsp->getNumOutputs(), 64, false);
        checkSeparate<double>(std::string("max-msp64.cpp -mc, ") + innerName(inner) + ", " +
                                  std::to_string(hw) + " Max input channels",
                              adapter, hw, 2, mc_expected, kUndated);
        delete dsp;
    }
}

// faustgen~: FAUSTFLOAT double, the DSP in float in a sample adapter, a dsp_adapter above it
void checkFaustgen()
{
    // faustgen~ is compiled with FAUSTFLOAT double
    if (!std::is_same<FAUSTFLOAT, double>::value) {
        return;
    }
    for (int hw : {1, 2}) {
        auto   expected = direct<float>(new Probe<float>(2, 2), totalFrames(), hw);
        ::dsp* dsp      = new dsp_sample_adapter<float, double>(new Probe<float>(2, 2));
        dsp->init(kRate);
        ::dsp* stack = (hw < 2) ? new dsp_adapter(dsp, hw, dsp->getNumOutputs(), 4096, false) : dsp;
        checkSeparate<double>("faustgen~, DSP in float, " + std::to_string(hw) + " Max inputs",
                              stack, hw, 2, expected, kUndated);
        if (stack != dsp) {
            delete dsp;
        }
    }
}

// FaustHostAdapter: in place in a juce::AudioBuffer of HOST samples, with fewer, as many and
// more channels than the DSP; outputs the DSP does not have are cleared
template <typename HOST>
void checkJuce(Inner inner)
{
    for (int hw : {1, 2, 3}) {
        auto        expected = direct<FAUSTFLOAT>(makeInner(inner), totalFrames(), hw);
        ::dsp*      dsp      = makeInner(inner);
        long        wrong    = 0;
        std::string first;
        int         start = 0;
        dsp->init(kRate);
        // The adapters of FaustHostAdapter read the DSP when they are deleted: it goes first
        std::unique_ptr<FaustHostAdapter> host(new FaustHostAdapter());
        for (int count : kBlocks) {
            if (gEmpties) {
                // An empty block in a buffer whose frames must not change
                juce::AudioBuffer<HOST> empty(hw, kGuard);
                for (int chan = 0; chan < hw; ++chan) {
                    for (int i = 0; i < kGuard; ++i) {
                        empty.getWritePointer(chan, 0)[i] = HOST(kSentinel);
                    }
                }
                host->compute(dsp, empty, 0, 0, hw, hw);
                for (int chan = 0; chan < hw; ++chan) {
                    const HOST* frames = empty.getReadPointer(chan, 0);
                    if (std::count(frames, frames + kGuard, HOST(kSentinel)) != kGuard &&
                        wrong++ == 0) {
                        first = "channel " + std::to_string(chan) + " written by an empty block";
                    }
                }
            }
            juce::AudioBuffer<HOST> buffer(hw, count);
            for (int chan = 0; chan < hw; ++chan) {
                for (int i = 0; i < count; ++i) {
                    buffer.getWritePointer(chan, 0)[i] = HOST(input(chan, start + i));
                }
            }
            host->compute(dsp, buffer, 0, count, hw, hw);
            for (int chan = 0; chan < hw; ++chan) {
                for (int i = 0; i < count; ++i) {
                    double want  = (chan < 2) ? double(HOST(expected[chan][start + i])) : 0.;
                    double value = double(buffer.getReadPointer(chan, 0)[i]);
                    if (value != want && wrong++ == 0) {
                        first = "channel " + std::to_string(chan) + ", frame " +
                                std::to_string(start + i) + ": " + std::to_string(value) +
                                " instead of " + std::to_string(want);
                    }
                }
            }
            start += count;
        }
        host.reset();
        delete dsp;
        report(std::string("FaustHostAdapter, host ") +
                   (std::is_same<HOST, float>::value ? "float" : "double") + ", " +
                   innerName(inner) + ", " + std::to_string(hw) + " channels",
               wrong, first);
    }
}

}  // namespace

int main()
{
    for (bool empties : {false, true}) {
        gEmpties = empties;
        for (Inner inner : {kPlain, kPoly, kReleased}) {
            checkDrivers(inner);
            checkJuce<float>(inner);
            checkJuce<double>(inner);
            checkMax(inner);
        }
        checkFaustgen();
    }
    std::printf("%d stacks, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
