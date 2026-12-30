/************************** BEGIN dsp-adapter.h *************************
 FAUST Architecture File
 Copyright (C) 2003-2022 GRAME, Centre National de Creation Musicale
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

#ifndef __dsp_adapter__
#define __dsp_adapter__

#include <string.h>
#include <cmath>
#include <algorithm>
#include <vector>
#include <type_traits>
#include <assert.h>
#include <stdio.h>

#include "faust/dsp/dsp.h"

/*
    Adapts a DSP for a different number of inputs/outputs. The inputs and outputs of the DSP
    beyond those of the host use buffers of 'buffer_size' frames: when there are any, longer
    blocks are computed in slices of at most 'buffer_size' frames.
*/
class dsp_adapter : public decorator_dsp {
    
    private:
    
        FAUSTFLOAT** fAdaptedInputs;
        FAUSTFLOAT** fAdaptedOutputs;
        int fHWInputs;
        int fHWOutputs;
        int fDSPInputs;
        int fDSPOutputs;
    
        int fBufferSize;
        bool fDelete;
    
        // The host channels, from frame 'offset' on
        void adaptBuffers(FAUSTFLOAT** inputs, FAUSTFLOAT** outputs, int offset = 0)
        {
            for (int i = 0; i < fHWInputs; i++) {
                fAdaptedInputs[i] = inputs[i] + offset;
            }
            for (int i = 0; i < fHWOutputs; i++) {
                fAdaptedOutputs[i] = outputs[i] + offset;
            }
        }
    
        // Whether the DSP has inputs or outputs in the buffers of the adapter
        bool hasBuffers() { return fDSPInputs > fHWInputs || fDSPOutputs > fHWOutputs; }

        /*
            A block longer than the buffers of the adapter, when the DSP has any, is computed in
            slices of at most fBufferSize frames: 'compute_slice' receives the position of the
            slice in the block and its length, the channels of the slice being in
            fAdaptedInputs and fAdaptedOutputs.
        */
        template <typename ComputeSlice>
        void computeSlices(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs, ComputeSlice compute_slice)
        {
            if (count <= fBufferSize || !hasBuffers()) {
                adaptBuffers(inputs, outputs);
                compute_slice(0, count);
                return;
            }
            for (int offset = 0; offset < count; offset += fBufferSize) {
                adaptBuffers(inputs, outputs, offset);
                compute_slice(offset, (std::min)(fBufferSize, count - offset));
            }
        }

    public:
    
        dsp_adapter(::dsp* dsp, int hw_inputs, int hw_outputs, int buffer_size, bool to_delete = true):decorator_dsp(dsp)
        {
            fHWInputs = hw_inputs;
            fHWOutputs = hw_outputs;
            fDSPInputs = dsp->getNumInputs();
            fDSPOutputs = dsp->getNumOutputs();
            fBufferSize = (buffer_size > 0) ? buffer_size : 1;  // at least one frame, so that slices move forward
            fDelete = to_delete;
            
            const int input_slots = std::max<int>(fDSPInputs, fHWInputs);
            fAdaptedInputs = new FAUSTFLOAT*[input_slots];
            const int extra_inputs = (std::max)(0, fDSPInputs - fHWInputs);
            for (int i = 0; i < extra_inputs; i++) {
                fAdaptedInputs[i + fHWInputs] = new FAUSTFLOAT[fBufferSize];
                memset(fAdaptedInputs[i + fHWInputs], 0, sizeof(FAUSTFLOAT) * fBufferSize);
            }
            
            const int output_slots = std::max<int>(fDSPOutputs, fHWOutputs);
            fAdaptedOutputs = new FAUSTFLOAT*[output_slots];
            const int extra_outputs = (std::max)(0, fDSPOutputs - fHWOutputs);
            for (int i = 0; i < extra_outputs; i++) {
                fAdaptedOutputs[i + fHWOutputs] = new FAUSTFLOAT[fBufferSize];
                memset(fAdaptedOutputs[i + fHWOutputs], 0, sizeof(FAUSTFLOAT) * fBufferSize);
            }
        }
    
        virtual ~dsp_adapter()
        {
            for (int i = 0; i < fDSPInputs - fHWInputs; i++) {
                delete [] fAdaptedInputs[i + fHWInputs];
            }
            delete [] fAdaptedInputs;
            
            for (int i = 0; i < fDSPOutputs - fHWOutputs; i++) {
                delete [] fAdaptedOutputs[i + fHWOutputs];
            }
            delete [] fAdaptedOutputs;
        
            // Decorator should not delete the decorated fDSP
            if (!fDelete) fDSP = nullptr;
        }
    
        virtual int getNumInputs() { return fHWInputs; }
        virtual int getNumOutputs() { return fHWOutputs; }
    
        virtual dsp_adapter* clone() { return new dsp_adapter(fDSP->clone(), fHWInputs, fHWOutputs, fBufferSize); }
    
