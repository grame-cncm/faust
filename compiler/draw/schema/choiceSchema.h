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

#ifndef __CHOICESCHEMA__
#define __CHOICESCHEMA__

#include "regionSchema.h"

/**
 * The demultiplexer of the inputs, or the multiplexer of the outputs, of oneof(p, q, C) : on
 * its wide side the wires of the n circuits of C, by groups beside the number of the circuit,
 * on its narrow side the wires of the circuit chosen. Its size depends on its own wires only :
 * the wires of the sequential composition join it to the circuits.
 */

class muxSchema : public regionSchema {
    static const double fLead;   // length of the wires of the narrow side
    static const double fBody;   // width of the trapezoid
    static const double fGroup;  // gap between the wires of two circuits, several per circuit

    unsigned int fCount;  // n
    unsigned int fWires;  // the wires of a circuit
    bool         fSplit;  // true for a demultiplexer

   public:
    friend muxSchema* makeMuxSchema(unsigned int n, unsigned int wires, bool split);

    virtual void place(double ox, double oy, int orientation);
    virtual void draw(device& dev);
    virtual void collectTraits(collector& c);

    // the middle of the side that receives the selector, once placed
    point command() const;

   private:
    muxSchema(unsigned int n, unsigned int wires, bool split);
    double wideV(unsigned int i) const;
    double narrowV(unsigned int i) const;
    double narrowTop() const;
    double bodyU() const;
};

muxSchema* makeMuxSchema(unsigned int n, unsigned int wires, bool split);

/**
 * The circuits of oneof(p, q, C), one above the other, separated by dashed lines
 */

class choiceSchema : public regionSchema {
    static const double fMargin;  // room above and below a circuit

    std::vector<schema*> fCircuits;

   public:
    friend schema* makeChoiceSchema(const std::vector<schema*>& circuits);

    virtual void place(double ox, double oy, int orientation);
    virtual void draw(device& dev);
    virtual void collectTraits(collector& c);

   private:
    choiceSchema(const std::vector<schema*>& circuits, unsigned int ins, unsigned int outs,
                 double width, double height);
};

#endif
