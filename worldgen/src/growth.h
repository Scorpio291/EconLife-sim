#pragma once

#include <algorithm>
#include <cmath>

namespace worldgen {

// It gets this much colder with each km of height, at Earth's gravity. Ground cools
// less than free air (6.5), because the sun warms high ground too. Fitted to ERA5.
inline constexpr double kLapseKPerKm = 4.5;

// The warmth that plants feel: they sleep through the winter, so summer counts for
// more than the yearly mean. Equal to it where all months are alike; 4 C is the
// edge of the trees in Siberia as in the Alps.
inline double growing_warmth(double yearly_c, double warmest_month_c) {
    return 0.45 * yearly_c + 0.55 * warmest_month_c - 2.0;
}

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