        virtual void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            computeSlices(count, inputs, outputs, [this, date_usec](int offset, int slice) {
                // Each slice is dated with its first frame; -1 (timestamps in frames) is kept
                double date = (date_usec == -1 || offset == 0) ? date_usec : date_usec + offset * 1000000. / getSampleRate();
                fDSP->compute(date, slice, fAdaptedInputs, fAdaptedOutputs);
            });
        }
    
        // Without a date: the compute of the DSP without a date is called, which a timed_dsp
        // dates itself with the clock
        virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            computeSlices(count, inputs, outputs, [this](int, int slice) {
                fDSP->compute(slice, fAdaptedInputs, fAdaptedOutputs);
            });
        }
};

// Adapts a DSP for a different sample size. Samples are converted in buffers of SIZE frames:
// longer blocks are computed in slices of at most SIZE frames.
template <typename REAL_INT, typename REAL_EXT, int SIZE=4096>
class dsp_sample_adapter : public decorator_dsp {
    
    private:
    
        REAL_INT** fAdaptedInputs;
        REAL_INT** fAdaptedOutputs;
        bool fDelete;
    
        // Converts 'count' frames of the host inputs, from frame 'offset' on
        void adaptInputBuffers(int offset, int count, FAUSTFLOAT** inputs)
        {
            for (int chan = 0; chan < fDSP->getNumInputs(); chan++) {
                for (int frame = 0; frame < count; frame++) {
                    fAdaptedInputs[chan][frame] = REAL_INT(reinterpret_cast<REAL_EXT**>(inputs)[chan][offset + frame]);
                }
            }
        }
    
        // Converts 'count' frames into the host outputs, from frame 'offset' on
        void adaptOutputsBuffers(int offset, int count, FAUSTFLOAT** outputs)
        {
            for (int chan = 0; chan < fDSP->getNumOutputs(); chan++) {
                for (int frame = 0; frame < count; frame++) {
                    reinterpret_cast<REAL_EXT**>(outputs)[chan][offset + frame] = REAL_EXT(fAdaptedOutputs[chan][frame]);
                }
            }
        }

        /*
            One slice for a block of at most SIZE frames, an empty one included, as many as
            needed beyond: 'compute_slice' receives the position of the slice in the block and
            its length, and computes the DSP on the converted buffers.
        */
        template <typename ComputeSlice>
        void computeSlices(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs, ComputeSlice compute_slice)
        {
            int offset = 0;
            do {
                const int slice = (std::min)(SIZE, count - offset);
                adaptInputBuffers(offset, slice, inputs);
                compute_slice(offset, slice);
                adaptOutputsBuffers(offset, slice, outputs);
                offset += slice;
            } while (offset < count);
        }
    
    public:
    
        dsp_sample_adapter(::dsp* dsp, bool to_delete = true):decorator_dsp(dsp), fDelete(to_delete)
        {
            // Zeroed: an output the decorated DSP does not compute (see createChannelAdapter) is zero
            fAdaptedInputs = new REAL_INT*[dsp->getNumInputs()];
            for (int i = 0; i < dsp->getNumInputs(); i++) {
                fAdaptedInputs[i] = new REAL_INT[SIZE]();
            }
            
            fAdaptedOutputs = new REAL_INT*[dsp->getNumOutputs()];
            for (int i = 0; i < dsp->getNumOutputs(); i++) {
                fAdaptedOutputs[i] = new REAL_INT[SIZE]();
            }
        }
    
        virtual ~dsp_sample_adapter()
        {
            for (int i = 0; i < fDSP->getNumInputs(); i++) {
                delete [] fAdaptedInputs[i];
            }
            delete [] fAdaptedInputs;
            
            for (int i = 0; i < fDSP->getNumOutputs(); i++) {
                delete [] fAdaptedOutputs[i];
            }
            delete [] fAdaptedOutputs;
            
            // Decorator should not delete the decorated fDSP
            if (!fDelete) fDSP = nullptr;
        }
    
        virtual dsp_sample_adapter* clone() { return new dsp_sample_adapter(fDSP->clone()); }
    
        // Without a date: the compute of the DSP without a date is called, which a timed_dsp
        // dates itself with the clock
        virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            computeSlices(count, inputs, outputs, [this](int, int slice) {
                // DSP base class uses FAUSTFLOAT** type, so reinterpret_cast has to be used even if the real DSP uses REAL_INT
                fDSP->compute(slice, reinterpret_cast<FAUSTFLOAT**>(fAdaptedInputs), reinterpret_cast<FAUSTFLOAT**>(fAdaptedOutputs));
            });
        }
    
        virtual void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            computeSlices(count, inputs, outputs, [this, date_usec](int offset, int slice) {
                // Each slice is dated with its first frame; -1 (timestamps in frames) is kept
                double date = (date_usec == -1 || offset == 0) ? date_usec : date_usec + offset * 1000000. / getSampleRate();
                // DSP base class uses FAUSTFLOAT** type, so reinterpret_cast has to be used even if the real DSP uses REAL_INT
                fDSP->compute(date, slice, reinterpret_cast<FAUSTFLOAT**>(fAdaptedInputs), reinterpret_cast<FAUSTFLOAT**>(fAdaptedOutputs));
            });
        }
};

