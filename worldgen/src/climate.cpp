// Climate: seasons, winds and rain at every cell, and the zones they make.

#include "climate.h"

#include <h3api.h>

#include <algorithm>
#include <cmath>

#include "air.h"
#include "growth.h"
#include "stages.h"

namespace worldgen {

namespace {

constexpr double kStefanBoltzmann = 5.670374e-8;  // W/m2/K4
constexpr double kAlbedo = 0.30;                  // Earth's
// Earth's air warms it this much, at sea level and without ice.
constexpr double kGreenhouseK = 34.9;
constexpr int kFinestSolved = 3;  // H3 resolution at which air is followed around the planet
constexpr int kFineSweeps = 2;    // enough to bring in the shape of each mountain

// Cells of a coarser grid that a cell takes its values from, and how much from each.
struct Blend {
    std::vector<uint32_t> first, from;
    std::vector<float> weight;

    std::vector<float> operator()(const std::vector<float>& coarse) const {
        std::vector<float> out(first.size() - 1);
        for (std::size_t i = 0; i < out.size(); ++i) {
            float sum = 0.0f;
            for (uint32_t e = first[i]; e < first[i + 1]; ++e)
                sum += weight[e] * coarse[from[e]];
            out[i] = sum;
        }
        return out;
    }
    void operator()(Monthly& months) const {
        for (std::vector<float>& month : months)
            month = (*this)(month);
    }
};

Blend blend(const Grid& coarse, const Grid& fine, const std::vector<uint32_t>& parent) {
    Blend b;
    b.first.push_back(0);
    const double reach = 1.6 * coarse.spacing_km;
    for (uint32_t i = 0; i < fine.size(); ++i) {
        const std::size_t begin = b.weight.size();
        float total = 0.0f;
        const auto add = [&](uint32_t c) {
            const double d = coarse.radius_km * angle_between(fine.center[i], coarse.center[c]);
            const double w = std::max(0.0, 1.0 - d * d / (reach * reach));
            b.from.push_back(c);
            b.weight.push_back(static_cast<float>(w * w));
            total += b.weight.back();
        };
        const uint32_t p = parent[i];
        add(p);
        for (uint32_t e = coarse.first_neighbor[p]; e < coarse.first_neighbor[p + 1]; ++e)
            add(coarse.neighbor[e]);
        for (std::size_t k = begin; k < b.weight.size(); ++k)
            b.weight[k] /= total;
        b.first.push_back(static_cast<uint32_t>(b.weight.size()));
    }
    return b;
}

// After Peel, Finlayson and McMahon (2007), with 0 C between C and D. North is
// whether the months from April on are summer.
ClimateZone zone_of(const std::array<double, kMonths>& warmth,
                    const std::array<double, kMonths>& rain, bool north) {
    double mean = 0.0, year = 0.0, in_summer = 0.0, coldest = 1e9, warmest = -1e9, driest = 1e9;
    double dry_summer = 1e9, wet_summer = 0.0, dry_winter = 1e9, wet_winter = 0.0;
    int mild = 0;
    for (std::size_t m = 0; m < warmth.size(); ++m) {
        const bool summer = (m >= 3 && m < 9) == north;
        mean += warmth[m] / kMonths;
        year += rain[m];
        in_summer += summer ? rain[m] : 0.0;
        coldest = std::min(coldest, warmth[m]);
        warmest = std::max(warmest, warmth[m]);
        mild += warmth[m] >= 10.0 ? 1 : 0;
        driest = std::min(driest, rain[m]);
        (summer ? dry_summer : dry_winter) = std::min(summer ? dry_summer : dry_winter, rain[m]);
        (summer ? wet_summer : wet_winter) = std::max(summer ? wet_summer : wet_winter, rain[m]);
    }
    if (warmest < 0.0)
        return ClimateZone::ice;
    if (warmest < 10.0)
        return ClimateZone::tundra;
    // Rain in the warm season dries up sooner, so more of it is needed.
    const double dry_below = 20.0 * mean + (in_summer >= 0.7 * year   ? 280.0
                                            : in_summer <= 0.3 * year ? 0.0
                                                                      : 140.0);
    if (year < 0.5 * dry_below)
        return mean >= 18.0 ? ClimateZone::hot_desert : ClimateZone::cold_desert;
    if (year < dry_below)
        return mean >= 18.0 ? ClimateZone::hot_steppe : ClimateZone::cold_steppe;
    if (coldest >= 18.0)
        return driest >= 60.0                  ? ClimateZone::rainforest
               : driest >= 100.0 - year / 25.0 ? ClimateZone::monsoon_forest
                                               : ClimateZone::savanna;
    if (coldest >= 0.0) {
        if (dry_summer < 40.0 && dry_summer < wet_winter / 3.0)
            return ClimateZone::mediterranean;
        return warmest >= 22.0 ? ClimateZone::humid_subtropical : ClimateZone::oceanic;
    }
    return mild >= 4 ? ClimateZone::continental : ClimateZone::subarctic;
}

}  // namespace

// Warmth at the ground, which lies above the sea.
Monthly at_ground(const Monthly& sea_level, const Ground& ground, double lapse_k_per_km) {
    Monthly out = sea_level;
    for (std::vector<float>& month : out)
        for (std::size_t i = 0; i < month.size(); ++i)
            month[i] -= static_cast<float>(lapse_k_per_km * ground.height_km[i]);
    return out;
}

const char* climate_zone_name(ClimateZone zone) {
    constexpr const char* kNames[kClimateZones] = {
        "sea",         "rainforest",  "monsoon_forest", "savanna",       "hot_desert",
        "cold_desert", "hot_steppe",  "cold_steppe",    "mediterranean", "humid_subtropical",
        "oceanic",     "continental", "subarctic",      "tundra",        "ice"};
    return kNames[static_cast<std::size_t>(zone)];
}

Climate build_climate(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas, double cooler_k) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    const double solar_constant = atlas.summary.solar_constant_wm2;
    const double bare = std::pow(solar_constant / 4.0 * (1.0 - kAlbedo) / kStefanBoltzmann, 0.25);
    const double mean =
        bare + thick_air_warms_k(spec.planet, bare) + kGreenhouseK - 273.15 - cooler_k;
    const double lapse = lapse_k_per_km(spec.planet);

