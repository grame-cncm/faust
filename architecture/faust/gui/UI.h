/************************** BEGIN UI.h *****************************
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
 ********************************************************************/

#ifndef __UI_H__
#define __UI_H__

#include <cstddef>

#include "faust/export.h"

#ifndef FAUSTFLOAT
#define FAUSTFLOAT float
#endif

/*******************************************************************************
 * UI : Faust DSP User Interface
 * User Interface as expected by the buildUserInterface() method of a DSP.
 * This abstract class contains only the method that the Faust compiler can
 * generate to describe a DSP user interface.
 ******************************************************************************/

struct Soundfile;

/*******************************************************************************
 * Convolve : the responses of convolve("label", N, M)
 * The architecture writes the fields ; the DSP reads them once, at the start of
 * each block. fData holds fCount responses, each one the number of bytes given
 * by addConvolve, 64-aligned, written by dsp::prepare from N channels of M
 * coefficients. fCurrent is the number of the response to use, bounded by the
 * DSP to [0, fCount - 1] ; without data (fData null or fCount <= 0) the output
 * is silent. A response may be rewritten in place while the DSP plays.
 * In an upsampling or a downsampling, the DSP counts the coefficients at the rate of
 * the region : declare, called just before addConvolve with the address of the
 * Convolve as its zone, gives the key "clock_ratio", the rate of the region
 * divided by the rate of the host. The ratio is 1 when it is not declared.
 ******************************************************************************/

#ifndef FAUST_CONVOLVE_STRUCT
#define FAUST_CONVOLVE_STRUCT
struct Convolve {
    int   fCurrent;
    int   fCount;
    void* fData;
};
#endif

template <typename REAL>
struct FAUST_API UIReal {
    
    UIReal() {}
    virtual ~UIReal() {}
    
    // -- widget's layouts
    
    virtual void openTabBox(const char* label) = 0;
    virtual void openHorizontalBox(const char* label) = 0;
    virtual void openVerticalBox(const char* label) = 0;
    virtual void closeBox() = 0;
    
    // -- active widgets
    
    virtual void addButton(const char* label, REAL* zone) = 0;
    virtual void addCheckButton(const char* label, REAL* zone) = 0;
    virtual void addVerticalSlider(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step) = 0;
    virtual void addHorizontalSlider(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step) = 0;
    virtual void addNumEntry(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step) = 0;
    
    // -- passive widgets
    
    virtual void addHorizontalBargraph(const char* label, REAL* zone, REAL min, REAL max) = 0;
    virtual void addVerticalBargraph(const char* label, REAL* zone, REAL min, REAL max) = 0;
    
    // -- soundfiles
    
    virtual void addSoundfile(const char* label, const char* filename, Soundfile** sf_zone) = 0;

    // -- metadata declarations
    
    virtual void declare(REAL* /*zone*/, const char* /*key*/, const char* /*val*/) {}

    // To be used by LLVM client: the size of the zones of this UI. Not sizeof(FAUSTFLOAT): libfaust,
    // compiled with its own FAUSTFLOAT, also defines UIReal<float> and UIReal<double>, and the client
    // can get the libfaust definition of this function.
    virtual int sizeOfFAUSTFLOAT() { return sizeof(REAL); }

    // -- convolutions : the element of convolve("label", N, M), the bytes of one prepared response.
    // Last in the class, so that the places of the older methods in the table of virtual functions,
    // which libfaust and the C glue rely on, do not move.

    virtual void addConvolve(const char* /*label*/, const char* /*url*/, int /*channels*/, int /*length*/,
                             size_t /*bytes*/, Convolve* /*zone*/) {}
};

struct FAUST_API UI : public UIReal<FAUSTFLOAT> {
    UI() {}
    virtual ~UI() {}
#ifdef DAISY_NO_RTTI
    virtual bool isSoundUI() const { return false; }
    virtual bool isMidiInterface() const { return false; }
#endif
};

#endif
/**************************  END  UI.h **************************/