/*
    Adapts a DSP computing FAUSTFLOAT samples to a host with 'hw_inputs' and 'hw_outputs' channels
    of REAL_EXT samples, in blocks of any size. The channel adapter is next to the DSP: the buffers
    it gives the DSP for the channels the host does not have hold FAUSTFLOAT samples, as the DSP
    expects. When REAL_EXT is another type, the samples of the host are converted around it, so
    that these buffers are never read or written as REAL_EXT. Outputs of the host beyond those of
    the DSP are not computed: they keep their content, or are zero when the samples are converted.
    The DSP is deleted with the returned object when 'to_delete' is true.
*/
template <typename REAL_EXT>
::dsp* createChannelAdapter(::dsp* dsp, int hw_inputs, int hw_outputs, int buffer_size, bool to_delete = true)
{
    ::dsp* adapter = new dsp_adapter(dsp, hw_inputs, hw_outputs, buffer_size, to_delete);
    if (!std::is_same<REAL_EXT, FAUSTFLOAT>::value) {
        // The sample adapter deletes the channel adapter
        adapter = new dsp_sample_adapter<FAUSTFLOAT, REAL_EXT>(adapter);
    }
    return adapter;
}

// Template used to specialize double parameters expressed as NUM/DENOM
template <int NUM, int DENOM>
struct Double {
    static constexpr double value() { return double(NUM)/double(DENOM); }
};

// Base class for filters
template <class fVslider0, int fVslider1>
struct Filter {
    inline int getFactor() { return fVslider1; }
};

// Identity filter: copy input to output
template <class fVslider0, int fVslider1>
struct Identity : public Filter<fVslider0, fVslider1> {
    inline int getFactor() { return fVslider1; }
    
    inline void compute(int count, FAUSTFLOAT* input0, FAUSTFLOAT* output0)
    {
        memcpy(output0, input0, count * sizeof(FAUSTFLOAT));
    }
};

// Generated with process = fi.lowpass(3, ma.SR*hslider("FCFactor", 0.4, 0.4, 0.5, 0.01)/hslider("Factor", 2, 2, 8, 1));
template <class fVslider0, int fVslider1, typename REAL>
struct LowPass3 : public Filter<fVslider0, fVslider1> {
    
    REAL fVec0[2];
    REAL fRec1[2];
    REAL fRec0[3];
    
    inline REAL LowPass3_faustpower2_f(REAL value)
    {
        return (value * value);
    }
    
    LowPass3()
    {
        for (int l0 = 0; (l0 < 2); l0 = (l0 + 1)) {
            fVec0[l0] = 0.0;
        }
        for (int l1 = 0; (l1 < 2); l1 = (l1 + 1)) {
            fRec1[l1] = 0.0;
        }
        for (int l2 = 0; (l2 < 3); l2 = (l2 + 1)) {
            fRec0[l2] = 0.0;
        }
    }
    
    inline void compute(int count, FAUSTFLOAT* input0, FAUSTFLOAT* output0)
    {
        // Computed at template specialization time
        REAL fSlow0 = std::tan((3.1415926535897931 * (REAL(fVslider0::value()) / REAL(fVslider1))));
        REAL fSlow1 = (1.0 / fSlow0);
        REAL fSlow2 = (1.0 / (((fSlow1 + 1.0000000000000002) / fSlow0) + 1.0));
        REAL fSlow3 = (1.0 / (fSlow1 + 1.0));
        REAL fSlow4 = (1.0 - fSlow1);
        REAL fSlow5 = (((fSlow1 + -1.0000000000000002) / fSlow0) + 1.0);
        REAL fSlow6 = (2.0 * (1.0 - (1.0 / LowPass3_faustpower2_f(fSlow0))));
        // Computed at runtime
        for (int i = 0; (i < count); i = (i + 1)) {
            REAL fTemp0 = REAL(input0[i]);
            fVec0[0] = fTemp0;
            fRec1[0] = (0.0 - (fSlow3 * ((fSlow4 * fRec1[1]) - (fTemp0 + fVec0[1]))));
            fRec0[0] = (fRec1[0] - (fSlow2 * ((fSlow5 * fRec0[2]) + (fSlow6 * fRec0[1]))));
            output0[i] = FAUSTFLOAT((fSlow2 * (fRec0[2] + (fRec0[0] + (2.0 * fRec0[1])))));
            fVec0[1] = fVec0[0];
            fRec1[1] = fRec1[0];
            fRec0[2] = fRec0[1];
            fRec0[1] = fRec0[0];
        }
    }
};

// Generated with process = fi.lowpass(4, ma.SR*hslider("FCFactor", 0.4, 0.4, 0.5, 0.01)/hslider("Factor", 2, 2, 8, 1));
template <class fVslider0, int fVslider1, typename REAL>
struct LowPass4 : public Filter<fVslider0, fVslider1> {
    
