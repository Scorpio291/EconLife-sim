// Climate: yearly mean temperature, wind belts and the rain they carry.

#include <h3api.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "random.h"
#include "stages.h"

namespace worldgen {

namespace {

constexpr double kStefanBoltzmann = 5.670374e-8;  // W/m2/K4
constexpr double kAlbedo = 0.30;                  // Earth's
constexpr double kGreenhouseK = 33.0;             // Earth's air keeps the ground this much warmer
// Air and sea carry heat from sunny to dark latitudes. What is left on Earth is
// about 45 K between equator and poles for 244 W/m2 of difference in sunlight.
constexpr double kKelvinPerWm2 = 0.19;
constexpr double kLapseEarthKPerKm = 6.5;

// Water that a column of air holds, in mm: about 50 in the tropics, 9 at 0 C.
constexpr double kColumnAtFreezingMm = 8.6;
constexpr double kColumnGrowthPerK = 0.065;
constexpr double kWindMs = 7.5;
constexpr double kMostlyKm = 5500.0;       // air dries by 1/e over this distance, on average
constexpr double kRefillKm = 1800.0;       // and fills up again over open water
constexpr double kMoistureHeightKm = 2.3;  // most vapour lies below this
constexpr double kLandReturn = 0.45;       // of the rain on land, evaporates again and travels on
constexpr double kStirring = 0.4;          // storms mix air across the wind
constexpr double kRidgeKm = 90.0;
// Clouds drift before they rain out.
constexpr double kDriftKm = 60.0;
constexpr double kSecondsPerYear = 3.156e7;
constexpr int kFinestSolved = 3;  // H3 resolution at which air is followed around the planet

double column_mm(double temperature_c) {
    return kColumnAtFreezingMm *
           std::exp(kColumnGrowthPerK * std::clamp(temperature_c, -50.0, 45.0));
}

// Averages values over a distance: each round with the neighbours spreads by 3/7
// of the spacing squared.
std::vector<double> spread(const Grid& grid, std::vector<double> value, double km) {
    const double rounds = km * km / (3.0 / 7.0 * grid.spacing_km * grid.spacing_km);
    std::vector<double> next(value.size());
    for (long k = std::lround(rounds); k > 0; --k) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            double sum = value[i];
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                sum += value[grid.neighbor[e]];
            next[i] = sum / (1 + grid.first_neighbor[i + 1] - grid.first_neighbor[i]);
        }
        value.swap(next);
    }
    return value;
}

struct Belt {
    double east = 0.0, north = 0.0;  // wind
    double rising = 1.0;             // how readily air rises and rains out; 1 is average
};

// Earth's three belts on each side of the equator: trade winds, westerlies and
// polar easterlies. Air rises at the equator and near 55 degrees and sinks near
// 28 degrees, which is where the great deserts are. The number of belts depends
// on how fast a planet turns, which is not a setting yet.
Belt belt_at(double latitude_deg) {
    const double side = latitude_deg < 0.0 ? -1.0 : 1.0;
    const double a = std::min(90.0, std::abs(latitude_deg));
    const auto wave = [](double degrees) { return std::sin(degrees * kPi / 180.0); };
    Belt b;
    if (a < 30.0)
        b.east = -wave(90.0 - 3.0 * a);
    else if (a < 60.0)
        b.east = wave(6.0 * (a - 30.0));
    else
        b.east = -0.5 * wave(6.0 * (a - 60.0));
    b.north = -0.5 * side * wave(6.0 * a);
    const auto hump = [a](double at, double width) {
        return std::exp(-(a - at) * (a - at) / (width * width));
    };
    b.rising = 0.75 + 1.7 * hump(0.0, 11.0) - 0.5 * hump(27.0, 10.0) + 1.0 * hump(53.0, 14.0) -
               0.25 * hump(90.0, 15.0);
    return b;
}

struct Air {
    std::vector<float> moisture;  // mm in the column
    std::vector<float> rain;      // mm a year
};

