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

#pragma once

#include <cstddef>
#include <utility>
#include <vector>

/**
 * A clock, as an algebra receives it.
 *
 * A clock has a parent and a cadence : the number of its instants that take place
 * during each instant of its parent. Its structure does not depend on the
 * interpretation, it is always a parent and a cadence ; what varies with T is the
 * representation of the cadence, a signal. The root clock is its own parent, and its
 * cadence is 1 ; every clock reaches it in a finite number of steps.
 *
 * A Clock<T> is therefore the list of the cadences met from the clock up to the root
 * clock, each one already interpreted in T. It is not a T : the operations that count
 * time receive it beside their operands, and an algebra never has to invent the nature
 * or the interval of a clock.
 */
template <typename T>
class Clock {
    std::vector<T>   fCadences;     ///< from this clock up to the root clock, excluded
    std::vector<int> fOccurrences;  ///< the occurrence of each of these clocks, 0 for none

   public:
    /// The root clock
    Clock() = default;

    /// The clock whose cadences, from itself up to the root clock, are given, with their
    /// occurrences (none when they are not given). The occurrence of a clock names the place
    /// that it is the clock of, the application of a region to its inputs : two regions of
    /// the same parent and of the same cadence have the same instants, and two clocks. It is
    /// not interpreted : every algebra carries it as it is.
    explicit Clock(std::vector<T> cadences, std::vector<int> occurrences = {})
        : fCadences(std::move(cadences)), fOccurrences(std::move(occurrences))
    {
        fOccurrences.resize(fCadences.size(), 0);
    }

    /// The clock of parent p, of cadence r and of occurrence o. A cadence that is the constant
    /// 1 gives p itself : this law is applied where the cadences are known, on the trees.
    static Clock derive(const Clock& p, const T& r, int o = 0)
    {
        std::vector<T> cadences;
        cadences.reserve(p.fCadences.size() + 1);
        cadences.push_back(r);
        cadences.insert(cadences.end(), p.fCadences.begin(), p.fCadences.end());
        std::vector<int> occurrences;
        occurrences.reserve(p.fOccurrences.size() + 1);
        occurrences.push_back(o);
        occurrences.insert(occurrences.end(), p.fOccurrences.begin(), p.fOccurrences.end());
        return Clock(std::move(cadences), std::move(occurrences));
    }

    bool isRoot() const { return fCadences.empty(); }

    /// The number of steps up to the root clock
    std::size_t depth() const { return fCadences.size(); }

    /// The cadence of a clock that is not the root clock (whose cadence is 1)
    const T& cadence() const { return fCadences.front(); }

    /// The parent ; the root clock is its own parent
    Clock parent() const
    {
        if (isRoot()) {
            return *this;
        }
        return Clock(std::vector<T>(fCadences.begin() + 1, fCadences.end()),
                     std::vector<int>(fOccurrences.begin() + 1, fOccurrences.end()));
    }

    /// The cadences, from this clock up to the root clock, excluded
    const std::vector<T>& cadences() const { return fCadences; }

    /// The occurrences, in the order of the cadences
    const std::vector<int>& occurrences() const { return fOccurrences; }
};
