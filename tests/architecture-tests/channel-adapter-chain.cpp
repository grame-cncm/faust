/*
    createChannelAdapter (dsp-adapter.h), which the multichannel version of max-msp64.cpp uses:
    hosts of float and double samples, with fewer, as many and more channels than the DSP,
    buffers of 1, 64 and 4096 frames, blocks of 1 to 10000 frames, with and without a date,
    and the DSP deleted with the adapter or kept.

    The DSP computes FAUSTFLOAT samples. It has 2 inputs and 3 outputs: its first output is
    2 * in0 + in1 + 1, the others in1 and in0. Inputs it gets beyond those of the host must be
    zero. Outputs of the host beyond those of the DSP keep their content, or are zero when the
    samples are converted. Run it under AddressSanitizer too: a channel adapter below the
    sample adapter gives the DSP buffers of the host sample type, written and read past them.
*/

#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

#include "faust/dsp/dsp-adapter.h"

// The other sample type
typedef std::conditional<std::is_same<FAUSTFLOAT, float>::value, double, float>::type OTHER;

static int gCases = 0;
static int gFailures = 0;
static int gLive = 0;   // ChainDSP objects not deleted

struct ChainDSP : public dsp {
    int fRate = 0;
    ChainDSP() { gLive++; }
    ~ChainDSP() { gLive--; }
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

// The content of output channel 'chan' of the host before the block
static double before(int chan)
{
    return 1000. + chan;
}

/*
    Computes a block of 'count' frames with the adapter of a host of HOST samples, 'hw_inputs'
    inputs and 'hw_outputs' outputs, and checks every output of the host.
*/
template <typename HOST>
static void check(::dsp* adapter, int hw_inputs, int hw_outputs, int buffer_size, int count, bool dated, const char* owner)
{
    std::vector<std::vector<HOST>> ins(hw_inputs, std::vector<HOST>(count));
    std::vector<std::vector<HOST>> outs(hw_outputs, std::vector<HOST>(count));
    std::vector<HOST*> in_ptrs, out_ptrs;
    for (int chan = 0; chan < hw_inputs; chan++) {
        for (int frame = 0; frame < count; frame++) ins[chan][frame] = HOST(input(chan, frame));
        in_ptrs.push_back(ins[chan].data());
    }
    for (int chan = 0; chan < hw_outputs; chan++) {
        for (int frame = 0; frame < count; frame++) outs[chan][frame] = HOST(before(chan));
        out_ptrs.push_back(outs[chan].data());
    }
    FAUSTFLOAT** inputs = reinterpret_cast<FAUSTFLOAT**>(in_ptrs.data());
    FAUSTFLOAT** outputs = reinterpret_cast<FAUSTFLOAT**>(out_ptrs.data());
    if (dated) {
        adapter->compute(-1., count, inputs, outputs);
    } else {
        adapter->compute(count, inputs, outputs);
    }

    const bool converted = !std::is_same<HOST, FAUSTFLOAT>::value;
    long wrong = 0;
    std::string first;
    for (int chan = 0; chan < hw_outputs; chan++) {
        for (int frame = 0; frame < count; frame++) {
            // The DSP inputs the host does not have are zero
            double in0 = (hw_inputs > 0) ? input(0, frame) : 0.;
            double in1 = (hw_inputs > 1) ? input(1, frame) : 0.;
            double expected;
            if (chan >= 3) {
                expected = converted ? 0. : before(chan);    // an output the DSP does not have
            } else {
                expected = (chan == 0) ? 2 * in0 + in1 + 1 : (chan == 1) ? in1 : in0;
            }
            double value = outs[chan][frame];
            if (value != expected && wrong++ == 0) {
                char line[128];
                snprintf(line, sizeof(line), "output %d, frame %d: %g instead of %g", chan, frame, value, expected);
                first = line;
            }
        }
    }
    gCases++;
    if (wrong > 0) {
        gFailures++;
        printf("FAIL host %s, %d inputs, %d outputs, buffers of %d frames, block of %d frames%s, %s: %ld wrong samples, first at %s\n",
               std::is_same<HOST, float>::value ? "float" : "double", hw_inputs, hw_outputs, buffer_size, count,
               dated ? " with a date" : "", owner, wrong, first.c_str());
    }
}

// Every block size with the adapter of a host of HOST samples, the DSP kept or deleted with it
template <typename HOST>
static void checkHost(ChainDSP* chain, int hw_inputs, int hw_outputs, int buffer_size)
{
    const int blocks[] = {1, 63, 64, 65, 4096, 4097, 10000, 1};

    // The DSP is kept, as by max-msp64.cpp
    ::dsp* adapter = createChannelAdapter<HOST>(chain, hw_inputs, hw_outputs, buffer_size, false);
    int block = 0;
    for (int count : blocks) {
        check<HOST>(adapter, hw_inputs, hw_outputs, buffer_size, count, (block++ % 2) == 1, "DSP kept");
    }
    delete adapter;
    gCases++;
    if (gLive != 1) {
        gFailures++;
        printf("FAIL host %s, %d inputs, %d outputs: %d DSP alive instead of 1 after deleting an adapter that keeps it\n",
               std::is_same<HOST, float>::value ? "float" : "double", hw_inputs, hw_outputs, gLive);
    }

    // The DSP is deleted with the adapter
    adapter = createChannelAdapter<HOST>(chain->clone(), hw_inputs, hw_outputs, buffer_size);
    adapter->init(48000);
    for (int count : blocks) {
        check<HOST>(adapter, hw_inputs, hw_outputs, buffer_size, count, (block++ % 2) == 1, "DSP deleted with the adapter");
    }
    delete adapter;
    gCases++;
    if (gLive != 1) {
        gFailures++;
        printf("FAIL host %s, %d inputs, %d outputs: %d DSP alive instead of 1 after deleting an adapter that owns a copy\n",
               std::is_same<HOST, float>::value ? "float" : "double", hw_inputs, hw_outputs, gLive);
    }
}

int main()
{
    ChainDSP* chain = new ChainDSP();
    chain->init(48000);
    const int buffer_sizes[] = {1, 64, 4096};
    // host inputs, host outputs
    const int configurations[][2] = {{0, 3}, {1, 3}, {2, 3}, {3, 3}, {1, 1}, {2, 0}, {4, 5}};
    for (int buffer_size : buffer_sizes) {
        for (const auto& configuration : configurations) {
            checkHost<FAUSTFLOAT>(chain, configuration[0], configuration[1], buffer_size);
            checkHost<OTHER>(chain, configuration[0], configuration[1], buffer_size);
        }
    }
    delete chain;
    printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
