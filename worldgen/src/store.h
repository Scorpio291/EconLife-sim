#pragma once

// Water held back on its way: groundwater, and lakes that fill to the brim and spill.

#include <algorithm>
#include <array>
#include <cmath>

#include "climate.h"

namespace worldgen {

using Year = std::array<double, kMonths>;

// Passes a year that repeats through a store that empties at a rate of its contents, in
// `months` on average. A month may take more than it brings. The store then falls below its
// brim and lets nothing out until it is full again. What comes out in a year is what goes
// in, or nothing if the year takes more than it brings.
inline void pass_store(Year& flow, double months) {
    double sum = 0.0;
    for (const double in : flow)
        sum += in;
    if (sum <= 0.0) {
        flow = {};
        return;
    }
    // Beyond a million months what comes out is level to a hundredth of a per mille, and the
    // share that leaves in a month would soon be lost to rounding.
    const double kept = months > 0.0 ? std::exp(-1.0 / std::min(months, 1.0e6)) : 0.0;

    // The contents that a year brings back to where they were. A year's change is concave
    // and piecewise linear in them, so Newton's method lands on it in a few steps, starting
    // with a store that never falls below its brim.
    double start = 0.0;
    for (const double in : flow)
        start = kept * (start + in);
    start /= 1.0 - std::pow(kept, kMonths);
    for (int step = 0; step <= kMonths; ++step) {
        double held = start, slope = 1.0;
        for (const double in : flow) {
            held += in;
            if (held > 0.0) {
                held *= kept;
                slope *= kept;
            }
        }
        if (slope >= 1.0)
            break;
        const double change = (held - start) / (1.0 - slope);
        start += change;
        if (std::abs(change) <= 1e-12 * sum)
            break;
    }
    for (double& q : flow) {
        start += q;
        q = start > 0.0 ? (1.0 - kept) * start : 0.0;
        start -= q;
    }
}

}  // namespace worldgen
