/************************************************************************
 ************************************************************************
 FAUST compiler
    Copyright (C) 2003-2018 GRAME, Centre National de Creation Musicale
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

#ifndef STATEMENT_H
#define STATEMENT_H

#include <string>

// Implements a code statement with an optional condition.
//
// The condition may be a path of blocks, from the outermost to the innermost, separated by
// kBlockSeparator : the statement is printed in these blocks, nested. A block is a test,
// printed 'if (test) {', or the header of a loop, that starts with "for " and is printed as
// it is. Two statements that follow each other share the blocks their paths have in common.
//
// A selection of circuits is two blocks : "switch n (s)", s being an integer that has n possible
// values, then "case i" for each of them. When its n cases follow each other in one piece the last one is printed as the
// default, or as the 'else' of an 'if' when n is 2 : the C++ compiler knows that one of them is
// executed. In several pieces every case is printed with its number.
//
// A selector that does not change in the loop, a control, is marked : "switch n (s) held k", k
// being the number of the selector. The loop is then printed once for each case, inside the switch,
// when the statements outside the selection are few (Loop::printoneln).

const char kBlockSeparator = '\x1f';

class Statement {
   private:
    const bool        fHasCondition;
    const std::string fCondition;
    const std::string fCode;

   public:
    Statement(const std::string& condition, const std::string& code)
        : fHasCondition(true), fCondition(condition), fCode(code)
    {
    }

    bool               hasCondition() { return fHasCondition; }
    bool               hasCondition(const std::string& cond) { return (fCondition == cond); }
    const std::string& condition() const { return fCondition; }
    const std::string& code() const { return fCode; }
};

#endif  // STATEMENT_H
