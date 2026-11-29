// The recursive combiner's feedback must reset with its DSP instance state.
#include <iostream>
#include <memory>

#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/dsp-tools.h"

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
    std::unique_ptr<dsp> recursive(new dsp_recursiver(new Sum, new Identity));
    FAUSTFLOAT           input[]   = {1, 1, 1};
    FAUSTFLOAT           output[3] = {};
    FAUSTFLOAT*          inputs[]  = {input};
    FAUSTFLOAT*          outputs[] = {output};
    int                  cases     = 0;
    int                  failures  = 0;

    auto check = [&](const char* phase) {
        recursive->compute(3, inputs, outputs);
        for (int i = 0; i < 3; ++i) {
            const FAUSTFLOAT expected = FAUSTFLOAT(i + 1);
            ++cases;
            if (output[i] != expected) {
                ++failures;
                std::cout << phase << " sample " << i << ": expected " << expected << ", actual "
                          << output[i] << '\n';
            }
        }
    };

    recursive->init(48000);
    check("fresh");
    recursive->instanceClear();
    check("instanceClear");
    recursive->instanceInit(48000);
    check("instanceInit");
    recursive->init(48000);
    check("init");

    std::cout << cases << " samples, " << failures << " failures\n";
    return failures ? 1 : 0;
}
