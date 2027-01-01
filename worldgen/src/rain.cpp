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
// powers.
constexpr double kSteadyRain = 0.25;  // times fullness to the 5th
constexpr double kStormRain = 0.89;   // times fullness to the 2.5th
// Evaporation from the sea: mm a day for each mm of a full
// column and m/s of wind.
constexpr double kSeaGives = 0.013;
constexpr double kSeaReach = 2.3;
constexpr double kBreeze = 3.0, kStormWind = 7.0;  // m/s on top of the mean wind

constexpr double kTurnPerS = 7.292e-5;   // Earth's; not a setting yet
constexpr double kMoistWind = 1.4;       // where the vapour is, against near the ground
constexpr double kAloft = 0.19;          // of the air that winds gather leaves again higher up
constexpr double kSteadyMixing = 2.9e6;  // m2/s
constexpr double kStormMixing = 1.8e6;   // added by storms
constexpr double kClimbs = 0.49;         // of the air that meets a slope; the rest goes round

// Air that gains more heat than the rest of its latitude rises, which draws in air from
// around (Neelin and Held 1987).
constexpr double kRisingJ = 2.8e7;  // J per m2 to lift the column once over
// The sea near the equator takes up heat that its currents give back far away
// (Trenberth and Caron 2001). Land cannot, so there the air gets it all.
constexpr double kSeaTakesWm2 = 60.0;
constexpr double kSeaTakesTo = 14.0;  // degrees, where e times less is left
constexpr double kAirDrag = 8.3e-5;   // per second, of the lowest kilometres of air
constexpr double kDrawnFromKm = 550.0;

// Soil and snow as in the HBV runoff model (Bergstrom 1976), middling values.
constexpr double kSoilHoldsMm = 200.0;
constexpr double kThirst = 1.25;
constexpr double kPlantsReach = 0.7;  // of that: above it plants drink all they want
constexpr double kMeltMmPerK = 3.0;   // a day
constexpr double kWeatherK = 3.0;     // days differ from their month by about this
constexpr double kIceMm = 2000.0;     // snow deeper than this flows away as ice
constexpr int kSteps = 6;             // in a month

