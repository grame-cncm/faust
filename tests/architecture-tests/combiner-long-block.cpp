// The combiners must compute blocks longer than their intermediate buffers.
#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/dsp-tools.h"

// Adds a running frame counter to its input, on each of its outputs
struct Counter : default_dsp {
    int fOutputs;
    int fFrame = 0;

    explicit Counter(int outputs = 1) : fOutputs(outputs) {}

    int getNumOutputs() override { return fOutputs; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i, ++fFrame) {
            for (int chan = 0; chan < fOutputs; ++chan) {
                outputs[chan][i] = inputs[0][i] + FAUSTFLOAT(fFrame);
            }
        }
    }

    Counter* clone() override { return new Counter(fOutputs); }
};

struct Sum : default_dsp {
    int getNumInputs() override { return 2; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = inputs[0][i] + inputs[1][i];
        }
    }

    Sum* clone() override { return new Sum; }
};

struct Identity : default_dsp {
    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = inputs[0][i];
        }
    }

    Identity* clone() override { return new Identity; }
};

int main()
{
    const int               count = 10000;
    std::vector<FAUSTFLOAT> input(count, 1);
    std::vector<FAUSTFLOAT> output(count);
    FAUSTFLOAT*             inputs[]  = {input.data()};
    FAUSTFLOAT*             outputs[] = {output.data()};
    std::string             error;
    int                     cases    = 0;
    int                     failures = 0;

    auto check = [&](const char* name, dsp* combined, FAUSTFLOAT scale, bool dated) {
        std::unique_ptr<dsp> owner(combined);
        // A sentinel, so that a frame the combiner does not write is not taken from the previous case
        std::fill(output.begin(), output.end(), FAUSTFLOAT(-1));
        combined->init(48000);
        if (dated) {
            combined->compute(1000., count, inputs, outputs);
        } else {
            combined->compute(count, inputs, outputs);
        }
        for (int i = 0; i < count; ++i) {
            const FAUSTFLOAT expected = scale * FAUSTFLOAT(i + 1);
            ++cases;
            if (output[i] != expected) {
                ++failures;
                std::cout << name << " sample " << i << ": expected " << expected << ", actual "
                          << output[i] << '\n';
                return;
            }
        }
    };

    check("sequencer", createDSPSequencer(new Counter, new Identity, error), 1, false);
    check("dated sequencer", createDSPSequencer(new Counter, new Identity, error), 1, true);
    check("splitter", createDSPSplitter(new Counter, new Sum, error), 2, false);
    check("merger", createDSPMerger(new Counter(2), new Identity, error), 2, false);
    check("crossfader", createDSPCrossfader(new Counter, new Counter, error), 1, false);

    std::cout << cases << " samples, " << failures << " failures\n";
    return failures ? 1 : 0;
}