    REAL fRec1[3];
    REAL fRec0[3];
    
    inline REAL LowPass4_faustpower2_f(REAL value)
    {
        return (value * value);
    }
    
    LowPass4()
    {
        for (int l0 = 0; (l0 < 3); l0 = (l0 + 1)) {
            fRec1[l0] = 0.0f;
        }
        for (int l1 = 0; (l1 < 3); l1 = (l1 + 1)) {
            fRec0[l1] = 0.0f;
        }
    }
    
    inline void compute(int count, FAUSTFLOAT* input0, FAUSTFLOAT* output0)
    {
        // Computed at template specialization time
        REAL fSlow0 = std::tan((3.1415926535897931 * (REAL(fVslider0::value()) / REAL(fVslider1))));
        REAL fSlow1 = (1.0 / fSlow0);
        REAL fSlow2 = (1.0 / (((fSlow1 + 0.76536686473017945) / fSlow0) + 1.0));
        REAL fSlow3 = (1.0 / (((fSlow1 + 1.8477590650225735) / fSlow0) + 1.0));
        REAL fSlow4 = (((fSlow1 + -1.8477590650225735) / fSlow0) + 1.0);
        REAL fSlow5 = (2.0 * (1.0 - (1.0 / LowPass4_faustpower2_f(fSlow0))));
        REAL fSlow6 = (((fSlow1 + -0.76536686473017945) / fSlow0) + 1.0);
        // Computed at runtime
        for (int i = 0; (i < count); i = (i + 1)) {
            fRec1[0] = (REAL(input0[i]) - (fSlow3 * ((fSlow4 * fRec1[2]) + (fSlow5 * fRec1[1]))));
            fRec0[0] = ((fSlow3 * (fRec1[2] + (fRec1[0] + (2.0 * fRec1[1])))) - (fSlow2 * ((fSlow6 * fRec0[2]) + (fSlow5 * fRec0[1]))));
            output0[i] = FAUSTFLOAT((fSlow2 * (fRec0[2] + (fRec0[0] + (2.0 * fRec0[1])))));
            fRec1[2] = fRec1[1];
            fRec1[1] = fRec1[0];
            fRec0[2] = fRec0[1];
            fRec0[1] = fRec0[0];
        }
    }
};

// Generated with process = fi.lowpass3e(ma.SR*hslider("FCFactor", 0.4, 0.4, 0.5, 0.01)/hslider("Factor", 2, 2, 8, 1));
template <class fVslider0, int fVslider1, typename REAL>
struct LowPass3e : public Filter<fVslider0, fVslider1> {
    
    REAL fRec1[3];
    REAL fVec0[2];
    REAL fRec0[2];
    
    inline REAL LowPass3e_faustpower2_f(REAL value)
    {
        return (value * value);
    }
    
    LowPass3e()
    {
        for (int l0 = 0; (l0 < 3); l0 = (l0 + 1)) {
            fRec1[l0] = 0.0;
        }
        for (int l1 = 0; (l1 < 2); l1 = (l1 + 1)) {
            fVec0[l1] = 0.0;
        }
        for (int l2 = 0; (l2 < 2); l2 = (l2 + 1)) {
            fRec0[l2] = 0.0;
        }
    }
    
    inline void compute(int count, FAUSTFLOAT* input0, FAUSTFLOAT* output0)
    {
        // Computed at template specialization time
        REAL fSlow0 = std::tan((3.1415926535897931 * (REAL(fVslider0::value()) / REAL(fVslider1))));
        REAL fSlow1 = (1.0 / fSlow0);
        REAL fSlow2 = (1.0 / (fSlow1 + 0.82244590899881598));
        REAL fSlow3 = (0.82244590899881598 - fSlow1);
        REAL fSlow4 = (1.0 / (((fSlow1 + 0.80263676416103003) / fSlow0) + 1.4122708937742039));
        REAL fSlow5 = LowPass3e_faustpower2_f(fSlow0);
        REAL fSlow6 = (0.019809144837788999 / fSlow5);
        REAL fSlow7 = (fSlow6 + 1.1615164189826961);
        REAL fSlow8 = (((fSlow1 + -0.80263676416103003) / fSlow0) + 1.4122708937742039);
        REAL fSlow9 = (2.0 * (1.4122708937742039 - (1.0 / fSlow5)));
        REAL fSlow10 = (2.0 * (1.1615164189826961 - fSlow6));
        // Computed at runtime
        for (int i = 0; (i < count); i = (i + 1)) {
            fRec1[0] = (REAL(input0[i]) - (fSlow4 * ((fSlow8 * fRec1[2]) + (fSlow9 * fRec1[1]))));
            REAL fTemp0 = (fSlow4 * (((fSlow7 * fRec1[0]) + (fSlow10 * fRec1[1])) + (fSlow7 * fRec1[2])));
            fVec0[0] = fTemp0;
            fRec0[0] = (0.0 - (fSlow2 * ((fSlow3 * fRec0[1]) - (fTemp0 + fVec0[1]))));
            output0[i] = FAUSTFLOAT(fRec0[0]);
            fRec1[2] = fRec1[1];
            fRec1[1] = fRec1[0];
            fVec0[1] = fVec0[0];
            fRec0[1] = fRec0[0];
        }
    }
};

