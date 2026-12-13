/************************** BEGIN ofaudio-dsp.h *************************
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

#ifndef __openframework__
#define __openframework__

#include <algorithm>

#include "faust/audio/audio.h"
#include "faust/dsp/dsp.h"

#include "ofSoundStream.h"
#include "ofSoundBuffer.h"
#include "ofBaseTypes.h"

class ofaudio : public audio, public ofBaseSoundInput, public ofBaseSoundOutput {
    
    private:
    
        // Size of the deinterleaved buffers, in frames: longer blocks are computed in slices
        enum { kMaxSlice = 4096 };

        ofSoundStream fStream;
        ofSoundBuffer fInBuffer;
        float** fNIInputs;
        float** fNIOutputs;
        int fSampleRate;
        int fBufferSize;
        ::dsp* fDSP;
    
    public:
    
        ofaudio(int srate, int bsize):fNIInputs(nullptr), fNIOutputs(nullptr), fSampleRate(srate), fBufferSize(bsize), fDSP(nullptr) {}
        virtual ~ofaudio()
        {
            fStream.stop();
            fStream.close();
            
            if (!fDSP) return;
            for (int i = 0; i < fDSP->getNumInputs(); i++) {
                delete [] fNIInputs[i];
            }
            delete [] fNIInputs;
            
            for (int i = 0; i < fDSP->getNumOutputs(); i++) {
                delete [] fNIOutputs[i];
            }
            delete [] fNIOutputs;
        }
    
        // updated version for OF
        void audioIn(ofSoundBuffer& input)
        {
            // Keep the input buffer to be used in 'audioOut' for the same audio cycle
            fInBuffer = input;
        }
    
        void audioOut(ofSoundBuffer& output)
        {
            AVOIDDENORMALS;
            
            // The block length comes from the stream: compute it in slices of at most kMaxSlice frames
            const int count = int(output.getNumFrames());
            for (int offset = 0; offset < count; offset += kMaxSlice) {
                const int slice = (std::min)(int(kMaxSlice), count - offset);

                // Deinterleave input (= fInBuffer)
                for (int chan = 0; chan < fDSP->getNumInputs(); chan++) {
                    for (int frame = 0; frame < slice; frame++) {
                        fNIInputs[chan][frame] = fInBuffer[chan + (offset + frame) * fDSP->getNumInputs()];
                    }
                }

                fDSP->compute(slice, fNIInputs, fNIOutputs);

                // Interleave output
                for (int chan = 0; chan < fDSP->getNumOutputs(); chan++) {
                    for (int frame = 0; frame < slice; frame++) {
                        output[chan + (offset + frame) * fDSP->getNumOutputs()] = fNIOutputs[chan][frame];
                    }
                }
            }
        }
    
        bool init(const char* name, ::dsp* dsp)
        {
            fDSP = dsp;
            //fStream.printDeviceList();
            
            fNIInputs = new float*[fDSP->getNumInputs()];
            for (int i = 0; i < fDSP->getNumInputs(); i++) {
                fNIInputs[i] = new float[kMaxSlice];
            }
            fNIOutputs = new float*[fDSP->getNumOutputs()];
            for (int i = 0; i < fDSP->getNumOutputs(); i++) {
                fNIOutputs[i] = new float[kMaxSlice];
            }
            
            if (fDSP->getNumInputs() > 0) {
                fStream.setInput(this);
            }
            if (fDSP->getNumOutputs() > 0) {
                fStream.setOutput(this);
            }
            
            fDSP->init(fSampleRate);
            return true;
        }
    
        bool start()
        {
            ofSoundStreamSettings settings;
            
            settings.setInListener(this);
            settings.setOutListener(this);
            settings.sampleRate = fSampleRate;
            settings.numOutputChannels = fDSP->getNumOutputs();
            settings.numInputChannels = fDSP->getNumInputs();
            settings.bufferSize = fBufferSize;
            
            return fStream.setup(settings);
        }
    
        void stop()
        {
            fStream.stop();
        }
    
        int getBufferSize()
        {
            return fStream.getBufferSize();
        }
    
        int getSampleRate()
        {
            return fStream.getSampleRate();
        }
    
        int getNumInputs() { return fStream.getNumInputChannels(); }
        int getNumOutputs() { return fStream.getNumOutputChannels(); }
    
        float getCPULoad() { return 0.f; }
};

#endif
/**************************  END  ofaudio-dsp.h **************************/
