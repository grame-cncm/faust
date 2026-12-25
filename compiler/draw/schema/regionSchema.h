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

#ifndef __REGIONSCHEMA__
#define __REGIONSCHEMA__

#include <string>
#include <vector>

#include "schema.h"

#define regioncolor "#DFE6F0"

/**
 * The common part of the schemas drawn inside the frame of a clock region. They are described
 * in local coordinates (u, v) : u goes from the inputs to the outputs, v from the first wire to
 * the last one. A schema placed from right to left is turned by half a turn, its texts are not.
 */

class regionSchema : public schema {
   protected:
    std::vector<point> fInputPoint;   // input points
    std::vector<point> fOutputPoint;  // output points

    regionSchema(unsigned int ins, unsigned int outs, double width, double height);

    // the point of the drawing at the local coordinates (u, v), and v for a point of the drawing
    point  at(double u, double v) const;
    double localV(const point& p) const;

    // drawing in local coordinates
    void line(device& dev, double u1, double v1, double u2, double v2) const;
    void dashed(device& dev, double u1, double v1, double u2, double v2) const;
    void arrow(device& dev, double u, double v) const;
    void shape(device& dev, const std::vector<std::pair<double, double>>& uv,
               const char* color) const;
    void caption(device& dev, double u, double v, const std::string& text) const;
    // a bundle of n wires, a thick line with a slash and the number of wires
    void bundle(device& dev, double u1, double u2, double v, int n) const;

    // the straight wires of a block drawn between u1 and u2 : from the inputs to u1, from u2 to
    // the outputs
    void collectWires(collector& c, double u1, double u2) const;

   public:
    virtual point inputPoint(unsigned int i) const;
    virtual point outputPoint(unsigned int i) const;
};

#endif
