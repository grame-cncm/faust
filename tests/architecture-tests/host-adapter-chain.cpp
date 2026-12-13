/*
    The adapter chain of FaustHostAdapter (juce-dsp-adapter.h), compiled with the stand-in of
    juce-stub/JuceLibraryCode/JuceHeader.h: host buffers of float and double samples, with fewer,
    as many and more channels than the DSP, blocks of 1 to 10000 frames, and the configuration
    changing between blocks so that the adapters are rebuilt.

    The DSP has 2 inputs and 3 outputs: its first output is 2 * in0 + in1 + 1, the others
    in1 and in0. Inputs it gets beyond those of the host must be zero, and outputs of the host
    beyond those of the DSP cleared. Run it under AddressSanitizer too: an adapter that gives
    another one buffers of the wrong sample type writes and reads past them.
*/

#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

#include "faust/dsp/juce-dsp-adapter.h"

// The other sample type
typedef std::conditional<std::is_same<FAUSTFLOAT, float>::value, double, float>::type OTHER;

static int gCases = 0;
static int gFailures = 0;

struct ChainDSP : public dsp {
    int fRate = 0;
    int getNumInputs() override { return 2; }
    int getNumOutputs() override { return 3; }
    int getSampleRate() override { return fRate; }
    void init(int sample_rate) override { instanceInit(sample_rate); }
    void instanceInit(int sample_rate) override { instanceConstants(sample_rate); }
    void instanceConstants(int sample_rate) override { fRate = sample_rate; }
    void instanceResetUserInterface() override {}
    void instanceClear() override {}
    void metadata(Meta*) override {}
    void buildUserInterface(UI*) override {}
    ChainDSP* clone() override { return new ChainDSP(); }
    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; i++) {
            FAUSTFLOAT in0 = inputs[0][i];
            FAUSTFLOAT in1 = inputs[1][i];
            outputs[0][i] = 2 * in0 + in1 + 1;
            outputs[1][i] = in1;
            outputs[2][i] = in0;
        }
    }
};

// The input of channel 'chan' of the host at frame 'frame': small integers, exact in float
static double input(int chan, int frame)
{
    return double((frame * (chan + 3)) % 17) - 8.;
}

/*
    Computes a block of 'count' frames in a buffer of HOST samples and 'channels' channels, with
    'hw_inputs' and 'hw_outputs' host channels, and checks every channel of the buffer.
*/
template <typename HOST>
static void check(FaustHostAdapter& host, ChainDSP* chain, int channels, int hw_inputs, int hw_outputs, int count)
{
    juce::AudioBuffer<HOST> buffer(channels, count);
    for (int chan = 0; chan < channels; chan++) {
        for (int frame = 0; frame < count; frame++) {
            buffer.getWritePointer(chan, 0)[frame] = HOST(input(chan, frame));
        }
    }
    host.compute(chain, buffer, 0, count, hw_inputs, hw_outputs);

    long wrong = 0;
    std::string first;
    for (int chan = 0; chan < channels; chan++) {
        for (int frame = 0; frame < count; frame++) {
            // The DSP inputs the host does not have are zero
            double in0 = (hw_inputs > 0) ? input(0, frame) : 0.;
            double in1 = (hw_inputs > 1) ? input(1, frame) : 0.;
            double expected;
            if (chan >= hw_outputs) {
                expected = input(chan, frame);       // not an output: unchanged
            } else if (chan >= 3) {
                expected = 0.;                       // an output the DSP does not have: cleared
            } else {
                expected = (chan == 0) ? 2 * in0 + in1 + 1 : (chan == 1) ? in1 : in0;
            }
            double value = buffer.getReadPointer(chan, 0)[frame];
            if (value != expected && wrong++ == 0) {
                char line[128];
                snprintf(line, sizeof(line), "channel %d, frame %d: %g instead of %g", chan, frame, value, expected);
                first = line;
            }
        }
    }
    gCases++;
    if (wrong > 0) {
        gFailures++;
        printf("FAIL host %s, %d channels, %d inputs, %d outputs, block of %d frames: %ld wrong samples, first at %s\n",
               std::is_same<HOST, float>::value ? "float" : "double", channels, hw_inputs, hw_outputs, count, wrong, first.c_str());
    }
}

int main()
{
    ChainDSP* chain = new ChainDSP();
    chain->init(48000);
    {
        FaustHostAdapter host;
        const int blocks[] = {1, 2048, 2049, 4096, 4097, 10000, 1};
        // channels of the buffer, host inputs, host outputs
        const int configurations[][3] = {{1, 1, 1}, {2, 0, 2}, {3, 2, 3}, {4, 2, 4}, {2, 1, 2}};
        for (const auto& configuration : configurations) {
            for (int count : blocks) {
                // Alternate the sample type of the host: the adapters are rebuilt at each block
                check<FAUSTFLOAT>(host, chain, configuration[0], configuration[1], configuration[2], count);
                check<OTHER>(host, chain, configuration[0], configuration[1], configuration[2], count);
            }
        }
    }
    delete chain;
    printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
