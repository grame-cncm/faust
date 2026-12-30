/************************** BEGIN sr-adapter-timestamp.cpp *******************
 FAUST Architecture File
 Copyright (C) 2026 kalashmishra21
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
#include <memory>
#include <string>
#include <vector>

#include "faust/dsp/dsp-adapter.h"

class dated_probe : public dsp {
   public:
    int sample_rate = 0;
    int undated_calls = 0;
    std::vector<double> dates;
    std::vector<int> counts;

    int getNumInputs() override { return 0; }
    int getNumOutputs() override { return 1; }
    void buildUserInterface(UI*) override {}
    int getSampleRate() override { return sample_rate; }
    void init(int rate) override { sample_rate = rate; }
    void instanceInit(int rate) override { sample_rate = rate; }
    void instanceConstants(int) override {}
    void instanceResetUserInterface() override {}
    void instanceClear() override {}
    dated_probe* clone() override { return new dated_probe; }
    void metadata(Meta*) override {}
    void compute(int count, FAUSTFLOAT**, FAUSTFLOAT** outputs) override
    {
        ++undated_calls;
        for (int i = 0; i < count; ++i) outputs[0][i] = FAUSTFLOAT(-7);
    }
    void compute(double date, int count, FAUSTFLOAT**, FAUSTFLOAT** outputs) override
    {
        dates.push_back(date);
        counts.push_back(count);
        for (int i = 0; i < count; ++i) outputs[0][i] = FAUSTFLOAT(7);
    }
};

static bool check(bool down, int frames, double date, int sample_rate = 48000)
{
    dated_probe* probe = new dated_probe;
    std::string error;
    std::unique_ptr<dsp> adapter(createSRAdapter<FAUSTFLOAT>(probe, error, down ? 2 : 0,
                                                               down ? 0 : 2, 0));
    if (!adapter) {
        std::fprintf(stderr, "createSRAdapter: %s\n", error.c_str());
        return false;
    }
    adapter->init(sample_rate);
    const int slice = down ? 4096 : 2048;
    std::vector<double> expected_dates;
    std::vector<int> expected_counts;
    for (int offset = 0; offset < frames; offset += slice) {
        expected_dates.push_back(date == -1 ? -1 : date + offset * 1000000. / sample_rate);
        expected_counts.push_back((down ? 1 : 2) * (std::min)(slice, frames - offset) /
                                  (down ? 2 : 1));
    }
    std::vector<FAUSTFLOAT> output(frames, FAUSTFLOAT(-99));
    FAUSTFLOAT* outputs[] = {output.data()};
    adapter->compute(date, frames, nullptr, outputs);
    bool ok = probe->undated_calls == 0 && probe->dates == expected_dates &&
              probe->counts == expected_counts;
    for (int i = 0; i < frames; ++i) {
        const FAUSTFLOAT expected = (down && i % 2) ? FAUSTFLOAT(0) : FAUSTFLOAT(7);
        if (output[i] != expected) {
            std::fprintf(stderr, "%s %d frames date %.1f: output[%d]=%g, expected %g\n",
                         down ? "down" : "up", frames, date, i, double(output[i]), double(expected));
            ok = false;
            break;
        }
    }
    if (!ok) {
        std::fprintf(stderr, "%s %d frames date %.1f: undated=%d, dated=%zu, expected=%zu\n",
                     down ? "down" : "up", frames, date, probe->undated_calls,
                     probe->dates.size(), expected_dates.size());
        for (size_t i = 0; i < probe->dates.size(); ++i)
            std::fprintf(stderr, "  child call: %.17g usec, %d frames\n", probe->dates[i], probe->counts[i]);
    }
    return ok;
}

static bool checkUndated(bool down)
{
    dated_probe* probe = new dated_probe;
    std::string error;
    std::unique_ptr<dsp> adapter(createSRAdapter<FAUSTFLOAT>(probe, error, down ? 2 : 0,
                                                               down ? 0 : 2, 0));
    if (!adapter) return false;
    adapter->init(48000);
    FAUSTFLOAT output[8] = {};
    FAUSTFLOAT* outputs[] = {output};
    adapter->compute(8, nullptr, outputs);
    bool ok = probe->undated_calls == 1 && probe->dates.empty();
    for (int i = 0; i < 8; ++i) {
        const FAUSTFLOAT expected = (down && i % 2) ? FAUSTFLOAT(0) : FAUSTFLOAT(-7);
        ok = output[i] == expected && ok;
    }
    if (!ok) std::fprintf(stderr, "%s undated block changed\n", down ? "down" : "up");
    return ok;
}

int main()
{
    bool ok = true;
    for (bool down : {true, false}) {
        ok = check(down, 8, 1000.) && ok;
        ok = check(down, 4104, 1000.) && ok;
        ok = check(down, 8, -1.) && ok;
        ok = check(down, 4104, 1000., 44101) && ok;
        ok = checkUndated(down) && ok;
    }
    if (ok) std::puts("sample-rate adapter dates and audio: 10 blocks passed");
    return ok ? 0 : 1;
}
