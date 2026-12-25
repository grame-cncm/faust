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

#include "choiceSchema.h"
#include "exception.hh"

using namespace std;

//------------------------- the multiplexers ---------------------------

const double muxSchema::fLead(14);
const double muxSchema::fBody(18);
const double muxSchema::fGroup(4);

muxSchema* makeMuxSchema(unsigned int n, unsigned int wires, bool split)
{
    return new muxSchema(n, wires, split);
}

muxSchema::muxSchema(unsigned int n, unsigned int wires, bool split)
    : regionSchema(split ? wires : n * wires, split ? n * wires : wires, fLead + fBody + dHorz,
                   n * wires * dWire + ((wires > 1) ? (n - 1) * fGroup : 0) + 4 * dVert),
      fCount(n),
      fWires(wires),
      fSplit(split)
{
}

double muxSchema::wideV(unsigned int i) const
{
    return 2 * dVert + (i + 0.5) * dWire + ((fWires > 1) ? (i / fWires) * fGroup : 0);
}

double muxSchema::narrowV(unsigned int i) const
{
    return height() / 2 + (i - (fWires - 1) / 2.0) * dWire;
}

double muxSchema::narrowTop() const
{
    return height() / 2 - max(fWires * dWire / 2, height() / 4 - dVert / 2);
}

double muxSchema::bodyU() const
{
    return fSplit ? fLead : dHorz;
}

point muxSchema::command() const
{
    faustassert(placed());
    return at(bodyU() + fBody / 2, (dVert + narrowTop()) / 2);
}

void muxSchema::place(double ox, double oy, int orientation)
{
    beginPlace(ox, oy, orientation);
    for (unsigned int i = 0; i < inputs(); i++) {
        fInputPoint[i] = at(0, fSplit ? narrowV(i) : wideV(i));
    }
    for (unsigned int i = 0; i < outputs(); i++) {
        fOutputPoint[i] = at(width(), fSplit ? wideV(i) : narrowV(i));
    }
    endPlace();
}

void muxSchema::draw(device& dev)
{
    faustassert(placed());
    const double H  = height();
    const double u1 = bodyU(), u2 = u1 + fBody;
    const double v1 = fSplit ? narrowTop() : dVert, v2 = fSplit ? dVert : narrowTop();
    shape(dev, {{u1, v1}, {u2, v2}, {u2, H - v2}, {u1, H - v1}}, regioncolor);
    for (unsigned int i = 0; i < fCount; i++) {
        const double v = (wideV(i * fWires) + wideV((i + 1) * fWires - 1)) / 2;
        caption(dev, fSplit ? u2 - 5 : u1 + 5, v, to_string(i));
    }
    for (unsigned int i = 0; i < inputs(); i++) {
        arrow(dev, u1, localV(inputPoint(i)));
    }
}

void muxSchema::collectTraits(collector& c)
{
    faustassert(placed());
    collectWires(c, bodyU(), bodyU() + fBody);
}

//--------------------------- the circuits -----------------------------

const double choiceSchema::fMargin(4);

schema* makeChoiceSchema(const vector<schema*>& circuits)
{
    unsigned int ins = 0, outs = 0;
    double       width = 4 * dWire, height = 0;  // wide enough for the dashed lines
    for (schema* s : circuits) {
        ins += s->inputs();
        outs += s->outputs();
        width = max(width, s->width());
        height += s->height() + 2 * choiceSchema::fMargin;
    }
    vector<schema*> same;
    for (schema* s : circuits) {
        same.push_back(makeEnlargedSchema(s, width));
    }
    return new choiceSchema(same, ins, outs, width, height);
}

choiceSchema::choiceSchema(const vector<schema*>& circuits, unsigned int ins, unsigned int outs,
                           double width, double height)
    : regionSchema(ins, outs, width, height), fCircuits(circuits)
{
}

void choiceSchema::place(double ox, double oy, int orientation)
{
    beginPlace(ox, oy, orientation);
    double       v  = 0;
    unsigned int in = 0, out = 0;
    for (schema* s : fCircuits) {
        const double top = v + fMargin;
        s->place(ox,
                 (orientation == kLeftRight) ? oy + top : oy + height() - top - s->height(),
                 orientation);
        for (unsigned int i = 0; i < s->inputs(); i++) {
            fInputPoint[in++] = s->inputPoint(i);
        }
        for (unsigned int i = 0; i < s->outputs(); i++) {
            fOutputPoint[out++] = s->outputPoint(i);
        }
        v = top + s->height() + fMargin;
    }
    endPlace();
}

void choiceSchema::draw(device& dev)
{
    faustassert(placed());
    double v = 0;
    for (schema* s : fCircuits) {
        s->draw(dev);
        if (v > 0) {
            // short of the vertical wires that surround the circuits
            dashed(dev, 4, v, width() - 4, v);
        }
        v += s->height() + 2 * fMargin;
    }
}

void choiceSchema::collectTraits(collector& c)
{
    faustassert(placed());
    for (schema* s : fCircuits) {
        s->collectTraits(c);
    }
}
