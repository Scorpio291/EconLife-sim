#pragma once

// The climate by month, as the stages that build it pass it on. Months count from
// midwinter in the north. Nothing here is stored in the atlas as it stands.

#include <array>
#include <cstdint>
#include <vector>

#include "grid.h"
#include "worldgen/world_spec.h"

namespace worldgen {

inline constexpr int kMonths = 12;
// Yearly sums are for Earth's year everywhere, so that planets can be compared.
inline constexpr double kDaysPerMonth = 365.25 / kMonths;
using Monthly = std::array<std::vector<float>, kMonths>;

// The ground as the air meets it.
struct Ground {
    std::vector<double> height_km;  // 0 on the sea
    std::vector<uint8_t> ocean;
};

// Warmth as it would be at sea level, by month, and what carries it about.
struct Seasons {
    Monthly sunlight_wm2;
    Monthly sea_level_c;
    Monthly east_ms, north_ms;   // wind near the ground
    Monthly storms;              // 0 to 1: how far passing storms, not steady wind, rule
    std::vector<float> current;  // K that ocean currents add to the yearly mean
    // Next to Earth: how well a storm mixes the air, its weight, and the sunlight.
    double storms_mix = 1.0, air_bar = 1.0, sunlight = 1.0;
    double month_days = kDaysPerMonth;  // a twelfth of the planet's own year
};
// Takes the yearly sunlight of each cell, the planet's yearly mean warmth, and how far the
// ground falls short of what plants would drink (0 to 1), which may be empty.
Seasons build_seasons(const WorldSpec& spec, const Grid& grid, const Ground& ground,
                      const std::vector<float>& insolation_wm2, double solar_constant_wm2,
                      double mean_c, double lapse_k_per_km, const Monthly& dry);

// Rain and snow, and what becomes of it on the ground, in mm a day.
struct Moisture {
    Monthly vapour_mm;  // in the column of air
    Monthly rain;
    Monthly thirst;                       // what would evaporate if the ground were always wet
    Monthly runoff;                       // leaves the cell, snowmelt included
    Monthly dry;                          // share of that thirst left unquenched
    std::vector<float> soil_mm, snow_mm;  // at the end of the last month
    double sea_gives = 1.0;               // vapour, next to what wind and warmth alone would
};
Monthly at_ground(const Monthly& sea_level, const Ground& ground, double lapse_k_per_km);
// Follows the air for `years`, sweeping each month that many times. Starts from
// `water`, or from scratch where that is empty.
void carry_water(const Grid& grid, const Ground& ground, const Seasons& seasons,
                 const Monthly& temperature_c, int years, int sweeps, Moisture& water);

// Warmth, wind and rain decide how dry the ground is, and dry ground is warmer, which
// changes all three. So they are worked out twice. `water` starts empty.
Seasons settle_air(const WorldSpec& spec, const Grid& grid, const Ground& ground,
                   const std::vector<float>& insolation_wm2, double solar_constant_wm2,
                   double mean_c, double lapse_k_per_km, Moisture& water);

// The climate at every cell. Rain and runoff in mm a day.
struct Climate {
    Monthly temperature_c;
    Monthly rain;
    Monthly runoff;
    Monthly thirst;
    std::vector<float> wind_ms;  // yearly mean speed near the ground, gusts included
    double month_days = kDaysPerMonth;
};

}  // namespace worldgen