    Ground ground;
    ground.height_km.resize(n);
    ground.ocean.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        ground.ocean[i] = layer.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
        ground.height_km[i] =
            ground.ocean[i] != 0
                ? 0.0
                : std::max(0.0, static_cast<double>(layer.elevation_m[i]) / 1000.0);
    }

    Moisture water;
    Climate climate;
    climate.month_days = spec.planet.year_days / kMonths;
    // Calm months count as windy ones do: gusts come from all sides.
    const auto speeds = [n](const Seasons& seasons) {
        std::vector<float> out(n, 0.0f);
        for (std::size_t m = 0; m < seasons.east_ms.size(); ++m)
            for (std::size_t i = 0; i < n; ++i)
                out[i] += static_cast<float>(std::hypot(static_cast<double>(seasons.east_ms[m][i]),
                                                        static_cast<double>(seasons.north_ms[m][i]),
                                                        kGustMs) /
                                             kMonths);
        return out;
    };
    if (spec.base_resolution <= kFinestSolved) {
        const Seasons seasons = settle_air(spec, grid, ground, layer.insolation_wm2, solar_constant,
                                           mean, lapse, water);
        climate.temperature_c = at_ground(seasons.sea_level_c, ground, lapse);
        climate.wind_ms = speeds(seasons);
    } else {
        // Air crosses oceans, which takes many sweeps on a fine grid. So it is followed
        // on a coarse one first; the fine grid only adds its own mountains and coasts.
        const Grid coarse = build_grid(kFinestSolved, grid.radius_km);
        const std::size_t m = coarse.size();
        std::vector<uint32_t> parent(n);
        Ground wide;
        wide.height_km.assign(m, 0.0);
        wide.ocean.assign(m, 0);
        std::vector<float> sun(m, 0.0f);
        std::vector<int> wet(m, 0), count(m, 0);
        for (std::size_t i = 0; i < n; ++i) {
            H3Index up = 0;
            if (cellToParent(grid.cell[i], kFinestSolved, &up) != E_SUCCESS)
                throw WorldGenError("H3 failed: cellToParent");
            const uint32_t k = find_cell(coarse.cell, up);
            parent[i] = k;
            wide.height_km[k] += ground.height_km[i];
            sun[k] += layer.insolation_wm2[i];
            wet[k] += ground.ocean[i];
            ++count[k];
        }
        for (std::size_t k = 0; k < m; ++k) {
            sun[k] /= static_cast<float>(count[k]);
            wide.ocean[k] = 2 * wet[k] > count[k] ? 1 : 0;
            wide.height_km[k] = wide.ocean[k] != 0 ? 0.0 : wide.height_km[k] / (count[k] - wet[k]);
        }
        Seasons seasons = settle_air(spec, coarse, wide, sun, solar_constant, mean, lapse, water);
        const Blend finer = blend(coarse, grid, parent);
        finer(seasons.sunlight_wm2);
        finer(seasons.sea_level_c);
        finer(seasons.storms);
        finer(water.vapour_mm);
        finer(seasons.east_ms);
        finer(seasons.north_ms);
        water.soil_mm = finer(water.soil_mm);
        water.snow_mm = finer(water.snow_mm);
        climate.temperature_c = at_ground(seasons.sea_level_c, ground, lapse);
        climate.wind_ms = speeds(seasons);
        carry_water(grid, ground, seasons, climate.temperature_c, 1, kFineSweeps, water);
    }
    climate.rain = std::move(water.rain);
    climate.runoff = std::move(water.runoff);
    climate.thirst = std::move(water.thirst);

    layer.temperature_c.resize(n);
    layer.coldest_month_c.resize(n);
    layer.warmest_month_c.resize(n);
    layer.precipitation_mm.resize(n);
    layer.driest_month_mm.resize(n);
    layer.wettest_month_mm.resize(n);
    layer.climate_zone.resize(n);
    double heat = 0.0, area = 0.0, on_land = 0.0, land_area = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        std::array<double, kMonths> warmth{}, rain{};
        double year_c = 0.0, year_mm = 0.0;
        for (std::size_t m = 0; m < warmth.size(); ++m) {
            warmth[m] = static_cast<double>(climate.temperature_c[m][i]);
            rain[m] = static_cast<double>(climate.rain[m][i]) * kDaysPerMonth;
            year_c += warmth[m] / kMonths;
            year_mm += rain[m];
        }
        const auto [cold, warm] = std::minmax_element(warmth.begin(), warmth.end());
        const auto [dry, wet] = std::minmax_element(rain.begin(), rain.end());
        layer.temperature_c[i] = static_cast<float>(year_c);
        layer.coldest_month_c[i] = static_cast<float>(*cold);
        layer.warmest_month_c[i] = static_cast<float>(*warm);
        layer.precipitation_mm[i] = static_cast<float>(year_mm);
        layer.driest_month_mm[i] = static_cast<float>(*dry);
        layer.wettest_month_mm[i] = static_cast<float>(*wet);
        layer.climate_zone[i] = static_cast<uint8_t>(
            ground.ocean[i] != 0 ? ClimateZone::sea
                                 : zone_of(warmth, rain, grid.latitude_deg[i] >= 0.0));
        heat += year_c * grid.area_km2[i];
        area += grid.area_km2[i];
        if (ground.ocean[i] == 0) {
            on_land += year_mm * grid.area_km2[i];
            land_area += grid.area_km2[i];
        }
    }
    atlas.summary.mean_temperature_c = heat / area;
    atlas.summary.mean_land_precipitation_mm = land_area > 0.0 ? on_land / land_area : 0.0;
    return climate;
}

}  // namespace worldgen
