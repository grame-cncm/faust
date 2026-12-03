/************************** BEGIN sequencer-timestamp.cpp *******************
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

#include "faust/dsp/dsp-combiner.h"

class dated_dsp : public dsp {
   private:
    int fGain;

   public:
    int    fDatedCalls   = 0;
    int    fUndatedCalls = 0;
    double fLastDate     = 0;

    explicit dated_dsp(int gain) : fGain(gain) {}

    int        getNumInputs() override { return 1; }
    int        getNumOutputs() override { return 1; }
    void       buildUserInterface(UI*) override {}
    int        getSampleRate() override { return 48000; }
    void       init(int) override {}
    void       instanceInit(int) override {}
    void       instanceConstants(int) override {}
    void       instanceResetUserInterface() override {}
    void       instanceClear() override {}
    dated_dsp* clone() override { return new dated_dsp(fGain); }
    void       metadata(Meta*) override {}

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        ++fUndatedCalls;
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = fGain * inputs[0][i];
        }
    }

    void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        ++fDatedCalls;
        fLastDate = date_usec;
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = fGain * inputs[0][i] + FAUSTFLOAT(date_usec / 1000);
        }
    }
};

int main()
{
    dated_dsp*    first  = new dated_dsp(1);
    dated_dsp*    second = new dated_dsp(2);
    dsp_sequencer sequence(first, second, 4);
    sequence.init(48000);

    FAUSTFLOAT  input[2]  = {1, 2};
    FAUSTFLOAT  output[2] = {};
    FAUSTFLOAT* inputs[]  = {input};
    FAUSTFLOAT* outputs[] = {output};

    sequence.compute(1000.0, 2, inputs, outputs);
    if (output[0] != FAUSTFLOAT(5) || output[1] != FAUSTFLOAT(7) || first->fDatedCalls != 1 ||
        second->fDatedCalls != 1 || first->fLastDate != 1000.0 || second->fLastDate != 1000.0) {
        std::fprintf(stderr, "dated block 1: got %a %a, expected 0x1.4p+2 0x1.cp+2\n",
                     double(output[0]), double(output[1]));
        return 1;
    }

    sequence.compute(2000.0, 2, inputs, outputs);
    if (output[0] != FAUSTFLOAT(8) || output[1] != FAUSTFLOAT(10) || first->fDatedCalls != 2 ||
        second->fDatedCalls != 2 || first->fLastDate != 2000.0 || second->fLastDate != 2000.0 ||
        first->fUndatedCalls != 0 || second->fUndatedCalls != 0) {
        std::fprintf(stderr, "dated block 2: got %a %a, expected 0x1p+3 0x1.4p+3\n",
                     double(output[0]), double(output[1]));
        return 1;
    }

    sequence.compute(2, inputs, outputs);
    if (output[0] != FAUSTFLOAT(2) || output[1] != FAUSTFLOAT(4) || first->fUndatedCalls != 1 ||
        second->fUndatedCalls != 1) {
        std::fprintf(stderr, "undated block: got %a %a, expected 0x1p+1 0x1p+2\n",
                     double(output[0]), double(output[1]));
        return 1;
    }

    std::puts("sequencer timestamp forwarding: 6 samples and both child call paths passed");
    return 0;
}
