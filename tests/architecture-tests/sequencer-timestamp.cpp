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
#include <vector>

#include "faust/dsp/dsp-combiner.h"

class dated_dsp : public dsp {
   private:
    int fGain;
    int fSampleRate;

   public:
    int                 fDatedCalls   = 0;
    int                 fUndatedCalls = 0;
    double              fLastDate     = 0;
    std::vector<double> fDates;   // date of each dated call
    std::vector<int>    fCounts;  // length of each dated call

    explicit dated_dsp(int gain, int sample_rate = 48000) : fGain(gain), fSampleRate(sample_rate) {}

    int        getNumInputs() override { return 1; }
    int        getNumOutputs() override { return 1; }
    void       buildUserInterface(UI*) override {}
    int        getSampleRate() override { return fSampleRate; }
    void       init(int) override {}
    void       instanceInit(int) override {}
    void       instanceConstants(int) override {}
    void       instanceResetUserInterface() override {}
    void       instanceClear() override {}
    dated_dsp* clone() override { return new dated_dsp(fGain, fSampleRate); }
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
        fDates.push_back(date_usec);
        fCounts.push_back(count);
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = fGain * inputs[0][i] + FAUSTFLOAT(date_usec / 1000);
        }
    }
};

// A block longer than the buffers of the sequencer is computed in slices: each child receives
// every slice, dated with its first frame, and the outputs of each slice land at its frames.
static bool checkSlices(const char* name, double date, int sample_rate, int buffer_size, int count,
                        const std::vector<double>& dates, const std::vector<int>& counts)
{
    dated_dsp*    first  = new dated_dsp(1, sample_rate);
    dated_dsp*    second = new dated_dsp(2, sample_rate);
    dsp_sequencer sequence(first, second, buffer_size);
    sequence.init(48000);

    std::vector<FAUSTFLOAT> input(count), output(count, FAUSTFLOAT(-1));
    for (int i = 0; i < count; ++i) {
        input[i] = FAUSTFLOAT(i);
    }
    FAUSTFLOAT* inputs[]  = {input.data()};
    FAUSTFLOAT* outputs[] = {output.data()};
    sequence.compute(date, count, inputs, outputs);

    bool ok = first->fDates == dates && second->fDates == dates && first->fCounts == counts &&
              second->fCounts == counts && first->fUndatedCalls == 0 && second->fUndatedCalls == 0;
    for (size_t slice = 0, frame = 0; ok && slice < dates.size(); frame += counts[slice++]) {
        for (int i = 0; i < counts[slice]; ++i) {
            // The two children's computation, with the date of the slice
            FAUSTFLOAT shift    = FAUSTFLOAT(dates[slice] / 1000);
            FAUSTFLOAT middle   = 1 * input[frame + i] + shift;
            FAUSTFLOAT expected = 2 * middle + shift;
            if (output[frame + i] != expected) {
                std::fprintf(stderr, "%s: frame %d, got %a, expected %a\n", name, int(frame) + i,
                             double(output[frame + i]), double(expected));
                return false;
            }
        }
    }
    if (!ok) {
        std::fprintf(stderr, "%s: %d dated calls of the first DSP:", name, int(first->fDates.size()));
        for (size_t i = 0; i < first->fDates.size(); ++i) {
            std::fprintf(stderr, " [%d frames at %.17g]", first->fCounts[i], first->fDates[i]);
        }
        std::fprintf(stderr, "\n");
    }
    return ok;
}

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

    // 10 frames through buffers of 4: slices of 4, 4 and 2 frames
    const double slice1 = 1000. + 4 * 1000000. / 48000;
    const double slice2 = 1000. + 8 * 1000000. / 48000;
    if (!checkSlices("dated slices", 1000., 48000, 4, 10, {1000., slice1, slice2}, {4, 4, 2})) {
        return 1;
    }
    // -1 (control timestamps in frames) is given to every slice unchanged
    if (!checkSlices("slices dated -1", -1., 48000, 4, 10, {-1., -1., -1.}, {4, 4, 2})) {
        return 1;
    }
    // A block that fits in the buffers keeps the caller's date, even if the DSP reports a
    // sample rate of 0
    if (!checkSlices("short block, sample rate 0", 1000., 0, 4, 3, {1000.}, {3})) {
        return 1;
    }
    // A buffer size of 0 is taken as 1 frame: slicing still moves forward
    const double frame1 = 1000. + 1000000. / 48000;
    const double frame2 = 1000. + 2 * 1000000. / 48000;
    if (!checkSlices("buffer size 0", 1000., 48000, 0, 3, {1000., frame1, frame2}, {1, 1, 1})) {
        return 1;
    }

    std::puts("sequencer timestamp forwarding: 6 samples and both child call paths passed");
    std::puts("sequencer slices: dates, lengths and samples of 4 sliced blocks passed");
    return 0;
}