// Generated with process = fi.lowpass6e(ma.SR*hslider("FCFactor", 0.4, 0.4, 0.5, 0.01)/hslider("Factor", 2, 2, 8, 1));
template <class fVslider0, int fVslider1, typename REAL>
struct LowPass6e : public Filter<fVslider0, fVslider1> {
    
    REAL fRec2[3];
    REAL fRec1[3];
    REAL fRec0[3];
    
    inline REAL LowPass6e_faustpower2_f(REAL value)
    {
        return (value * value);
    }
    
    LowPass6e()
    {
        for (int l0 = 0; (l0 < 3); l0 = (l0 + 1)) {
            fRec2[l0] = 0.0;
        }
        for (int l1 = 0; (l1 < 3); l1 = (l1 + 1)) {
            fRec1[l1] = 0.0;
        }
        for (int l2 = 0; (l2 < 3); l2 = (l2 + 1)) {
            fRec0[l2] = 0.0;
        }
    }
    
    inline void compute(int count, FAUSTFLOAT* input0, FAUSTFLOAT* output0)
    {
        // Computed at template specialization time
        REAL fSlow0 = std::tan((3.1415926535897931 * (REAL(fVslider0::value()) / REAL(fVslider1))));
        REAL fSlow1 = (1.0 / fSlow0);
        REAL fSlow2 = (1.0 / (((fSlow1 + 0.16840487111358901) / fSlow0) + 1.0693584077073119));
        REAL fSlow3 = LowPass6e_faustpower2_f(fSlow0);
        REAL fSlow4 = (1.0 / fSlow3);
        REAL fSlow5 = (fSlow4 + 53.536152954556727);
        REAL fSlow6 = (1.0 / (((fSlow1 + 0.51247864188914105) / fSlow0) + 0.68962136448467504));
        REAL fSlow7 = (fSlow4 + 7.6217312988706034);
        REAL fSlow8 = (1.0 / (((fSlow1 + 0.78241304682164503) / fSlow0) + 0.24529150870616001));
        REAL fSlow9 = (9.9999997054999994e-05 / fSlow3);
        REAL fSlow10 = (fSlow9 + 0.00043322720055500002);
        REAL fSlow11 = (((fSlow1 + -0.78241304682164503) / fSlow0) + 0.24529150870616001);
        REAL fSlow12 = (2.0 * (0.24529150870616001 - fSlow4));
        REAL fSlow13 = (2.0 * (0.00043322720055500002 - fSlow9));
        REAL fSlow14 = (((fSlow1 + -0.51247864188914105) / fSlow0) + 0.68962136448467504);
        REAL fSlow15 = (2.0 * (0.68962136448467504 - fSlow4));
        REAL fSlow16 = (2.0 * (7.6217312988706034 - fSlow4));
        REAL fSlow17 = (((fSlow1 + -0.16840487111358901) / fSlow0) + 1.0693584077073119);
        REAL fSlow18 = (2.0 * (1.0693584077073119 - fSlow4));
        REAL fSlow19 = (2.0 * (53.536152954556727 - fSlow4));
        // Computed at runtime
        for (int i = 0; (i < count); i = (i + 1)) {
            fRec2[0] = (REAL(input0[i]) - (fSlow8 * ((fSlow11 * fRec2[2]) + (fSlow12 * fRec2[1]))));
            fRec1[0] = ((fSlow8 * (((fSlow10 * fRec2[0]) + (fSlow13 * fRec2[1])) + (fSlow10 * fRec2[2]))) - (fSlow6 * ((fSlow14 * fRec1[2]) + (fSlow15 * fRec1[1]))));
            fRec0[0] = ((fSlow6 * (((fSlow7 * fRec1[0]) + (fSlow16 * fRec1[1])) + (fSlow7 * fRec1[2]))) - (fSlow2 * ((fSlow17 * fRec0[2]) + (fSlow18 * fRec0[1]))));
            output0[i] = FAUSTFLOAT((fSlow2 * (((fSlow5 * fRec0[0]) + (fSlow19 * fRec0[1])) + (fSlow5 * fRec0[2]))));
            fRec2[2] = fRec2[1];
            fRec2[1] = fRec2[0];
            fRec1[2] = fRec1[1];
            fRec1[1] = fRec1[0];
            fRec0[2] = fRec0[1];
            fRec0[1] = fRec0[0];
        }
    }
};

// A "si.bus(N)" like hard-coded class
struct dsp_bus : public ::dsp {
    
    int fChannels;
    int fSampleRate;
    
    dsp_bus(int channels):fChannels(channels), fSampleRate(-1)
    {}
    
    virtual int getNumInputs() { return fChannels; }
    virtual int getNumOutputs() { return fChannels; }
    
