/************************** BEGIN combiner-timestamp.cpp ********************
 FAUST Architecture File
 Copyright (C) 2003-2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU Lesser General Public License for more details.

 You should have received a copy of the GNU Lesser General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.

 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************/

#include <cstdio>
#include <vector>

#include "faust/dsp/dsp-combiner.h"
#include "faust/gui/MapUI.h"

namespace {

class dated_dsp : public dsp {
    int fInputs, fOutputs, fGain, fSampleRate;

   public:
    int                 fUndatedCalls = 0;
    std::vector<double> fDates;
    std::vector<int>    fCounts;

    dated_dsp(int inputs, int outputs, int gain, int sample_rate = 48000)
        : fInputs(inputs), fOutputs(outputs), fGain(gain), fSampleRate(sample_rate) {}

    int        getNumInputs() override { return fInputs; }
    int        getNumOutputs() override { return fOutputs; }
    void       buildUserInterface(UI*) override {}
    int        getSampleRate() override { return fSampleRate; }
    void       init(int) override {}
    void       instanceInit(int) override {}
    void       instanceConstants(int) override {}
    void       instanceResetUserInterface() override {}
    void       instanceClear() override {}
    dated_dsp* clone() override { return new dated_dsp(fInputs, fOutputs, fGain, fSampleRate); }
    void       metadata(Meta*) override {}

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        ++fUndatedCalls;
        for (int c = 0; c < fOutputs; ++c)
            for (int i = 0; i < count; ++i) {
                FAUSTFLOAT sum = 0;
                for (int ic = 0; ic < fInputs; ++ic) sum += inputs[ic][i];
                outputs[c][i] = fGain * sum;
            }
    }

    void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        fDates.push_back(date_usec);
        fCounts.push_back(count);
        FAUSTFLOAT shift = FAUSTFLOAT(date_usec / 1000);
        for (int c = 0; c < fOutputs; ++c)
            for (int i = 0; i < count; ++i) {
                FAUSTFLOAT sum = 0;
                for (int ic = 0; ic < fInputs; ++ic) sum += inputs[ic][i];
                outputs[c][i] = fGain * sum + shift;
            }
    }
};

bool check(bool cond, const char* msg)
{
    if (!cond) std::fprintf(stderr, "FAIL: %s\n", msg);
    return cond;
}

bool testParallelizer()
{
    auto* a = new dated_dsp(1, 1, 1);
    auto* b = new dated_dsp(1, 1, 2);
    dsp_parallelizer p(a, b);
    p.init(48000);
    FAUSTFLOAT in0[2] = {1, 2}, in1[2] = {3, 4}, out0[2] = {}, out1[2] = {};
    FAUSTFLOAT *ins[] = {in0, in1}, *outs[] = {out0, out1};

    p.compute(1000.0, 2, ins, outs);
    if (!check(a->fDates == std::vector<double>({1000.}) && b->fDates == std::vector<double>({1000.}) &&
               a->fCounts == std::vector<int>({2}) && b->fCounts == std::vector<int>({2}) &&
               a->fUndatedCalls == 0 && b->fUndatedCalls == 0 &&
               out0[0] == FAUSTFLOAT(2) && out1[1] == FAUSTFLOAT(9), "parallelizer dated"))
        return false;
    p.compute(-1.0, 2, ins, outs);
    if (!check(a->fDates.back() == -1.0 && b->fDates.back() == -1.0, "parallelizer -1")) return false;
    p.compute(2, ins, outs);
    return check(a->fUndatedCalls == 1 && b->fUndatedCalls == 1 && out0[0] == FAUSTFLOAT(1) && out1[0] == FAUSTFLOAT(6),
                 "parallelizer undated");
}

template <typename Combiner>
bool testSliced(const char* name, int aOut, int bIn)
{
    auto* a = new dated_dsp(1, aOut, 1);
    auto* b = new dated_dsp(bIn, 1, 2);
    Combiner c(a, b, 4);
    c.init(48000);
    std::vector<FAUSTFLOAT> in(10), out(10, FAUSTFLOAT(-1));
    for (int i = 0; i < 10; ++i) in[i] = FAUSTFLOAT(i);
    FAUSTFLOAT *ins[] = {in.data()}, *outs[] = {out.data()};

    const std::vector<double> dates = {1000., 1000. + 4 * 1e6 / 48000, 1000. + 8 * 1e6 / 48000};
    const std::vector<int>    counts = {4, 4, 2};
    c.compute(1000.0, 10, ins, outs);
    if (!check(a->fDates == dates && b->fDates == dates && a->fCounts == counts && b->fCounts == counts &&
               a->fUndatedCalls == 0 && b->fUndatedCalls == 0, name))
        return false;
    for (size_t sl = 0, fr = 0; sl < dates.size(); fr += counts[sl++]) {
        FAUSTFLOAT shift = FAUSTFLOAT(dates[sl] / 1000);
        for (int i = 0; i < counts[sl]; ++i) {
            FAUSTFLOAT mid = in[fr + i] + shift;
            if (!check(out[fr + i] == FAUSTFLOAT(2) * (mid + mid) + shift, name)) return false;
        }
    }
    a->fDates.clear();
    b->fDates.clear();
    c.compute(-1.0, 10, ins, outs);
    if (!check(a->fDates == std::vector<double>({-1., -1., -1.}) && b->fDates == a->fDates, name)) return false;
    c.compute(2, ins, outs);
    return check(a->fUndatedCalls == 1 && b->fUndatedCalls == 1, name);
}

