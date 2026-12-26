/******************* BEGIN dsp-module.cpp ****************/
/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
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
 Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.

 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************/

/*
 A DSP module: the code of a Faust program and the function that creates its instances, without
 any interface nor audio driver. It is linked with a host, an architecture file compiled once
 where faust/dsp/module-dsp.h takes the place of the program.

 The name of the class follows the option -cn: the module of an effect, compiled with
 '-cn effect', defines createeffect.
*/

#include <algorithm>
#include <cmath>

#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"

#ifdef SOUNDFILE
#include "faust/gui/Soundfile.h"
// The sound used in place of a file that cannot be read is a variable of the host
extern "C" Soundfile** faustDefaultSound();
#define defaultsound (*faustDefaultSound())
#endif

<<includeIntrinsic>>

// The host has a class of the same name: with two classes of the same name in a program, the
// linker keeps one version of each method, without any message
#define mydsp mydsp_module

<<includeclass>>

extern "C" dsp* createmydsp() { return new mydsp(); }

/******************* END dsp-module.cpp ****************/
