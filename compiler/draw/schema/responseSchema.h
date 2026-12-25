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

#ifndef __RESPONSESCHEMA__
#define __RESPONSESCHEMA__

#include <string>

#include "regionSchema.h"

/**
 * convolve(label, N, M), a block with the picture of an impulse response. The picture is
 * always the same : the responses are given by the architecture at run time.
 */

class responseSchema : public regionSchema {
    std::string fText;
    std::string fColor;

   public:
    friend schema* makeResponseSchema(unsigned int signals, const std::string& text,
                                      const std::string& color);

    virtual void place(double ox, double oy, int orientation);
    virtual void draw(device& dev);
    virtual void collectTraits(collector& c);

   private:
    responseSchema(unsigned int signals, const std::string& text, const std::string& color);
};

#endif
