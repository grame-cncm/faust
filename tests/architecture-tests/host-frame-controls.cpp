/*
    Controls timestamped in frames in the blocks of FaustHostAdapter.

    The JUCE architectures put a timed_dsp at the top of the DSP and compute it with
   FaustHostAdapter, which dates each block -1: the MIDI controls of the block are timestamped in
   frames. Without an adapter, FaustHostAdapter computes a block of any length in a single call, so
   that timed_dsp applies each control at its frame, also beyond the 4096 frames of the adapter
   buffers (offline renders). Under an adapter, a block longer than its buffers reaches timed_dsp in
   slices dated -1: only blocks of at most 4096 frames are checked there. FaustHostAdapter is
   compiled with the stand-in of juce-stub/JuceLibraryCode/JuceHeader.h.

    The test only uses the dsp interface, so that it also runs on the headers of another checkout.
*/

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "faust/dsp/dsp-adapter.h"
#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/juce-dsp-adapter.h"
#include "faust/dsp/timed-dsp.h"

std::list<GUI*> GUI::fGuiList;
ztimedmap       GUI::gTimedZoneMap;

// The other sample type, for the sample adapter
typedef std::conditional<std::is_same<FAUSTFLOAT, float>::value, double, float>::type OTHER;

static const int kSampleRate = 48000;

static int gCases    = 0;
static int gFailures = 0;

static unsigned gSeed = 12345;
static unsigned rnd()
{
    gSeed = gSeed * 1103515245u + 12345u;
    return (gSeed >> 16) & 0x7fff;
}

// The methods every test DSP needs
struct TestDSP : public dsp {
    int  fRate = 0;
    int  getSampleRate() override { return fRate; }
    void init(int sample_rate) override { instanceInit(sample_rate); }
    void instanceInit(int sample_rate) override
    {
        instanceConstants(sample_rate);
        instanceResetUserInterface();
        instanceClear();
    }
    void instanceConstants(int sample_rate) override { fRate = sample_rate; }
    void instanceResetUserInterface() override {}
    void instanceClear() override {}
    void metadata(Meta*) override {}
    void buildUserInterface(UI*) override {}
};

// Two controls a and b: the first output is a + 100 * b, the second one its opposite
struct ControlDSP : public TestDSP {
    FAUSTFLOAT fA = 0;
    FAUSTFLOAT fB = 0;
    int        getNumInputs() override { return 0; }
    int        getNumOutputs() override { return 2; }
    void       buildUserInterface(UI* ui) override
    {
        ui->addNumEntry("a", &fA, 0, 0, 99, 1);
        ui->addNumEntry("b", &fB, 0, 0, 99, 1);
    }
    void        instanceResetUserInterface() override { fA = fB = 0; }
    ControlDSP* clone() override { return new ControlDSP(); }
    void        compute(int count, FAUSTFLOAT**, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; i++) {
            outputs[0][i] = fA + 100 * fB;
            outputs[1][i] = -outputs[0][i];
        }
    }
};

// Copies its two inputs to its two outputs
struct PassDSP : public TestDSP {
    int      getNumInputs() override { return 2; }
    int      getNumOutputs() override { return 2; }
    PassDSP* clone() override { return new PassDSP(); }
    void     compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int chan = 0; chan < 2; chan++) {
            for (int i = 0; i < count; i++) {
                outputs[chan][i] = inputs[chan][i];
            }
        }
    }
};

struct TimedItem : public uiTimedItem {
    TimedItem(GUI* ui, FAUSTFLOAT* zone) : uiTimedItem(ui, zone) {}
    void reflectZone() override {}
};

// Computes 'count' frames of 'base' with FaustHostAdapter in a JUCE buffer of HOST samples and
// 'outputs' channels, gives its first channel
template <typename HOST>
static void computeHost(FaustHostAdapter& host, dsp* base, int count, int outputs,
                        std::vector<double>& out)
{
    juce::AudioBuffer<HOST> buffer(outputs, count);
    host.compute(base, buffer, 0, count, 0, outputs);
    out.assign(buffer.getReadPointer(0, 0), buffer.getReadPointer(0, 0) + count);
}