// Follows the air until each cell's moisture agrees with what blows in.
Air carry_moisture(const WorldSpec& spec, const Grid& grid, const std::vector<double>& land_km,
                   const std::vector<uint8_t>& ocean, const std::vector<double>& temperature,
                   double shift_deg, const std::vector<float>* start, int rounds) {
    const std::size_t n = grid.size();
    // Wind rides over whole ranges, not over each hill and valley.
    const std::vector<double> lifted = spread(grid, land_km, kRidgeKm);
    std::vector<float> share(grid.neighbor.size());  // of the air in i, from each neighbour
    std::vector<float> kept(n);                      // share of moisture not rained out
    std::vector<float> full(n);
    for (uint32_t i = 0; i < n; ++i) {
        const Vec3& at = grid.center[i];
        // Belts bend by some degrees, as continents and storms make them do.
        const double wander =
            9.0 * fractal_noise(spec.seed, Stage::wind_belts, at * (grid.radius_km / 3500.0), 3);
        const Belt belt = belt_at(grid.latitude_deg[i] + wander - shift_deg);
        const double c = std::max(1e-6, std::hypot(at.x, at.y));
        const Vec3 east{-at.y / c, at.x / c, 0.0};
        const Vec3 wind = east * belt.east + cross(at, east) * belt.north;
        double total = 0.0, upwind_km = 0.0;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const uint32_t j = grid.neighbor[e];
            const Vec3 step = normalized(at - grid.center[j]);
            const double w = std::max(0.0, dot(wind, step)) + kStirring;
            share[e] = static_cast<float>(w);
            total += w;
            upwind_km += w * lifted[j];
        }
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            share[e] = static_cast<float>(static_cast<double>(share[e]) / total);
        const double climb = std::max(0.0, lifted[i] - upwind_km / total);
        kept[i] = static_cast<float>(
            std::exp(-grid.spacing_km * belt.rising / kMostlyKm - climb / kMoistureHeightKm));
        full[i] = static_cast<float>(column_mm(temperature[i]));
    }
    const double refill = 1.0 - std::exp(-grid.spacing_km / kRefillKm);
    Air air;
    air.moisture = start != nullptr ? *start : full;
    std::vector<float> next(n);
    std::vector<float> arriving(n);
    for (int r = 0; r < rounds; ++r) {
        for (uint32_t i = 0; i < n; ++i) {
            double in = 0.0;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                in += static_cast<double>(share[e] * air.moisture[grid.neighbor[e]]);
            arriving[i] = static_cast<float>(in);
            const double left = in * static_cast<double>(kept[i]);
            next[i] = static_cast<float>(
                ocean[i] != 0 ? left + refill * std::max(0.0, static_cast<double>(full[i]) - left)
                              : left + kLandReturn * (in - left));
        }
        air.moisture.swap(next);
    }
    // Rain that falls while the air crosses one cell, over the time it takes.
    const double crossings = kWindMs * kSecondsPerYear / (grid.spacing_km * 1000.0);
    air.rain.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        air.rain[i] = static_cast<float>(static_cast<double>(arriving[i]) *
                                         (1.0 - static_cast<double>(kept[i])) * crossings);
    return air;
}

}  // namespace