bool testRecursiver()
{
    auto* a = new dated_dsp(2, 1, 1);
    auto* b = new dated_dsp(1, 1, 1);
    dsp_recursiver r(a, b);
    r.init(48000);
    FAUSTFLOAT in[3] = {1, 2, 3}, out[3] = {}, *ins[] = {in}, *outs[] = {out};

    r.compute(1000.0, 0, ins, outs);
    if (!check(a->fDates.empty() && b->fDates.empty(), "recursiver empty")) return false;

    const std::vector<double> dates = {1000., 1000. + 1e6 / 48000, 1000. + 2e6 / 48000};
    r.compute(1000.0, 3, ins, outs);
    if (!check(a->fDates == dates && b->fDates == dates && a->fCounts == std::vector<int>({1, 1, 1}) &&
               b->fCounts == a->fCounts && a->fUndatedCalls == 0 && b->fUndatedCalls == 0, "recursiver dated"))
        return false;
    FAUSTFLOAT fb = 0;
    for (int i = 0; i < 3; ++i) {
        FAUSTFLOAT shift = FAUSTFLOAT(dates[i] / 1000);
        FAUSTFLOAT y     = fb + in[i] + shift;
        if (!check(out[i] == y, "recursiver sample")) return false;
        fb = y + shift;
    }
    a->fDates.clear();
    b->fDates.clear();
    r.compute(-1.0, 3, ins, outs);
    if (!check(a->fDates == std::vector<double>({-1., -1., -1.}) && b->fDates == a->fDates, "recursiver -1"))
        return false;
    r.compute(2, ins, outs);
    return check(a->fUndatedCalls == 2 && b->fUndatedCalls == 2, "recursiver undated");
}

bool testCrossfader()
{
    auto* a = new dated_dsp(1, 1, 1);
    auto* b = new dated_dsp(1, 1, 3);
    dsp_crossfader cf(a, b);
    cf.init(48000);
    MapUI ui;
    cf.buildUserInterface(&ui);

    const int n = 10000;
    std::vector<FAUSTFLOAT> in(n), out(n, FAUSTFLOAT(-1));
    for (int i = 0; i < n; ++i) in[i] = FAUSTFLOAT(i % 17);
    FAUSTFLOAT *ins[] = {in.data()}, *outs[] = {out.data()};

    ui.setParamValue("Crossfade", FAUSTFLOAT(1));
    cf.compute(1000.0, 3, ins, outs);
    if (!check(a->fDates == std::vector<double>({1000.}) && b->fDates.empty() && out[1] == FAUSTFLOAT(2), "cf 1.0"))
        return false;

    a->fDates.clear();
    ui.setParamValue("Crossfade", FAUSTFLOAT(0));
    cf.compute(2000.0, 3, ins, outs);
    if (!check(a->fDates.empty() && b->fDates == std::vector<double>({2000.}) && out[1] == FAUSTFLOAT(5), "cf 0.0"))
        return false;

    b->fDates.clear();
    a->fCounts.clear();
    b->fCounts.clear();
    ui.setParamValue("Crossfade", FAUSTFLOAT(0.5));
    const std::vector<double> dates = {1000., 1000. + 4096 * 1e6 / 48000, 1000. + 8192 * 1e6 / 48000};
    const std::vector<int>    counts = {4096, 4096, 1808};
    cf.compute(1000.0, n, ins, outs);
    if (!check(a->fDates == dates && b->fDates == dates && a->fCounts == counts && b->fCounts == counts &&
               a->fUndatedCalls == 0 && b->fUndatedCalls == 0, "cf 0.5 slices"))
        return false;
    for (size_t sl = 0, fr = 0; sl < dates.size(); fr += counts[sl++]) {
        FAUSTFLOAT shift = FAUSTFLOAT(dates[sl] / 1000);
        FAUSTFLOAT exp   = (in[fr] + shift) * FAUSTFLOAT(0.5) + (FAUSTFLOAT(3) * in[fr] + shift) * FAUSTFLOAT(0.5);
        if (!check(out[fr] == exp, "cf 0.5 sample")) return false;
    }
    a->fDates.clear();
    b->fDates.clear();
    cf.compute(-1.0, n, ins, outs);
    if (!check(a->fDates == std::vector<double>({-1., -1., -1.}) && b->fDates == a->fDates, "cf -1 slices"))
        return false;
    cf.compute(2, ins, outs);
    return check(a->fUndatedCalls == 1 && b->fUndatedCalls == 1, "cf undated");
}

}  // namespace

int main()
{
    int failures = !testParallelizer() + !testSliced<dsp_splitter>("splitter", 1, 2) +
                   !testSliced<dsp_merger>("merger", 2, 1) + !testRecursiver() + !testCrossfader();
    if (failures != 0) return 1;
    std::puts("combiner timestamp forwarding: parallelizer, splitter, merger, recursiver, crossfader passed");
    return 0;
}
