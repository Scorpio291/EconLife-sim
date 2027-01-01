#pragma once

#include <algorithm>
#include <cmath>

#include "vec3.h"

namespace worldgen {

// Sunlight at the top of the air, averaged over one day, as a share of the solar
// constant.
inline double daily_sunlight(double sin_latitude, double sin_declination) {
    const double a = sin_latitude * sin_declination;
    const double b = std::sqrt(std::max(
        0.0, (1.0 - sin_latitude * sin_latitude) * (1.0 - sin_declination * sin_declination)));
    // Half the length of the day as an angle; 0 or pi in polar night and day.
    const double half_day = a >= b ? kPi : (a <= -b ? 0.0 : std::acos(-a / b));
    return (half_day * a + b * std::sin(half_day)) / kPi;
}

}  // namespace worldgen
