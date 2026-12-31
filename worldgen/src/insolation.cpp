// Sunlight at the top of the atmosphere, averaged over the year.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "stages.h"

namespace worldgen {

namespace {
constexpr double kSolarConstantEarthWm2 = 1361.0;
constexpr int kOrbitSteps = 360;
constexpr int kLatitudeSteps = 1800;
}  // namespace

void build_insolation(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    const PlanetSpec& planet = spec.planet;
    const double solar_constant = kSolarConstantEarthWm2 * planet.star_luminosity_solar /
                                  (planet.solar_distance_au * planet.solar_distance_au);
    atlas.summary.solar_constant_wm2 = solar_constant;

    // Declination through a circular orbit.
    const double sin_tilt = std::sin(planet.axial_tilt_degrees * kPi / 180.0);
    std::vector<double> sin_declination(kOrbitSteps);
    for (int k = 0; k < kOrbitSteps; ++k)
        sin_declination[static_cast<std::size_t>(k)] =
            sin_tilt * std::sin(2.0 * kPi * (k + 0.5) / kOrbitSteps);

    // Sunlight depends on latitude alone, so it is worked out every tenth of a
    // degree and read off in between.
    std::vector<double> by_latitude(kLatitudeSteps + 1);
    for (int step = 0; step <= kLatitudeSteps; ++step) {
        const double latitude = (180.0 * step / kLatitudeSteps - 90.0) * kPi / 180.0;
        const double sin_lat = std::sin(latitude);
        const double cos_lat = std::max(0.0, std::cos(latitude));
        double sum = 0.0;
        for (const double sin_dec : sin_declination) {
            const double cos_dec = std::sqrt(1.0 - sin_dec * sin_dec);
            const double a = sin_lat * sin_dec;
            const double b = cos_lat * cos_dec;
            // Half the length of the day as an angle; 0 or pi in polar night and day.
            const double half_day = a >= b ? kPi : (a <= -b ? 0.0 : std::acos(-a / b));
            sum += half_day * a + b * std::sin(half_day);
        }
        by_latitude[static_cast<std::size_t>(step)] = solar_constant / kPi * sum / kOrbitSteps;
    }

    atlas.physical.insolation_wm2.resize(grid.size());
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const double at = (grid.latitude_deg[i] + 90.0) / 180.0 * kLatitudeSteps;
        const auto below = static_cast<std::size_t>(std::clamp(at, 0.0, kLatitudeSteps - 1.0));
        const double t = at - static_cast<double>(below);
        atlas.physical.insolation_wm2[i] =
            static_cast<float>(by_latitude[below] * (1.0 - t) + by_latitude[below + 1] * t);
    }
}

}  // namespace worldgen