    virtual int getSampleRate() { return fSampleRate; }
    
    virtual void buildUserInterface(UI* ui_interface) {}
    virtual void init(int sample_rate)
    {
        //classInit(sample_rate);
        instanceInit(sample_rate);
    }
    
    virtual void instanceInit(int sample_rate)
    {
        fSampleRate = sample_rate;
        instanceConstants(sample_rate);
        instanceResetUserInterface();
        instanceClear();
    }
    
    virtual void instanceConstants(int sample_rate) {}
    virtual void instanceResetUserInterface() {}
    virtual void instanceClear() {}
    
    virtual ::dsp* clone() { return new dsp_bus(fChannels); }
    
    virtual void metadata(Meta* m) {}
    
    virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
    {
        for (int chan = 0; chan < fChannels; chan++) {
            memcpy(outputs[chan], inputs[chan], sizeof(FAUSTFLOAT) * count);
        }
    }
    
    virtual void compute(double /*date_usec*/, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
    {
        compute(count, inputs, outputs);
    }
    
};

/*
    Base class for sample-rate adapter.

    The DSP computes in buffers of the adapter, allocated once by the constructor: they hold
    kBufferSize frames at the higher of the two sample rates. A block longer than that is computed
    in slices, each a separate call of the DSP, with the state of the filters and of the DSP
    carried from one slice to the next: the output is the same as in a single call.
*/
template <typename FILTER>
class sr_sampler : public decorator_dsp {
    
    protected:
    
        enum { kBufferSize = 4096 };

        std::vector<FILTER> fInputLowPass;
        std::vector<FILTER> fOutputLowPass;
    
        // The input and output buffers of the DSP, and their pointers
        std::vector<std::vector<FAUSTFLOAT>> fInputBuffers;
        std::vector<std::vector<FAUSTFLOAT>> fOutputBuffers;
        std::vector<FAUSTFLOAT*> fInputs;
        std::vector<FAUSTFLOAT*> fOutputs;

        // The longest slice, in frames at the sample rate of the caller
        int fSliceSize;
        int fHostSampleRate;

        inline int getFactor() { return FILTER().getFactor(); }

        double sliceDate(double date_usec, int offset)
        {
            // The child's rate can be rounded when downsampling; use the caller's exact rate.
            return (date_usec == -1 || offset == 0 || fHostSampleRate <= 0)
                       ? date_usec
                       : date_usec + offset * 1000000. / fHostSampleRate;
        }

        void allocateBuffers(int frames)
        {
            fInputBuffers.assign(fDSP->getNumInputs(), std::vector<FAUSTFLOAT>(frames));
            fOutputBuffers.assign(fDSP->getNumOutputs(), std::vector<FAUSTFLOAT>(frames));
            for (auto& buffer : fInputBuffers) {
                fInputs.push_back(buffer.data());
            }
            for (auto& buffer : fOutputBuffers) {
                fOutputs.push_back(buffer.data());
            }
        }

        void clearFilters()
        {
            for (auto& filter : fInputLowPass) {
                filter = FILTER();
            }
            for (auto& filter : fOutputLowPass) {
                filter = FILTER();
            }
        }
    
    public:
    
        virtual void instanceClear()
        {
            fDSP->instanceClear();
            clearFilters();
        }

        sr_sampler(::dsp* dsp):decorator_dsp(dsp), fSliceSize(1), fHostSampleRate(0)
        {
            for (int chan = 0; chan < fDSP->getNumInputs(); chan++) {
                fInputLowPass.push_back(FILTER());
            }
            for (int chan = 0; chan < fDSP->getNumOutputs(); chan++) {
                fOutputLowPass.push_back(FILTER());
            }
        }
};

// Down sample-rate adapter
template <typename FILTER>
class dsp_down_sampler : public sr_sampler<FILTER> {
    
    private:

        // The inputs of the caller, filtered: the caller may share its input buffers with another DSP
        std::vector<FAUSTFLOAT> fFiltered;

        void computeSlice(int offset, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs,
                          bool dated, double date_usec)
        {
            int factor = this->getFactor();
            int real_count = count / factor;

            // Adapt inputs
            for (int chan = 0; chan < this->fDSP->getNumInputs(); chan++) {
                this->fInputLowPass[chan].compute(count, inputs[chan] + offset, fFiltered.data());
                // Decimate
                for (int frame = 0; frame < real_count; frame++) {
                    this->fInputs[chan][frame] = fFiltered[frame * factor];
                }
            }

            // Compute at lower rate
            if (dated) {
                this->fDSP->compute(date_usec, real_count, this->fInputs.data(), this->fOutputs.data());
            } else {
                this->fDSP->compute(real_count, this->fInputs.data(), this->fOutputs.data());
            }

            // Adapt outputs
            for (int chan = 0; chan < this->fDSP->getNumOutputs(); chan++) {
                FAUSTFLOAT* output = outputs[chan] + offset;
                // Puts zeros
                memset(output, 0, sizeof(FAUSTFLOAT) * count);
                for (int frame = 0; frame < real_count; frame++) {
                    // Copy one sample every 'DownFactor'
                    // Apply volume
                    //output[frame * factor] = this->fOutputs[chan][frame] * factor;
                    output[frame * factor] = this->fOutputs[chan][frame];
                }
                // Lowpass filtering in place on 'outputs'
                this->fOutputLowPass[chan].compute(count, output, output);
            }
        }

