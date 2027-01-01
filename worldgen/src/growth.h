#pragma once

#include <algorithm>
#include <cmath>

namespace worldgen {

// How far warmth and rain allow plants to grow, 0 to 1 each. Warmth as in
// Lieth's Miami model (1975); rain counts for more where less of it evaporates.
struct Growth {
    double warmth = 0.0, rain = 0.0;
    double both() const { return std::min(warmth, rain); }
};
inline Growth growth(double temperature_c, double precipitation_mm) {
    return {1.0 / (1.0 + std::exp(1.315 - 0.119 * temperature_c)),
            1.0 - std::exp(-precipitation_mm / (450.0 + 42.0 * std::max(0.0, temperature_c)))};
}

}  // namespace worldgen
