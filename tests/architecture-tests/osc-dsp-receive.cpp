// oscdsp (OSC audio input/output) must be instantiable, and compute the frames of a message
// longer than its buffers in slices, each sent as its own output messages.
#include <iostream>
#include <vector>

#include "faust/audio/osc-dsp.h"
#include "faust/dsp/dsp-tools.h"

// The OSC output, recorded instead of sent: the frames of each output channel, and the
// length of each message
static std::vector<std::vector<float>> gSent;
static std::vector<int>                gLengths;

void oscfaust::OSCIO::send(int nframes, float* val, int chan) const
{
    if (int(gSent.size()) <= chan) {
        gSent.resize(chan + 1);
    }
    gSent[chan].insert(gSent[chan].end(), val, val + nframes);
    if (chan == 0) {
        gLengths.push_back(nframes);
    }
}

// Output c is input c (0 without inputs) plus a running frame counter plus c
struct Counter : default_dsp {
    int fInputs;
    int fOutputs;
    int fFrame = 0;

    Counter(int inputs, int outputs) : fInputs(inputs), fOutputs(outputs) {}

    int getNumInputs() override { return fInputs; }
    int getNumOutputs() override { return fOutputs; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i, ++fFrame) {
            for (int c = 0; c < fOutputs; ++c) {
                FAUSTFLOAT in = (c < fInputs) ? inputs[c][i] : FAUSTFLOAT(0);
                outputs[c][i] = in + FAUSTFLOAT(fFrame + c);
            }
        }
    }

    Counter* clone() override { return new Counter(fInputs, fOutputs); }
};

static int gCases    = 0;
static int gFailures = 0;

static void check(const char* name, bool ok)
{
    ++gCases;
    if (!ok) {
        ++gFailures;
        std::cout << name << ": failed\n";
    }
}

static void run(const char* name, int inputs, int frames)
{
    gSent.clear();
    gLengths.clear();
    Counter dsp(inputs, 2);
    oscdsp  osc("/dst", 0, nullptr);
    osc.init(name, &dsp);
    check("audio inputs", osc.getNumInputs() == inputs && osc.numInputs() == inputs);
    check("audio outputs", osc.getNumOutputs() == 2 && osc.numOutputs() == 2);
    check("buffer size", osc.getBufferSize() == kMaxBuffer);

    // 'inputs' interleaved values per frame, input c of frame i being 1000 * c + i,
    // or without inputs, the number of frames
    std::vector<float> values;
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < inputs; ++c) {
            values.push_back(float(1000 * c + i));
        }
    }
    osc.receive(inputs ? int(values.size()) : frames, values.data());

    std::vector<int> lengths;
    for (int offset = 0; offset < frames; offset += kMaxBuffer) {
        lengths.push_back((std::min)(kMaxBuffer, frames - offset));
    }
    check(name, gLengths == lengths && gSent.size() == 2);
    for (int c = 0; c < 2 && gSent.size() == 2; ++c) {
        bool ok = int(gSent[c].size()) == frames;
        for (int i = 0; ok && i < frames; ++i) {
            float in = (c < inputs) ? float(1000 * c + i) : 0.f;
            ok = gSent[c][i] == in + float(i + c);
        }
        check(name, ok);
    }
}

int main()
{
    run("2 inputs, 10000 frames", 2, 10000);
    run("2 inputs, 100 frames", 2, 100);
    run("no inputs, 10000 frames", 0, 10000);
    std::cout << gCases << " cases, " << gFailures << " failures\n";
    return gFailures ? 1 : 0;
}