    public:
    
        dsp_down_sampler(dsp* dsp):sr_sampler<FILTER>(dsp)
        {
            // Slices of a multiple of the factor: the decimation keeps the frames of a single call
            int factor = this->getFactor();
            this->fSliceSize = (std::max)(1, int(this->kBufferSize) / factor) * factor;
            this->allocateBuffers(this->fSliceSize / factor);
            fFiltered.resize(this->fSliceSize);
        }
    
        virtual void init(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->init(sample_rate / this->getFactor());
            this->clearFilters();
        }
    
        virtual void instanceInit(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->instanceInit(sample_rate / this->getFactor());
            this->clearFilters();
        }
    
        virtual void instanceConstants(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->instanceConstants(sample_rate / this->getFactor());
        }
    
        virtual dsp_down_sampler* clone() { return new dsp_down_sampler(decorator_dsp::clone()); }
    
        virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            for (int offset = 0; offset < count; offset += this->fSliceSize) {
                computeSlice(offset, (std::min)(this->fSliceSize, count - offset), inputs, outputs,
                             false, 0);
            }
        }

        virtual void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            for (int offset = 0; offset < count; offset += this->fSliceSize) {
                computeSlice(offset, (std::min)(this->fSliceSize, count - offset), inputs, outputs,
                             true, this->sliceDate(date_usec, offset));
            }
        }
};

// Up sample-rate adapter
template <typename FILTER>
class dsp_up_sampler : public sr_sampler<FILTER> {

    private:

        void computeSlice(int offset, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs,
                          bool dated, double date_usec)
        {
            int factor = this->getFactor();
            int real_count = count * factor;

            // Adapt inputs
            for (int chan = 0; chan < this->fDSP->getNumInputs(); chan++) {
                FAUSTFLOAT* input = this->fInputs[chan];
                // Puts zeros
                memset(input, 0, sizeof(FAUSTFLOAT) * real_count);
                for (int frame = 0; frame < count; frame++) {
                    // Copy one sample every 'UpFactor'
                    input[frame * factor] = inputs[chan][offset + frame];
                }
                // Lowpass filtering in place on the inputs of the DSP
                this->fInputLowPass[chan].compute(real_count, input, input);
            }

            // Compute at upper rate
            if (dated) {
                this->fDSP->compute(date_usec, real_count, this->fInputs.data(), this->fOutputs.data());
            } else {
                this->fDSP->compute(real_count, this->fInputs.data(), this->fOutputs.data());
            }

            // Adapt outputs
            for (int chan = 0; chan < this->fDSP->getNumOutputs(); chan++) {
                FAUSTFLOAT* output = this->fOutputs[chan];
                // Lowpass filtering in place on the outputs of the DSP
                this->fOutputLowPass[chan].compute(real_count, output, output);
                // Decimate
                for (int frame = 0; frame < count; frame++) {
                    // Apply volume
                    //outputs[chan][offset + frame] = output[frame * factor] * factor;
                    outputs[chan][offset + frame] = output[frame * factor];
                }
            }
        }

    public:
    
        dsp_up_sampler(dsp* dsp):sr_sampler<FILTER>(dsp)
        {
            this->fSliceSize = (std::max)(1, int(this->kBufferSize) / this->getFactor());
            this->allocateBuffers(this->fSliceSize * this->getFactor());
        }
    
        virtual void init(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->init(sample_rate * this->getFactor());
            this->clearFilters();
        }
    
        virtual void instanceInit(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->instanceInit(sample_rate * this->getFactor());
            this->clearFilters();
        }
    
        virtual void instanceConstants(int sample_rate)
        {
            this->fHostSampleRate = sample_rate;
            this->fDSP->instanceConstants(sample_rate * this->getFactor());
        }
    
        virtual dsp_up_sampler* clone() { return new dsp_up_sampler(decorator_dsp::clone()); }
    
        virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            for (int offset = 0; offset < count; offset += this->fSliceSize) {
                computeSlice(offset, (std::min)(this->fSliceSize, count - offset), inputs, outputs,
                             false, 0);
            }
        }
    
        virtual void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            for (int offset = 0; offset < count; offset += this->fSliceSize) {
                computeSlice(offset, (std::min)(this->fSliceSize, count - offset), inputs, outputs,
                             true, this->sliceDate(date_usec, offset));
            }
        }
};

