/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "clicks.h"

#include <algorithm>
#include <cmath>
#include <deque>

namespace clicks {

// The surroundings, seconds: from here
static const double kNearSeconds = 0.002;
// to there.
static const double kFarSeconds = 0.05;
// The jump under which nothing is heard (-100 dBFS).
static const double kFloor = 1e-5;
// The ratio from which there is a click (6 dB).
static const double kClick = 2.0;

size_t shortest(double sr)
{
    return static_cast<size_t>(round(2.0 * kFarSeconds * sr));
}

// The largest of x[i..i + n] for each i, what lies beyond the end being 0.
static std::vector<double> slidingMax(const std::vector<double>& x, size_t n)
{
    std::vector<double> largest(x.size());
    std::deque<size_t>  queue;  // the candidates, from the end of x
    for (size_t i = x.size(); i-- > 0;) {
        while (!queue.empty() && x[queue.back()] <= x[i]) {
            queue.pop_back();
        }
        queue.push_back(i);
        if (queue.front() >= i + n) {
            queue.pop_front();
        }
        largest[i] = x[queue.front()];
    }
    return largest;
}

std::vector<double> track(const Channels& channels, double sr)
{
    size_t near = std::max<size_t>(static_cast<size_t>(round(kNearSeconds * sr)), 2);
    size_t far  = std::max(static_cast<size_t>(round(kFarSeconds * sr)), near);

    std::vector<double> ratios(channels.empty() ? 0 : channels[0].size(), 0.0);
    for (const std::vector<double>& x : channels) {
        // as many zeros before the start as the surroundings reach
        std::vector<double> jumps(far + x.size(), 0.0);
        for (size_t n = 1; n + 1 < x.size(); n++) {
            jumps[far + n] = fabs(x[n + 1] - 2.0 * x[n] + x[n - 1]);
        }
        std::vector<double> around = slidingMax(jumps, far - near + 1);
        for (size_t n = 0; n < ratios.size(); n++) {
            double after = far + n + near < around.size() ? around[far + n + near] : 0.0;
            ratios[n]    = std::max(ratios[n], jumps[far + n] / std::max(std::max(around[n], after), kFloor));
        }
    }
    return ratios;
}

static double most(const double* ratios, size_t size)
{
    return size == 0 ? 0.0 : std::max(*std::max_element(ratios, ratios + size), 0.0);
}

double largest(const double* ratios, size_t size)
{
    return 20.0 * log10(most(ratios, size));
}

Optional<size_t> place(const double* ratios, size_t size)
{
    Optional<size_t> found;
    double           limit = most(ratios, size);
    if (limit >= kClick) {
        size_t k = 0;
        while (!(ratios[k] >= limit * (1.0 - 1e-6))) {
            k++;
        }
        found = k;
    }
    return found;
}

}  // namespace clicks
