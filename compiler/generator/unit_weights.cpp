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

#include "unit_weights.hh"
#include "exception.hh"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace {

#include "unit_weights_table.hh"

const int kRows = int(sizeof(kUnitWeightRows) / sizeof(kUnitWeightRows[0]));

int log2i(int x)
{
    int l = 0;
    while ((1 << (l + 1)) <= x) {
        l++;
    }
    return l;
}

// the distance of two powers of 2 on a logarithmic scale
int logDistance(int a, int b)
{
    return std::abs(log2i(a) - log2i(b));
}

}  // namespace

int UnitWeights::unit(Kind kind, int size, int Q)
{
    // the size : the nearest one of the kind with the same form, then the span among its rows
    int best = -1;
    for (int i = 0; i < kRows; i++) {
        const int s = kUnitWeightRows[i][1];
        if (kUnitWeightRows[i][0] != kind || (log2i(s) & 1) != (log2i(size) & 1)) {
            continue;
        }
        if (best < 0 || logDistance(s, size) < logDistance(best, size)) {
            best = s;
        }
    }
    faustassert(best > 0);
    int row = -1;
    for (int i = 0; i < kRows; i++) {
        if (kUnitWeightRows[i][0] != kind || kUnitWeightRows[i][1] != best) {
            continue;
        }
        const int q = kUnitWeightRows[i][2];
        if (row < 0 || logDistance(q == 0 ? 1 : q, Q < 1 ? 1 : Q) <
                           logDistance(kUnitWeightRows[row][2] == 0 ? 1 : kUnitWeightRows[row][2], Q < 1 ? 1 : Q)) {
            row = i;
        }
    }
    faustassert(row >= 0);
    return kUnitWeightRows[row][3];
}

int UnitWeights::function(const std::string& name)
{
    // the name, then the name of the double version of a float or long double one (tanhf, tanhl)
    std::vector<int> calls;
    for (const std::string& n : {name, name.substr(0, name.empty() ? 0 : name.size() - 1)}) {
        for (const FunctionWeight& f : kFunctionWeights) {
            if (n == f.name) {
                return f.tenths;
            }
        }
        if (name.empty() || (name.back() != 'f' && name.back() != 'l')) {
            break;
        }
    }
    for (const FunctionWeight& f : kFunctionWeights) {
        calls.push_back(f.tenths);
    }
    std::sort(calls.begin(), calls.end());
    return calls[calls.size() / 2];
}

int UnitWeights::place(const PlaceOps& ops)
{
    const int access  = ops.access * kPlaceAccess;
    const int arith   = ops.arith * kPlaceArith;
    const int divider = ops.div * kPlaceDiv + ops.sqrt * kPlaceSqrt;
    return std::max(1, (std::max(access, std::max(arith, divider)) + ops.calls + 5) / 10);
}

UnitWeights::SampleCosts UnitWeights::samples()
{
    return {kSampleHead, kSampleHeadFixed, kSampleDirect, kSampleSegment, kSamplePart};
}