double column_mm(double temperature_c) {
    return kColumnAtFreezingMm *
           std::exp(kColumnGrowthPerK * std::clamp(temperature_c, -60.0, 45.0));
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

// Adds the wind that flows to where air rises.
void draw_in(const Grid& grid, const std::vector<float>& link_x, const std::vector<float>& link_y,
             const std::vector<double>& surplus, std::vector<float>& east,
             std::vector<float>& north) {
    const std::size_t n = grid.size();
    std::array<double, 181> sum{}, count{};
    const auto row = [&](std::size_t i) {
        return static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
    };
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t r = row(i) > 2 ? row(i) - 2 : 0;
             r <= std::min<std::size_t>(180, row(i) + 2); ++r) {
            sum[r] += surplus[i];
            count[r] += 1.0;
        }
    }
    const double step_m = grid.spacing_km * 1000.0;
    Balance<double> draw(grid);
    for (std::size_t i = 0; i < n; ++i) {
        const double rises = (surplus[i] - sum[row(i)] / count[row(i)]) / kRisingJ;
        draw.gain[i] = -rises * step_m * step_m * 1.5;
        draw.loss[i] = 1.5 * std::pow(grid.spacing_km / kDrawnFromKm, 2.0);
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            draw.pull[e] = 1.0;
    }
    const auto slope = [&](const std::vector<double>& f, std::size_t i) {
        double x = 0.0, y = 0.0;
        const uint32_t from = grid.first_neighbor[i], to = grid.first_neighbor[i + 1];
        for (uint32_t e = from; e < to; ++e) {
            const double rise = f[grid.neighbor[e]] - f[i];
            x += rise * static_cast<double>(link_x[e]);
            y += rise * static_cast<double>(link_y[e]);
        }
        const double per = 2.0 / (static_cast<double>(to - from) * step_m);
        return std::pair(x * per, y * per);
    };
    const std::vector<double> low = solve(draw, grid, 6);
    // On a turning planet air that gathers also moves towards the pole, and air that
    // sinks and spreads towards the equator (Sverdrup's balance). So warm land in
    // summer has high pressure over the sea on both sides, with moist wind along
    // eastern shores and dry wind along western ones.
    Balance<double> turning(grid);
    for (std::size_t i = 0; i < n; ++i) {
        const double sine = grid.center[i].z;
        const double beta = 2.0 * kTurnPerS * std::sqrt(std::max(0.03, 1.0 - sine * sine)) /
                            (grid.radius_km * 1000.0);
        const double rises = -draw.gain[i] / (step_m * step_m * 1.5);
        turning.gain[i] = -(2.0 * kTurnPerS * sine * rises / beta + slope(low, i).second) * step_m;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            turning.pull[e] = (2.0 / 3.0) * (kAirDrag / beta / step_m +
                                             std::max(0.0, static_cast<double>(link_x[e])));
    }
    const std::vector<double> stream = solve(turning, grid, 6);
    for (std::size_t i = 0; i < n; ++i) {
        const auto [x, y] = slope(low, i);
        const auto [a, b] = slope(stream, i);
        east[i] += static_cast<float>(-x - b);
        north[i] += static_cast<float>(-y + a);
    }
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
    const bool draws = water.east_ms[0].empty();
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
        std::vector<float>& east = water.east_ms[m];
        std::vector<float>& north = water.north_ms[m];
        if (draws && turn < kMonths) {
            std::vector<double> surplus(seasons.surplus_wm2[m].begin(),
                                        seasons.surplus_wm2[m].end());
            for (std::size_t i = 0; i < n; ++i) {
                const double off = grid.latitude_deg[i] / kSeaTakesTo;
                if (ground.ocean[i] != 0)
                    surplus[i] -= kSeaTakesWm2 * std::exp(-off * off);
            }
            east = seasons.east_ms[m];
            north = seasons.north_ms[m];
            draw_in(grid, link_x, link_y, surplus, east, north);
        }
        water.thirst[m].resize(n);
        water.rain[m].assign(n, 0.0f);
        water.runoff[m].assign(n, 0.0f);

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
                    (kSteadyMixing +
                     kStormMixing * 0.5 * static_cast<double>(storms[i] + storms[j])) /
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
                    kSeaGives * static_cast<double>(full[i]) *
                    (kBreeze + kStormWind * static_cast<double>(storms[i]) +
                     std::hypot(static_cast<double>(east[i]), static_cast<double>(north[i]))));
        }
        const auto falls = [&](std::size_t i, double fullness) {
            const double storm = static_cast<double>(storms[i]);
            const double square = fullness * fullness;
            return (1.0 - storm) * kSteadyRain * square * square * fullness +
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
        const double days = kDaysPerMonth / kSteps;
        for (std::size_t i = 0; i < n; ++i) {
            const double rain =
                static_cast<double>(full[i]) *
                falls(i, static_cast<double>(vapour[i]) / static_cast<double>(full[i]));
            water.rain[m][i] = static_cast<float>(rain);
            if (ground.ocean[i] != 0)
                continue;
            const auto warm = static_cast<double>(t[i]);
            const double frozen = 1.0 / (1.0 + std::exp((warm - 1.0) * 1.7 / kWeatherK));
            const double melt =
                kMeltMmPerK * kWeatherK / 1.7 * std::log1p(std::exp(warm * 1.7 / kWeatherK));
            auto soil = static_cast<double>(water.soil_mm[i]);
            auto snow = static_cast<double>(water.snow_mm[i]);
            double away = 0.0;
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
                soil -=
                    std::min(soil, static_cast<double>(water.thirst[m][i]) * days * drinks(soil));
            }
            water.soil_mm[i] = static_cast<float>(soil);
            water.snow_mm[i] = static_cast<float>(snow);
            water.runoff[m][i] = static_cast<float>(away / kDaysPerMonth);
        }
    }
}

}  // namespace worldgen