/*
    Computes blocks with controls timestamped in frames: 'top' is what the UI is built from,
   'control' the DSP under its timed_dsp, 'compute' computes a block. The controls of a block are
   dated around the multiples of 'lengths' and at random, before, in and after the block; each one
   must change the output from its frame on, those after the block from the next block on.
*/
static void runControls(const std::string& name, dsp* top, ControlDSP* control,
                        std::function<void(int, std::vector<double>&)> compute,
                        const std::vector<int>& blocks, const std::vector<int>& lengths)
{
    GUI        ui;
    TimedItem* items[2] = {new TimedItem(&ui, &control->fA), new TimedItem(&ui, &control->fB)};
    top->buildUserInterface(&ui);
    top->init(kSampleRate);

    double      state[2] = {0, 0};
    int         value    = 0;
    long        samples = 0, wrong = 0;
    std::string first;
    for (int round = 0; round < 3; round++) {
        for (int count : blocks) {
            std::vector<double> candidates = {-2,         -0.5,       0,           0.5,
                                              1,          count - 1., count - 0.5, double(count),
                                              count + 1., count + 4.};
            for (int length : lengths) {
                for (int end = length; end <= count; end += length) {
                    for (double delta : {-1., -0.5, 0., 0.5, 1.}) {
                        candidates.push_back(end + delta);
                    }
                }
            }
            for (int i = 0; i < 4; i++) {
                candidates.push_back(rnd() % count);
            }
            // Controls of each zone, in the order of their dates
            std::vector<std::pair<double, FAUSTFLOAT>> controls[2];
            for (int zone = 0; zone < 2; zone++) {
                int                 number = rnd() % 7;
                std::vector<double> dates;
                for (int i = 0; i < number; i++) {
                    dates.push_back(candidates[rnd() % candidates.size()]);
                }
                std::sort(dates.begin(), dates.end());
                for (double date : dates) {
                    FAUSTFLOAT v = FAUSTFLOAT(1 + (value++ % 98));
                    controls[zone].push_back(std::make_pair(date, v));
                    items[zone]->modifyZone(date, v);
                }
            }

            std::vector<double> out;
            compute(count, out);

            size_t next[2] = {0, 0};
            for (int frame = 0; frame < count; frame++) {
                for (int zone = 0; zone < 2; zone++) {
                    while (next[zone] < controls[zone].size() &&
                           controls[zone][next[zone]].first < frame + 1) {
                        state[zone] = controls[zone][next[zone]++].second;
                    }
                }
                double expected = state[0] + 100 * state[1];
                samples++;
                if (out[frame] != expected) {
                    if (wrong++ == 0) {
                        char line[256];
                        snprintf(line, sizeof(line),
                                 "round %d, block of %d frames, frame %d: %g instead of %g", round,
                                 count, frame, out[frame], expected);
                        first = line;
                    }
                }
            }
            for (int zone = 0; zone < 2; zone++) {
                if (!controls[zone].empty()) {
                    state[zone] = controls[zone].back().second;
                }
            }
        }
    }
    gCases++;
    if (wrong > 0) {
        gFailures++;
        printf("FAIL %s: %ld wrong samples out of %ld, first at %s\n", name.c_str(), wrong, samples,
               first.c_str());
    } else {
        printf("%s: %ld samples\n", name.c_str(), samples);
    }
}

int main()
{
    // No empty block: FaustHostAdapter does not call the DSP for one
    const std::vector<int> long_blocks  = {1, 4095, 4096, 4097, 8192, 8193, 12289, 100, 20000};
    const std::vector<int> short_blocks = {1, 4095, 4096, 37, 2048, 100, 4096};

    // Without an adapter: the host has the sample type and the channels of the DSP
    {
        ControlDSP* control = new ControlDSP();
        dsp*        base    = new timed_dsp(control);
        {
            FaustHostAdapter host;
            runControls("FaustHostAdapter > timed_dsp", base, control,
                        [&host, base](int count, std::vector<double>& out) {
                            computeHost<FAUSTFLOAT>(host, base, count, 2, out);
                        },
                        long_blocks, {4096});
        }
        delete base;
    }
    // The shape of -effect: the dsp_sequencer, below timed_dsp, computes in slices without dates
    {
        ControlDSP* control = new ControlDSP();
        dsp*        base    = new timed_dsp(new dsp_sequencer(control, new PassDSP(), 1000));
        {
            FaustHostAdapter host;
            runControls("FaustHostAdapter > timed_dsp > dsp_sequencer of 1000 frames", base,
                        control,
                        [&host, base](int count, std::vector<double>& out) {
                            computeHost<FAUSTFLOAT>(host, base, count, 2, out);
                        },
                        long_blocks, {4096, 1000});
        }
        delete base;
    }
    // Under an adapter, blocks of at most 4096 frames
    {
        ControlDSP* control = new ControlDSP();
        dsp*        base    = new timed_dsp(control);
        {
            FaustHostAdapter host;
            runControls(
                "FaustHostAdapter > dsp_sample_adapter > timed_dsp, blocks of at most 4096 frames",
                base, control,
                [&host, base](int count, std::vector<double>& out) {
                    computeHost<OTHER>(host, base, count, 2, out);
                },
                short_blocks, {});
        }
        delete base;
    }
    {
        ControlDSP* control = new ControlDSP();
        dsp*        base    = new timed_dsp(control);
        {
            FaustHostAdapter host;
            runControls("FaustHostAdapter > dsp_adapter > timed_dsp, blocks of at most 4096 frames",
                        base, control,
                        [&host, base](int count, std::vector<double>& out) {
                            computeHost<FAUSTFLOAT>(host, base, count, 1, out);
                        },
                        short_blocks, {});
        }
        delete base;
    }

    printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
