/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2019-2020 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published by
    the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#ifndef _FBC_EXECUTOR_H
#define _FBC_EXECUTOR_H

#include <cstring>
#include <memory>
#include <vector>

#include "dsp_aux.hh"
#include "faust/gui/CGlue.h"
#include "interpreter_bytecode.hh"

typedef std::map<std::string, Soundfile*> soundTable;

/*
 An element convolve("label", N, M) : the structure that the architecture fills, and the Soundfile through
 which the code reads it (one channel, the data ; the length of its part 0, the number of responses ; its
 sample rate, the current response).
*/
struct FBCConvolve {
    std::string fName;             // the name of the zone in the code
    int         fChannels = 0;     // N
    int         fLength   = 0;     // M
    size_t      fBytes    = 0;     // the bytes of a prepared response
    int         fHeap     = 0;     // the place in the real heap of the array where 'prepare' works
    Convolve    fZone     = {0, 0, nullptr};
    Soundfile   fReader;           // one silent channel, whose buffer is replaced by the data
    double*     fSilence;          // that buffer

    FBCConvolve(const std::string& name, int channels, int length, size_t bytes, int heap)
        : fName(name), fChannels(channels), fLength(length), fBytes(bytes), fHeap(heap), fSilence(fReader.fBuffers[0])
    {
        update();
    }

    FBCConvolve(const FBCConvolve&)            = delete;
    FBCConvolve& operator=(const FBCConvolve&) = delete;

    ~FBCConvolve() { fReader.fBuffers[0] = fSilence; }

    void update()
    {
        const bool given    = fZone.fData && fZone.fCount > 0;
        fReader.fLength[0]  = given ? fZone.fCount : 0;
        fReader.fSR[0]      = fZone.fCurrent;
        fReader.fBuffers[0] = given ? static_cast<double*>(fZone.fData) : fSilence;
    }
};

// The silent soundfile used when the UI does not set a soundfile (like dynamic_defaultsound in the LLVM backend)
inline Soundfile* getInterpreterDefaultSound()
{
    static Soundfile* defaultsound = new Soundfile();
    return defaultsound;
}

/*
 * The base class for Interpreter and mixed Interpreter/Compiler.
 */
template <class REAL>
class FBCExecutor {
   protected:
    soundTable                                fSoundTable;
    std::vector<std::unique_ptr<FBCConvolve>> fConvolves;

   public:
    virtual ~FBCExecutor() {}

    // The elements of convolve, before the code that reads them is compiled or executed
    void addConvolves(FIRUserInterfaceBlockInstruction<REAL>* block)
    {
        for (const auto& it : block->fInstructions) {
            if (it->fOpcode == FBCInstruction::kAddConvolve) {
                // at its number, the order of the code, that is not the one of the user interface
                const size_t k = size_t(it->fOffset);
                if (fConvolves.size() <= k) {
                    fConvolves.resize(k + 1);
                }
                fConvolves[k].reset(new FBCConvolve(it->fKey, int(it->fInit), int(it->fMin), size_t(it->fMax) * 64,
                                                    int(it->fStep)));
                fSoundTable[it->fKey] = &fConvolves[k]->fReader;
            }
        }
    }

    // What the architecture has written, at the start of a block
    void updateConvolves()
    {
        for (auto& it : fConvolves) {
            it->update();
        }
    }

    // The number of the element whose zone is given, -1 when it is not one of them
    int findConvolve(const Convolve* zone) const
    {
        for (size_t k = 0; k < fConvolves.size(); k++) {
            if (&fConvolves[k]->fZone == zone) {
                return int(k);
            }
        }
        return -1;
    }

    // The zone of the element number k (the offset of a declaration is -2 - k), as a zone of the glue
    REAL* convolveZone(int k) { return reinterpret_cast<REAL*>(&fConvolves[k]->fZone); }

    // The preparation of a response of the element number k, by the code of 'block'
    void prepareConvolve(int k, FBCBlockInstruction<REAL>* block, const double* coefficients, void* data)
    {
        const FBCConvolve& c    = *fConvolves[k];
        const int          size = c.fChannels * c.fLength;
        REAL*              heap = getRealHeap() + c.fHeap;
        for (int i = 0; i < size; i++) {
            heap[i] = REAL(coefficients[i]);
        }
        executeBlock(block);
        memcpy(data, heap + size, c.fBytes);
    }

    virtual REAL* getRealHeap() { return nullptr; }

    virtual void executeBuildUserInterface(FIRUserInterfaceBlockInstruction<REAL>* block,
                                           UIInterface*                            glue) {};
    virtual void executeBlock(FBCBlockInstruction<REAL>* block) {};

    // Sets 'defaultsound' in the soundfiles that the UI did not set, like JSONUIDecoder::resetUserInterface
    // does for the LLVM backend. Otherwise the code reads an empty soundfile (the client may keep a zone
    // empty until it has loaded a file, and the 'addSoundfile' of the UI may even do nothing).
    void setDefaultSoundfiles(Soundfile* defaultsound)
    {
        for (auto& it : fSoundTable) {
            if (it.second == nullptr) {
                it.second = defaultsound;
            }
        }
    }

    // Possibly compile (when using LLVM or MIR)
    virtual void compileBlock(FBCBlockInstruction<REAL>* block) {}

    virtual void setIntValue(int offset, int value) {}
    virtual int  getIntValue(int offset) { return -1; }

    virtual void setInput(int offset, REAL* buffer) {}
    virtual void setOutput(int offset, REAL* buffer) {}

    virtual void updateInputControls() {}
    virtual void updateOutputControls() {}

    virtual void dumpMemory(std::vector<FBCBlockInstruction<REAL>*> blocks, const std::string& name,
                            const std::string& filename)
    {
    }
};

/*
 * The base class for a Compiler to compile the hot 'compute' function.
 */
template <class REAL>
class FBCExecuteFun {
   protected:
    soundTable& fSoundTable;

   public:
    FBCExecuteFun() {}
    // The FBC block used in the 'compute' function.
    FBCExecuteFun(FBCBlockInstruction<REAL>* fbc_block, soundTable& sound_table)
        : fSoundTable(sound_table)
    {
    }
    virtual ~FBCExecuteFun() {}

    /*
     * The function to be executed each cycle.
     *
     * @param int_heap - the integer heap
     * @param real_heap - the REAL heap
     * @param inputs - the audio inputs
     * @param outputs - the audio outputs
     */
    virtual void execute(int* int_heap, REAL* real_heap, REAL** inputs, REAL** outputs) {}
};

#endif
