// The instrument of check-vst-voices, in place of the class the compiler
// writes into vst.cpp: two outputs, a level that jumps to 'gain' while
// 'gate' is on and falls linearly to exactly 0 in kReleaseFrames frames
// after it. The voice is silent only once its release is over, and its
// output does not depend on how a block is cut.

#include <algorithm>

class mydsp : public dsp {

  public:
    static constexpr int kReleaseFrames = 8000;

    FAUSTFLOAT fFreq  = FAUSTFLOAT(440);
    FAUSTFLOAT fGain  = FAUSTFLOAT(0.5);
    FAUSTFLOAT fGate  = FAUSTFLOAT(0);
    float      fLevel = 0.f;
    int        fSampleRate = 0;

    static void classInit(int) {}

    int getNumInputs() override { return 0; }
    int getNumOutputs() override { return 2; }

    void buildUserInterface(UI* ui) override
    {
        ui->openVerticalBox("voice");
        ui->addNumEntry("freq", &fFreq, FAUSTFLOAT(440), FAUSTFLOAT(20), FAUSTFLOAT(20000), FAUSTFLOAT(1));
        ui->addNumEntry("gain", &fGain, FAUSTFLOAT(0.5), FAUSTFLOAT(0), FAUSTFLOAT(1), FAUSTFLOAT(0.01));
        ui->addButton("gate", &fGate);
        ui->closeBox();
    }

    int getSampleRate() override { return fSampleRate; }
    void init(int sample_rate) override { instanceInit(sample_rate); }
    void instanceInit(int sample_rate) override
    {
        instanceConstants(sample_rate);
        instanceResetUserInterface();
        instanceClear();
    }
    void instanceConstants(int sample_rate) override { fSampleRate = sample_rate; }
    void instanceResetUserInterface() override
    {
        fFreq = FAUSTFLOAT(440);
        fGain = FAUSTFLOAT(0.5);
        fGate = FAUSTFLOAT(0);
    }
    void instanceClear() override { fLevel = 0.f; }
    mydsp* clone() override { return new mydsp(*this); }
    void metadata(Meta* m) override { m->declare("name", "vst-voices"); }

    void compute(int count, FAUSTFLOAT** /*inputs*/, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; i++) {
            fLevel = (fGate > 0) ? float(fGain) : (std::max)(fLevel - 1.f / kReleaseFrames, 0.f);
            outputs[0][i] = FAUSTFLOAT(fLevel);
            outputs[1][i] = FAUSTFLOAT(0.5f * fLevel);
        }
    }
    void compute(double /*date_usec*/, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        compute(count, inputs, outputs);
    }
};