// Create a UP/DS + Filter adapted DSP
template <typename REAL>
dsp* createSRAdapter(::dsp* DSP, std::string& error, int ds = 0, int us = 0, int filter = 0)
{
    if (ds >= 2) {
        switch (filter) {
            case 0:
                if (ds == 2) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 2>>(DSP);
                } else if (ds == 3) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 3>>(DSP);
                } else if (ds == 4) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 4>>(DSP);
                } else if (ds == 8) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 8>>(DSP);
                } else if (ds == 16) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 16>>(DSP);
                } else if (ds == 32) {
                    return new dsp_down_sampler<Identity<Double<1,1>, 32>>(DSP);
                } else {
                    error = "ERROR : ds factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 1:
                if (ds == 2) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 2, REAL>>(DSP);
                } else if (ds == 3) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 3, REAL>>(DSP);
                } else if (ds == 4) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 4, REAL>>(DSP);
                } else if (ds == 8) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 8, REAL>>(DSP);
                } else if (ds == 16) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 16, REAL>>(DSP);
                } else if (ds == 32) {
                    return new dsp_down_sampler<LowPass3<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : ds factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 2:
                if (ds == 2) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 2, REAL>>(DSP);
                } else if (ds == 3) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 3, REAL>>(DSP);
                } else if (ds == 4) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 4, REAL>>(DSP);
                } else if (ds == 8) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 8, REAL>>(DSP);
                } else if (ds == 16) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 16, REAL>>(DSP);
                } else if (ds == 32) {
                    return new dsp_down_sampler<LowPass4<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : ds factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 3:
                if (ds == 2) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 2, REAL>>(DSP);
                } else if (ds == 3) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 3, REAL>>(DSP);
                } else if (ds == 4) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 4, REAL>>(DSP);
                } else if (ds == 8) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 8, REAL>>(DSP);
                } else if (ds == 16) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 16, REAL>>(DSP);
                } else if (ds == 32) {
                    return new dsp_down_sampler<LowPass3e<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : ds factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 4:
                if (ds == 2) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 2, REAL>>(DSP);
                } else if (ds == 3) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 3, REAL>>(DSP);
                } else if (ds == 4) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 4, REAL>>(DSP);
                } else if (ds == 8) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 8, REAL>>(DSP);
                } else if (ds == 16) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 16, REAL>>(DSP);
                } else if (ds == 32) {
                    return new dsp_down_sampler<LowPass6e<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : ds factor type must be in [2..32] range\n";
                    return nullptr;
                }
            default:
                error = "ERROR : filter type must be in [0..4] range\n";
                return nullptr;
        }
    } else if (us >= 2) {
        
        switch (filter) {
            case 0:
                if (us == 2) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 2>>(DSP);
                } else if (us == 3) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 3>>(DSP);
                } else if (us == 4) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 4>>(DSP);
                } else if (us == 8) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 8>>(DSP);
                } else if (us == 16) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 16>>(DSP);
                } else if (us == 32) {
                    return new dsp_up_sampler<Identity<Double<1,1>, 32>>(DSP);
                } else {
                    error = "ERROR : us factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 1:
                if (us == 2) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 2, REAL>>(DSP);
                } else if (us == 3) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 3, REAL>>(DSP);
                } else if (us == 4) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 4, REAL>>(DSP);
                } else if (us == 8) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 8, REAL>>(DSP);
                } else if (us == 16) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 16, REAL>>(DSP);
                } else if (us == 32) {
                    return new dsp_up_sampler<LowPass3<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : us factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 2:
                if (us == 2) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 2, REAL>>(DSP);
                } else if (us == 3) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 3, REAL>>(DSP);
                } else if (us == 4) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 4, REAL>>(DSP);
                } else if (us == 8) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 8, REAL>>(DSP);
                } else if (us == 16) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 16, REAL>>(DSP);
                } else if (us == 32) {
                    return new dsp_up_sampler<LowPass4<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : us factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 3:
                if (us == 2) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 2, REAL>>(DSP);
                } else if (us == 3) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 3, REAL>>(DSP);
                } else if (us == 4) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 4, REAL>>(DSP);
                } else if (us == 8) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 8, REAL>>(DSP);
                } else if (us == 16) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 16, REAL>>(DSP);
                } else if (us == 32) {
                    return new dsp_up_sampler<LowPass3e<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : us factor type must be in [2..32] range\n";
                    return nullptr;
                }
            case 4:
                if (us == 2) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 2, REAL>>(DSP);
                } else if (us == 3) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 3, REAL>>(DSP);
                } else if (us == 4) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 4, REAL>>(DSP);
                } else if (us == 8) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 8, REAL>>(DSP);
                } else if (us == 16) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 16, REAL>>(DSP);
                } else if (us == 32) {
                    return new dsp_up_sampler<LowPass6e<Double<45,100>, 32, REAL>>(DSP);
                } else {
                    error = "ERROR : us factor type must be in [2..32] range\n";
                    return nullptr;
                }
            default:
                error = "ERROR : filter type must be in [0..4] range\n";
                return nullptr;
        }
    } else {
        return DSP;
    }
}
    
#endif
/************************** END dsp-adapter.h **************************/
