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

#include <algorithm>
#include <cmath>

#include "exception.hh"
#include "responseSchema.h"

using namespace std;

static const double kText    = 13;  // height of the line of text
static const double kPicture = 24;  // height of the picture
static const double kBorder  = 4;   // the block around the picture

schema* makeResponseSchema(unsigned int signals, const string& text, const string& color)
{
    return new responseSchema(signals, text, color);
}

responseSchema::responseSchema(unsigned int signals, const string& text, const string& color)
    : regionSchema(signals, signals, 2 * dHorz + max(80.0, double(text.size() + 2) * dLetter),
                   2 * dVert + max(kText + kPicture + kBorder, signals * dWire)),
      fText(text),
      fColor(color)
{
}

void responseSchema::place(double ox, double oy, int orientation)
{
    beginPlace(ox, oy, orientation);
    for (unsigned int i = 0; i < inputs(); i++) {
        const double v  = height() / 2 + (i - (inputs() - 1) / 2.0) * dWire;
        fInputPoint[i]  = at(0, v);
        fOutputPoint[i] = at(width(), v);
    }
    endPlace();
}

/**
 * The text and the picture are upright, whatever the orientation
 */
void responseSchema::draw(device& dev)
{
    faustassert(placed());
    const double w = width() - 2 * dHorz;
    const double h = height() - 2 * dVert;
    dev.rect(x() + dHorz, y() + dVert, w, h, fColor.c_str(), "");

    const double top = y() + (height() - kText - kPicture - kBorder) / 2;
    dev.text(x() + width() / 2, top + kText / 2, fText.c_str(), "");

    const double x1 = x() + dHorz + kBorder, x2 = x() + width() - dHorz - kBorder;
    const double y1 = top + kText, y2 = y1 + kPicture;
    dev.polygon({{x1, y1}, {x2, y1}, {x2, y2}, {x1, y2}}, "#FFFFFF");

    // an impulse response, that decreases
    const int    count = 32;
    const double axis  = (y1 + y2) / 2;
    const double left  = x1 + 3;
    const double step  = (x2 - x1 - 6) / count;
    dev.trait(left, axis, x2 - 3, axis);
    for (int i = 0; i < count; i++) {
        const double sign = (i % 2) ? -0.75 : 1;
        const double a    = sign * exp(-i / 9.0) * (0.6 + 0.4 * cos(1.9 * i));
        dev.trait(left + i * step, axis, left + i * step, axis - a * (kPicture / 2 - 1.5));
    }

    const point mark = at(dHorz, dVert);
    dev.markSens(mark.x, mark.y, orientation());
    for (unsigned int i = 0; i < inputs(); i++) {
        arrow(dev, dHorz, localV(inputPoint(i)));
    }
}

void responseSchema::collectTraits(collector& c)
{
    faustassert(placed());
    collectWires(c, dHorz, width() - dHorz);
}
