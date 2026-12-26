/************************** BEGIN module-dsp.h *****************************
FAUST Architecture File
Copyright (C) 2026 GRAME, Centre National de Creation Musicale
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
***************************************************************************/

#ifndef __module_dsp__
#define __module_dsp__

#include "faust/dsp/dsp.h"

/**
 * The classes that an architecture file uses in place of the ones of the Faust program, when it
 * is compiled once as a host. The program is a module, produced by the architecture file
 * dsp-module.cpp, and linked with the host.
 *
 * The module and the host are compiled with the same headers and the same FAUSTFLOAT.
 */

extern "C" ::dsp* createmydsp();

class mydsp : public decorator_dsp {

    private:

        mydsp(::dsp* dsp):decorator_dsp(dsp) {}

    public:

        mydsp():decorator_dsp(createmydsp()) {}
        virtual mydsp* clone() override { return new mydsp(fDSP->clone()); }

};

// The effect after the voices of a polyphonic program
#ifdef POLY2

extern "C" ::dsp* createeffect();

class effect : public decorator_dsp {

    private:

        effect(::dsp* dsp):decorator_dsp(dsp) {}

    public:

        effect():decorator_dsp(createeffect()) {}
        virtual effect* clone() override { return new effect(fDSP->clone()); }

};

#endif

// 'defaultsound' is a variable of each compilation unit (see SoundUI.h): the module uses this one
#ifdef SOUNDFILE
extern "C" Soundfile** faustDefaultSound() { return &defaultsound; }
#endif

#endif
/************************** END module-dsp.h **************************/
