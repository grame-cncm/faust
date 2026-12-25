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

#include "regionSchema.h"
#include "exception.hh"

using namespace std;

regionSchema::regionSchema(unsigned int ins, unsigned int outs, double width, double height)
    : schema(ins, outs, width, height),
      fInputPoint(ins, point(0, 0)),
      fOutputPoint(outs, point(0, 0))
{
}

point regionSchema::at(double u, double v) const
{
    return (orientation() == kLeftRight) ? point(x() + u, y() + v)
                                         : point(x() + width() - u, y() + height() - v);
}

double regionSchema::localV(const point& p) const
{
    return (orientation() == kLeftRight) ? p.y - y() : y() + height() - p.y;
}

point regionSchema::inputPoint(unsigned int i) const
{
    faustassert(placed());
    faustassert(i < inputs());
    return fInputPoint[i];
}

point regionSchema::outputPoint(unsigned int i) const
{
    faustassert(placed());
    faustassert(i < outputs());
    return fOutputPoint[i];
}

void regionSchema::line(device& dev, double u1, double v1, double u2, double v2) const
{
    const point p = at(u1, v1);
    const point q = at(u2, v2);
    dev.trait(p.x, p.y, q.x, q.y);
}

void regionSchema::dashed(device& dev, double u1, double v1, double u2, double v2) const
{
    const point p = at(u1, v1);
    const point q = at(u2, v2);
    dev.dasharray(p.x, p.y, q.x, q.y);
}

void regionSchema::arrow(device& dev, double u, double v) const
{
    const point p = at(u, v);
    dev.fleche(p.x, p.y, 0, orientation());
}

void regionSchema::shape(device& dev, const vector<pair<double, double>>& uv,
                         const char* color) const
{
    vector<pair<double, double>> points;
    for (const auto& a : uv) {
        const point p = at(a.first, a.second);
        points.push_back(make_pair(p.x, p.y));
    }
    dev.polygon(points, color);
}

void regionSchema::caption(device& dev, double u, double v, const string& text) const
{
    const point p = at(u, v);
    dev.caption(p.x, p.y, text.c_str());
}

void regionSchema::bundle(device& dev, double u1, double u2, double v, int n) const
{
    const point p = at(u1, v);
    const point q = at(u2, v);
    const point m = at((u1 + u2) / 2, v);
    dev.thick(p.x, p.y, q.x, q.y);
    dev.trait(m.x - 2, m.y + 3.5, m.x + 2, m.y - 3.5);
    dev.caption(m.x, m.y - 7.5, to_string(n).c_str());
}

void regionSchema::collectWires(collector& c, double u1, double u2) const
{
    for (const point& p : fInputPoint) {
        const point q = at(u1, localV(p));
        c.addInput(q);
        c.addTrait(trait(p, q));
    }
    for (const point& q : fOutputPoint) {
        const point p = at(u2, localV(q));
        c.addOutput(p);
        c.addTrait(trait(p, q));
    }
}