void build_climate(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    const double sun = atlas.summary.solar_constant_wm2 / 4.0;
    const double mean =
        std::pow(sun * (1.0 - kAlbedo) / kStefanBoltzmann, 0.25) + kGreenhouseK - 273.15;
    const double lapse = kLapseEarthKPerKm * spec.planet.surface_gravity_ms2 / 9.81;

    // On a sunnier planet the same share of difference in light counts for less.
    const double sensitivity = kKelvinPerWm2 * 340.0 / sun;
    std::vector<double> land_km(n), temperature(n);
    std::vector<uint8_t> ocean(n);
    double heat = 0.0, area = 0.0;
    layer.temperature_c.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        ocean[i] = layer.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
        land_km[i] =
            ocean[i] != 0 ? 0.0 : std::max(0.0, static_cast<double>(layer.elevation_m[i]) / 1000.0);
        temperature[i] = mean + sensitivity * (static_cast<double>(layer.insolation_wm2[i]) - sun) -
                         lapse * land_km[i];
        layer.temperature_c[i] = static_cast<float>(temperature[i]);
        heat += temperature[i] * grid.area_km2[i];
        area += grid.area_km2[i];
    }
    atlas.summary.mean_temperature_c = heat / area;

    // Air crosses oceans, which takes many rounds on a fine grid. So it is followed
    // on a coarse one first; the fine grid only adds its own mountains.
    const bool coarse_first = spec.base_resolution > kFinestSolved;
    Grid coarse;
    std::vector<uint32_t> parent;
    std::vector<double> coarse_land, coarse_temperature;
    std::vector<uint8_t> coarse_ocean;
    if (coarse_first) {
        coarse = build_grid(kFinestSolved, grid.radius_km);
        const std::size_t m = coarse.size();
        parent.resize(n);
        coarse_land.assign(m, 0.0);
        coarse_temperature.assign(m, 0.0);
        std::vector<double> wet(m, 0.0);
        std::vector<int> count(m, 0);
        for (std::size_t i = 0; i < n; ++i) {
            H3Index up = 0;
            if (cellToParent(grid.cell[i], kFinestSolved, &up) != E_SUCCESS)
                throw WorldGenError("H3 failed: cellToParent");
            const uint32_t k = find_cell(coarse.cell, up);
            parent[i] = k;
            coarse_land[k] += land_km[i];
            coarse_temperature[k] += temperature[i];
            wet[k] += ocean[i];
            ++count[k];
        }
        coarse_ocean.resize(m);
        for (std::size_t k = 0; k < m; ++k) {
            coarse_land[k] /= count[k];
            coarse_temperature[k] /= count[k];
            coarse_ocean[k] = 2.0 * wet[k] > count[k] ? 1 : 0;
        }
    }

    // The belts follow the sun north and south: two half years.
    const double shift = std::min(20.0, spec.planet.axial_tilt_degrees / 3.0);
    std::vector<double> rain(n, 0.0);
    for (const double season : {-shift, shift}) {
        Air air;
        if (coarse_first) {
            const int rounds = 1 + static_cast<int>(12000.0 / coarse.spacing_km);
            const Air wide = carry_moisture(spec, coarse, coarse_land, coarse_ocean,
                                            coarse_temperature, season, nullptr, rounds);
            std::vector<float> start(n);
            for (std::size_t i = 0; i < n; ++i)
                start[i] = wide.moisture[parent[i]];
            // Enough rounds to smooth the steps between coarse cells.
            const double ratio = coarse.spacing_km / grid.spacing_km;
            air = carry_moisture(spec, grid, land_km, ocean, temperature, season, &start,
                                 std::max(12, static_cast<int>(0.7 * ratio * ratio)));
        } else {
            const int rounds = 1 + static_cast<int>(12000.0 / grid.spacing_km);
            air = carry_moisture(spec, grid, land_km, ocean, temperature, season, nullptr, rounds);
        }
        for (std::size_t i = 0; i < n; ++i)
            rain[i] += 0.5 * static_cast<double>(air.rain[i]);
    }

    rain = spread(grid, std::move(rain), kDriftKm);

    layer.precipitation_mm.resize(n);
    double on_land = 0.0, land_area = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        layer.precipitation_mm[i] = static_cast<float>(rain[i]);
        if (ocean[i] == 0) {
            on_land += rain[i] * grid.area_km2[i];
            land_area += grid.area_km2[i];
        }
    }
    atlas.summary.mean_land_precipitation_mm = land_area > 0.0 ? on_land / land_area : 0.0;
}

}  // namespace worldgen
