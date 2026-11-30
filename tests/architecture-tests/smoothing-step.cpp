#include <cstdio>
#include "faust/dsp/dsp-tools.h"
#include "faust/dsp/proxy-dsp.h"
#include "faust/gui/MapUI.h"

struct Gain : default_dsp {
    FAUSTFLOAT fGain = 0;
    int        fRate = 8;
    void       buildUserInterface(UI* ui) override
    {
        ui->addHorizontalSlider("gain", &fGain, 0, 0, 1, 0.125);
    }
    int  getSampleRate() override { return fRate; }
    void init(int rate) override
    {
        fRate = rate;
        instanceResetUserInterface();
    }
    void  instanceConstants(int rate) override { fRate = rate; }
    void  instanceResetUserInterface() override { fGain = 0; }
    Gain* clone() override { return new Gain; }
    void  compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = inputs[0][i] * fGain;
        }
    }
};

static int run(const int* chunks, int n, FAUSTFLOAT* output)
{
    smoothing_dsp_linear smoothed(new Gain, 1.0, 4);
    smoothed.init(8);
    MapUI ui;
    smoothed.buildUserInterface(&ui);
    ui.setParamValue("gain", 1);
    FAUSTFLOAT input[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    int        offset   = 0;
    for (int k = 0; k < n; ++k) {
        FAUSTFLOAT* in[]  = {input + offset};
        FAUSTFLOAT* out[] = {output + offset};
        smoothed.compute(chunks[k], in, out);
        offset += chunks[k];
    }
    return offset;
}

int main()
{
    const int  whole[] = {8};
    const int  split[] = {2, 2, 1, 3};
    FAUSTFLOAT a[8] = {}, b[8] = {};
    if (run(whole, 1, a) != 8 || run(split, 4, b) != 8) {
        return 2;
    }
    int errors = 0;
    for (int i = 0; i < 8; ++i) {
        FAUSTFLOAT expected = i < 4 ? FAUSTFLOAT(0.5) : FAUSTFLOAT(1);
        std::printf("sample %d expected %a whole %a split %a\n", i, double(expected), double(a[i]),
                    double(b[i]));
        if (a[i] != expected || b[i] != expected) {
            ++errors;
        }
    }
    std::printf("8 samples, %d mismatches\n", errors);
    return errors ? 1 : 0;
}
