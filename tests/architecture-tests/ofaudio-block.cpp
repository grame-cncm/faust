// check-ofaudio: the openFrameworks driver of ofaudio-dsp.h, with the headers
// of of-stub in place of openFrameworks. The stream gives blocks of any
// length; ofaudio deinterleaves them into buffers of 4096 frames. Every
// sample must go through the DSP and back, in blocks of 1 to 10000 frames,
// and the DSP must never receive more than 4096 frames at once.

#include <cstdio>
#include <string>
#include <vector>

#include "faust/audio/ofaudio-dsp.h"
#include "faust/dsp/dsp-tools.h"

namespace {

// Each output: an input (none without inputs) plus a running frame counter
struct Counter : default_dsp {
    int fInputs;
    int fOutputs;
    int fFrame   = 0;
    int fLongest = 0;

    Counter(int inputs, int outputs) : fInputs(inputs), fOutputs(outputs) {}

    int getNumInputs() override { return fInputs; }
    int getNumOutputs() override { return fOutputs; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        fLongest = (count > fLongest) ? count : fLongest;
        for (int i = 0; i < count; i++, fFrame++) {
            for (int chan = 0; chan < fOutputs; chan++) {
                float in = (fInputs > 0) ? inputs[chan % fInputs][i] : 0.f;
                outputs[chan][i] = in + float((chan + 1) * fFrame);
            }
        }
    }
};

float input(int chan, int frame)
{
    return float((frame * 7 + chan * 13) % 1000);
}

int gCases = 0, gFailures = 0;

void check(int inputs, int outputs)
{
    std::string name = std::to_string(inputs) + " inputs, " + std::to_string(outputs) + " outputs";
    int         failures = gFailures;
    Counter     dsp(inputs, outputs);
    ofaudio     audio(48000, 512);
    audio.init("ofaudio", &dsp);

    int frame = 0;
    for (int frames : {1, 4095, 4096, 4097, 8193, 10000, 64}) {
        ++gCases;
        ofSoundBuffer in(frames, inputs), out(frames, outputs);
        for (int i = 0; i < frames; i++) {
            for (int chan = 0; chan < inputs; chan++) in[chan + i * inputs] = input(chan, frame + i);
        }
        for (int i = 0; i < frames * outputs; i++) out[i] = -1.f;
        if (inputs > 0) audio.audioIn(in);
        audio.audioOut(out);

        int wrong = 0;
        for (int i = 0; i < frames; i++) {
            for (int chan = 0; chan < outputs; chan++) {
                float in_value = (inputs > 0) ? input(chan % inputs, frame + i) : 0.f;
                float expected = in_value + float((chan + 1) * (frame + i));
                if (out[chan + i * outputs] != expected && wrong++ == 0) {
                    std::printf("FAIL %s, block of %d frames: frame %d, channel %d: %g instead of %g\n", name.c_str(),
                                frames, i, chan, double(out[chan + i * outputs]), double(expected));
                }
            }
        }
        gFailures += wrong > 0;
        frame += frames;
    }
    ++gCases;
    if (dsp.fLongest > 4096) {
        ++gFailures;
        std::printf("FAIL %s: the DSP received %d frames at once\n", name.c_str(), dsp.fLongest);
    }
    std::printf("%s ofaudio, %s\n", gFailures > failures ? "FAIL" : "ok  ", name.c_str());
}

}  // namespace

int main()
{
    check(2, 2);
    check(1, 3);
    check(0, 2);
    std::printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
