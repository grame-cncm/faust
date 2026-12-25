/************************************************************************
 ************************************************************************
    FAUST compiler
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
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#ifndef __SPECTRUMSCHEMA__
#define __SPECTRUMSCHEMA__

#include "frameSchema.h"

/**
 * The inside of spectral(N, R, d, P) : each input goes through a window and an FFT, a bundle
 * takes its N + 2 values to P, a block drawn in its own file. Each output comes from an IFFT
 * and a window, and adds R overlapping frames, a bundle of R before the addition ; without
 * overlap (R = 1) there is no addition.
 */

class spectrumSchema : public wideFrameSchema {
    unsigned int fOverlap;  // R

    void drawWindow(device& dev, double u, double v) const;

   protected:
    virtual void drawEntry(device& dev, double u, double v) const;
    virtual void drawExit(device& dev, double u, double v) const;

   public:
    friend schema* makeSpectrumSchema(unsigned int n, unsigned int m, unsigned int size,
                                      unsigned int overlap, const std::string& name,
                                      const std::string& color, const std::string& link);

   private:
    spectrumSchema(unsigned int n, unsigned int m, unsigned int size, unsigned int overlap,
                   const std::string& name, const std::string& color, const std::string& link);
};

#endif
