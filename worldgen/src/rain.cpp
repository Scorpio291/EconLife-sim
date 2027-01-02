// Rain: water evaporates, travels with the wind, falls where the air is full or
// must rise, and evaporates again from the ground or runs off.

#include <algorithm>
#include <cmath>

#include "balance.h"
#include "climate.h"

namespace worldgen {

namespace {

// Numbers without a source here are fitted together: the model ran on Earth's own map and
// was compared with the ERA5 reanalysis, 1990 to 2019, month by month. See README.md.

// Water that a column of air holds when full, in mm.
constexpr double kColumnAtFreezingMm = 8.6;
constexpr double kColumnGrowthPerK = 0.065;
constexpr double kMoistureHeightKm = 2.3;  // most vapour lies below this

// Share of a full column that rains out in a day, by how full the air is: in
// steady air, as in the tropics, and in belts of storms. ERA5's own months follow these
// powers. By day the sun warms land until showers rise from air that is not full yet:
// at 0.7 of a full column, tropical land gets 1.5 times the rain of the sea.
constexpr double kSteadyRain = 0.109;  // times fullness to the 5th over sea, the 4th over land
constexpr double kStormRain = 0.776;   // times fullness to the 2.5th
// Evaporation from the sea: mm a day for each mm of a full
// column and m/s of wind.
constexpr double kSeaGives = 0.0191;
constexpr double kSeaReach = 1.62;
// All the rain of a planet: see yearly_rain_mm. The model gives Earth's map, at this warmth,
// this much.
constexpr double kYearlyRainMm = 1161.0, kRainAtC = 15.0;
constexpr double kBreeze = 5.67, kStormWind = 5.9;  // m/s on top of the mean wind

constexpr double kMoistWind = 1.57;      // where the vapour is, against near the ground
constexpr double kAloft = 0.183;         // of the air that winds gather leaves again higher up
constexpr double kSteadyMixing = 2.3e6;  // m2/s
constexpr double kStormMixing = 2.0e6;   // added by storms
constexpr double kClimbs = 0.551;        // of the air that meets a slope; the rest goes round

// Soil and snow as in the HBV runoff model (Bergstrom 1976).
constexpr double kSoilHoldsMm = 130.0;
constexpr double kThirst = 1.0;       // as published
constexpr double kPlantsReach = 0.7;  // of that: above it plants drink all they want
constexpr double kMeltMmPerK = 3.0;   // a day
constexpr double kWeatherK = 3.0;     // days differ from their month by about this
constexpr double kIceMm = 2000.0;     // snow deeper than this flows away as ice
constexpr int kRoundsOfAir = 2;
constexpr int kSweeps = 4;
constexpr int kSteps = 6;  // in a month

double column_mm(double temperature_c) {
    return kColumnAtFreezingMm *
           std::exp(kColumnGrowthPerK * std::clamp(temperature_c, -60.0, 45.0));
}

// Of the heat that wet ground gives the air, the share that goes as vapour (Priestley and
// Taylor 1972, without their constant). Little in the cold, and less in thick air, which
// carries off more heat of its own.
double as_vapour(double temperature_c, double air_bar) {
    const double over = 237.3 + temperature_c;
    const double full_hpa = 6.108 * std::exp(17.27 * temperature_c / over);
    const double steeper = full_hpa * 17.27 * 237.3 / (over * over);  // hPa for each K
    return steeper / (steeper + 0.665 * air_bar);                     // Allen and others 1998
}

// The sun sets how much heat the ground has to give, and that and its warmth how much water
// that heat lifts, whatever the winds: where they would lift more, the air over the sea grows
// damp and takes up less.
double yearly_rain_mm(double temperature_c, double air_bar, double sunlight) {
    return kYearlyRainMm * sunlight * as_vapour(temperature_c, air_bar) / as_vapour(kRainAtC, 1.0);
}

// Potential evaporation from sunlight and warmth alone: Oudin and others (2005).
double thirst_mm_day(double sunlight_wm2, double temperature_c) {
    const double mm_of_light = sunlight_wm2 * 86400.0 / ((2.501 - 0.002361 * temperature_c) * 1e6);
    return kThirst * std::max(0.0, mm_of_light * (temperature_c + 5.0) / 100.0);
}

// Share of their thirst that plants can quench.
double drinks(double soil_mm) {
    return std::min(1.0, soil_mm / (kPlantsReach * kSoilHoldsMm));
}

struct Pull {
    float in;   // per day, of the neighbour's column
    float out;  // per day, of this column
};

}  // namespace

void carry_water(const Grid& grid, const Ground& ground, const Seasons& seasons,
                 const Monthly& temperature_c, int years, int sweeps, Moisture& water) {
    const std::size_t n = grid.size();
    const double step_m = grid.spacing_km * 1000.0;
    const double side = (2.0 / 3.0) * 86400.0 / step_m;  // edge over area, times a day
    if (water.soil_mm.empty()) {
        water.soil_mm.assign(n, static_cast<float>(0.5 * kSoilHoldsMm));
        // Ice has long since gathered where no month melts it.
        water.snow_mm.assign(n, static_cast<float>(kIceMm));
        for (const std::vector<float>& month : temperature_c)
            for (std::size_t i = 0; i < n; ++i)
                if (month[i] > 0.0f)
                    water.snow_mm[i] = 0.0f;
    }
    std::vector<float> link_x(grid.neighbor.size()), link_y(grid.neighbor.size());
    std::vector<uint32_t> back(grid.neighbor.size());
    for (uint32_t i = 0; i < n; ++i) {
        const Vec3& at = grid.center[i];
        const double c = std::max(1e-9, std::hypot(at.x, at.y));
        const Vec3 east{-at.y / c, at.x / c, 0.0};
        const Vec3 north = cross(at, east);
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const uint32_t j = grid.neighbor[e];
            const Vec3 line = grid.center[j] - at;
            const double x = dot(line, east), y = dot(line, north), len = std::hypot(x, y);
            link_x[e] = static_cast<float>(x / len);
            link_y[e] = static_cast<float>(y / len);
            uint32_t b = grid.first_neighbor[j];
            while (grid.neighbor[b] != i)
                ++b;
            back[e] = b;
        }
    }
    Balance<double> missing(grid);
    std::vector<Pull> pull(grid.neighbor.size());
    std::vector<float> full(n), leaves(n), gives(n);
    double fell = 0.0, warmth = 0.0, weight = 0.0;  // in the year so far
    for (int turn = 0; turn < years * kMonths; ++turn) {
        const auto m = static_cast<std::size_t>(turn % kMonths);
        const auto before = (m + kMonths - 1) % kMonths;
        const std::vector<float>& t = temperature_c[m];
        const std::vector<float>& storms = seasons.storms[m];
        for (std::size_t i = 0; i < n; ++i)
            full[i] = static_cast<float>(column_mm(static_cast<double>(t[i])));
        std::vector<float>& vapour = water.vapour_mm[m];
        if (vapour.empty()) {
            vapour = water.vapour_mm[before];
            if (vapour.empty()) {
                vapour = full;
                for (float& v : vapour)
                    v *= 0.7f;
            }
        }
        const std::vector<float>& east = seasons.east_ms[m];
        const std::vector<float>& north = seasons.north_ms[m];
        water.thirst[m].resize(n);
        water.rain[m].assign(n, 0.0f);
        water.runoff[m].assign(n, 0.0f);
        water.dry[m].assign(n, 0.0f);

        // What crosses each side of a cell in a day, seen from both.
        const auto across = [&](uint32_t i, uint32_t e) {  // m/s outwards
            return kMoistWind * static_cast<double>(east[i] * link_x[e] + north[i] * link_y[e]);
        };
        for (uint32_t i = 0; i < n; ++i) {
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
                const uint32_t j = grid.neighbor[e];
                const double wind = 0.5 * (across(i, e) - across(j, back[e]));
                const double up = ground.height_km[j] - ground.height_km[i];
                const double above_up = std::exp(-std::max(0.0, up) / kMoistureHeightKm);
                const double above_down = std::exp(-std::max(0.0, -up) / kMoistureHeightKm);
                const double mixing =
                    (kSteadyMixing + kStormMixing * seasons.storms_mix * 0.5 *
                                         static_cast<double>(storms[i] + storms[j])) /
                    step_m;
                pull[e].out = static_cast<float>(
                    side * (std::max(0.0, wind) * (kClimbs + (1.0 - kClimbs) * above_up) +
                            mixing * (kClimbs + (1.0 - kClimbs) * above_up)));
                pull[e].in = static_cast<float>(
                    side * (std::max(0.0, -wind) * (kClimbs + (1.0 - kClimbs) * above_down) +
                            mixing * (kClimbs + (1.0 - kClimbs) * above_down)));
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            double out = 0.0, gathers = 0.0;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
                out += static_cast<double>(pull[e].out);
                gathers += 0.5 * side * (across(grid.neighbor[e], back[e]) - across(i, e));
            }
            leaves[i] = static_cast<float>(std::max(0.0, out + kAloft * gathers));
            const double thirst = thirst_mm_day(static_cast<double>(seasons.sunlight_wm2[m][i]),
                                                static_cast<double>(t[i]));
            water.thirst[m][i] = static_cast<float>(thirst);
            if (ground.ocean[i] == 0)
                gives[i] =
                    static_cast<float>(thirst * drinks(static_cast<double>(water.soil_mm[i])));
            else
                gives[i] = static_cast<float>(
                    water.sea_gives * kSeaGives * static_cast<double>(full[i]) *
                    (kBreeze + kStormWind * static_cast<double>(storms[i]) +
                     std::hypot(static_cast<double>(east[i]), static_cast<double>(north[i]))));
        }
        const auto falls = [&](std::size_t i, double fullness) {
            const double storm = static_cast<double>(storms[i]);
            const double square = fullness * fullness;
            const double showers = ground.ocean[i] != 0 ? fullness : 1.0;
            return (1.0 - storm) * kSteadyRain * square * square * showers +
                   storm * kStormRain * square * std::sqrt(fullness);
        };
        // Share of a full column that leaves cell i in a day, and how that grows with x.
        const auto losses = [&](std::size_t i, double x) {
            const double rain = falls(i, x);
            const double out =
                static_cast<double>(leaves[i]) +
                (ground.ocean[i] != 0 ? static_cast<double>(gives[i] / full[i]) : 0.0);
            return std::pair(out * x + rain,
                             out + (rain - falls(i, 0.98 * x)) / (0.02 * std::max(1e-6, x)));
        };
        const auto comes_in = [&](std::size_t i) {  // mm a day
            double in = static_cast<double>(gives[i]) * (ground.ocean[i] != 0 ? kSeaReach : 1.0);
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                in += static_cast<double>(pull[e].in * vapour[grid.neighbor[e]]);
            return in;
        };
        for (int sweep = 0; sweep < sweeps; ++sweep) {
            if (sweep % 2 == 0) {
                // What is missing over whole oceans and continents (Newton's method).
                for (std::size_t i = 0; i < n; ++i) {
                    const auto f = static_cast<double>(full[i]);
                    const auto [lost, steep] = losses(i, static_cast<double>(vapour[i]) / f);
                    missing.gain[i] = comes_in(i) - lost * f;
                    missing.loss[i] = steep;
                    for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
                        missing.pull[e] = static_cast<double>(pull[e].in);
                        missing.loss[i] -= missing.pull[e];
                    }
                }
                const std::vector<double> more = solve(missing, grid, 1);
                for (std::size_t i = 0; i < n; ++i)
                    vapour[i] = std::max(0.01f * full[i], vapour[i] + static_cast<float>(more[i]));
            }
            for (std::size_t k = 0; k < n; ++k) {
                const std::size_t i = sweep % 2 == 0 ? k : n - 1 - k;
                const auto f = static_cast<double>(full[i]);
                const double in = comes_in(i) / f;
                double x = static_cast<double>(vapour[i]) / f;
                for (int step = 0; step < 2; ++step) {
                    const auto [lost, steep] = losses(i, x);
                    x = std::max(0.01, x - (lost - in) / steep);
                }
                vapour[i] = static_cast<float>(x * f);
            }
        }

        // Soil and snow.
        const double days = seasons.month_days / kSteps;
        for (std::size_t i = 0; i < n; ++i) {
            const double rain =
                static_cast<double>(full[i]) *
                falls(i, static_cast<double>(vapour[i]) / static_cast<double>(full[i]));
            water.rain[m][i] = static_cast<float>(rain);
            fell += rain * grid.area_km2[i];
            warmth += static_cast<double>(t[i]) * grid.area_km2[i];
            weight += grid.area_km2[i];
            if (ground.ocean[i] != 0)
                continue;
            const auto warm = static_cast<double>(t[i]);
            const double frozen = 1.0 / (1.0 + std::exp((warm - 1.0) * 1.7 / kWeatherK));
            const double melt =
                kMeltMmPerK * kWeatherK / 1.7 * std::log1p(std::exp(warm * 1.7 / kWeatherK));
            auto soil = static_cast<double>(water.soil_mm[i]);
            auto snow = static_cast<double>(water.snow_mm[i]);
            double away = 0.0, quenched = 0.0;
            for (int step = 0; step < kSteps; ++step) {
                snow += rain * frozen * days;
                const double melted = std::min(snow, melt * days);
                snow -= melted;
                if (snow > kIceMm) {
                    away += snow - kIceMm;
                    snow = kIceMm;
                }
                const double wet = rain * (1.0 - frozen) * days + melted;
                const double share = soil / kSoilHoldsMm;
                const double quick = wet * share * share;
                soil += wet - quick;
                away += quick + std::max(0.0, soil - kSoilHoldsMm);
                soil = std::min(soil, kSoilHoldsMm);
                quenched += drinks(soil) / kSteps;
                soil -=
                    std::min(soil, static_cast<double>(water.thirst[m][i]) * days * drinks(soil));
            }
            water.soil_mm[i] = static_cast<float>(soil);
            water.snow_mm[i] = static_cast<float>(snow);
            water.runoff[m][i] = static_cast<float>(away / seasons.month_days);
            water.dry[m][i] = static_cast<float>(1.0 - quenched);
        }
        if (m + 1 == kMonths) {
            const double lifts = yearly_rain_mm(warmth / weight, seasons.air_bar, seasons.sunlight);
            water.sea_gives *= lifts / (fell / weight * kDaysPerMonth * kMonths);
            fell = warmth = weight = 0.0;
        }
    }
}

Seasons settle_air(const WorldSpec& spec, const Grid& grid, const Ground& ground,
                   const std::vector<float>& insolation_wm2, double solar_constant_wm2,
                   double mean_c, double lapse_k_per_km, Moisture& water) {
    for (int round = 1;; ++round) {
        Seasons seasons = build_seasons(spec, grid, ground, insolation_wm2, solar_constant_wm2,
                                        mean_c, lapse_k_per_km, water.dry);
        const Monthly warmth = at_ground(seasons.sea_level_c, ground, lapse_k_per_km);
        carry_water(grid, ground, seasons, warmth, 2, kSweeps, water);
        if (round == kRoundsOfAir)
            return seasons;
    }
}

}  // namespace worldgen
