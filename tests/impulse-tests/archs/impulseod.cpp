/************************************************************************
 FAUST Architecture File
 Copyright (C) 2016-2026 GRAME, Centre National de Creation Musicale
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

 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************/

#ifndef FAUSTFLOAT
#define FAUSTFLOAT double
#endif

#include "controlTools.h"

//----------------------------------------------------------------------------
//FAUST generated code
//----------------------------------------------------------------------------

<<includeIntrinsic>>

<<includeclass>>

// The driver of the programs wrapped in a region (Make.od). The timing of the run is
// given when the driver is compiled :
//  OD_SR   : the sampling rate given to the program (44100 by default)
//  OD_HOLD : the buttons stay pressed during OD_HOLD buffers (1 by default)
//  OD_RATE : the run is OD_RATE times longer, its impulse lasts OD_RATE samples, and one
//            sample out of OD_RATE is printed, the last one (1 by default)
// With the default values, it is impulsearch.cpp.

#ifndef OD_SR
#define OD_SR 44100
#endif
#ifndef OD_HOLD
#define OD_HOLD 1
#endif
#ifndef OD_RATE
#define OD_RATE 1
#endif

int main(int argc, char* argv[])
{
    int linenum = 0;
    int nbsamples = 60000;
    Timing timing;
    timing.fSR   = OD_SR;
    timing.fHold = OD_HOLD;
    timing.fRate = OD_RATE;
    
    // print general informations
    printHeader(new mydsp(), nbsamples);
    
    // linenum is incremented in runDSP and runPolyDSP
    runDSP(new mydsp(), argv[0], linenum, nbsamples/4, false, false, timing);
    runDSP(new mydsp(), argv[0], linenum, nbsamples/4, false, true, timing);
    runPolyDSP(new mydsp(), linenum, nbsamples/4, 4, timing);
    runPolyDSP(new mydsp(), linenum, nbsamples/4, 1, timing);
    
    return 0;
}
