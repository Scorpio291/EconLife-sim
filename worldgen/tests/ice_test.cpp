#include "ice.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "made.h"
#include "stages.h"
#include "worldgen/generator.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

// A round island on a sea planet, with the same weather everywhere.
struct Island {
    Grid grid = build_grid(3, 6371.0);
    Climate climate;
    IceAgeInput in;

    Island(float warmth_c, float rain_mm_day) {
        const std::size_t n = grid.size();
        for (std::size_t m = 0; m < kMonths; ++m) {
            climate.temperature_c[m].assign(n, warmth_c);
            climate.rain[m].assign(n, rain_mm_day);
        }
        in.height_m.assign(n, -3000.0);
        in.rough_m.assign(n, 0.0);
        in.ocean.assign(n, 1);
        in.downstream.assign(n, kNoCell);
        in.cut.assign(n, 1.0);
        for (std::size_t i = 0; i < n; ++i)
            if (grid.latitude_deg[i] > 80.0) {
                in.height_m[i] = 200.0;
                in.ocean[i] = 0;
            }
        in.warm = &climate;
        in.cold = &climate;
    }
};

WorldAtlas planet(uint64_t seed, double star = 1.0) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    spec.planet.star_luminosity_solar = star;
    return made(spec);
}

bool sea(const PhysicalLayer& p, std::size_t i) {
    return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
}

}  // namespace

TEST_CASE("worldgen: ice piles up where snow lasts, highest in the middle", "[worldgen]") {
    const Island cold(-15.0F, 1.0F);
    const IceAges ages = follow_ice(cold.grid, cold.in);
    double middle = 0.0, edge = 1.0e9;
    for (std::size_t i = 0; i < cold.grid.size(); ++i) {
        if (cold.in.ocean[i] != 0) {
            REQUIRE(ages.thickest_m[i] == 0.0);  // it breaks up in deep water
            continue;
        }
        if (cold.grid.latitude_deg[i] > 88.0)
            middle = std::max(middle, ages.thickest_m[i]);
        edge = std::min(edge, ages.thickest_m[i]);
    }
    CAPTURE(middle, edge);
    // An ice sheet this wide is 2 to 4 km thick, as Greenland's and Antarctica's are.
    REQUIRE(middle > 2000.0);
    REQUIRE(middle < 4500.0);
    REQUIRE(edge > 0.0);
    REQUIRE(edge < 0.8 * middle);

    const Island warm(8.0F, 1.0F);
    for (const double ice : follow_ice(warm.grid, warm.in).thickest_m)
        REQUIRE(ice == 0.0);
}

TEST_CASE("worldgen: ice that melts away on flat land leaves a bed of some depth", "[worldgen]") {
    Island flat(-15.0F, 1.0F);
    const Island thaw(20.0F, 1.0F);
    flat.in.warm = &thaw.climate;
    const Grid& grid = flat.grid;
    for (uint32_t i = 0; i < grid.size(); ++i)
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            if (flat.in.ocean[i] == 0 && grid.latitude_deg[grid.neighbor[e]] < grid.latitude_deg[i])
                flat.in.downstream[i] = grid.neighbor[e];
    const IceAges ages = follow_ice(grid, flat.in);
    double deepest = 0.0;
    for (std::size_t i = 0; i < grid.size(); ++i) {
        REQUIRE(std::isfinite(ages.bed_m2[i]));
        deepest = std::max(deepest, ages.bed_m2[i]);
    }
    REQUIRE(deepest > 0.0);
}

TEST_CASE("worldgen: under a brighter star ice keeps to the highest land", "[worldgen]") {
    const WorldAtlas cool = planet(3), warm = planet(3, 1.3);
    const auto iced_km2 = [](const PhysicalLayer& p, float below_m) {
        double sum = 0.0;
        for (std::size_t i = 0; i < p.cell.size(); ++i)
            if (p.ice_age_ice_m[i] > 50.0F && p.elevation_m[i] < below_m)
                sum += static_cast<double>(p.area_km2[i]);
        return sum;
    };
    CHECK(iced_km2(cool.physical, 1000.0F) > 1.0e6);
    CHECK(iced_km2(warm.physical, 1000.0F) == 0.0);
}

TEST_CASE("worldgen: ice carves fjords and lakes, and their water runs downhill", "[worldgen]") {
    const WorldAtlas atlas = planet(3);
    const PhysicalLayer& p = atlas.physical;
    const Terrain terrain(atlas);
    // Where a river has come down to a fjord it has filled the head of it.
    std::vector<uint8_t> filled(atlas.cell_count(), 0);
    for (const uint32_t cell : atlas.deltas.cell)
        for (uint32_t c = cell; c != kNowhere && !sea(p, c); c = p.downstream[c])
            filled[c] = 1;
    std::vector<float> depths;
    int looked = 0, wet = 0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        if (sea(p, i) || p.downstream[i] == kNowhere)
            continue;
        const float bed = p.water_level_m[i] - std::max(p.gorge_depth_m[i], p.trough_bed_m[i]);
        REQUIRE(p.trough_bed_m[i] <= p.trough_depth_m[i]);
        if (!sea(p, p.downstream[i]))
            REQUIRE(p.trough_water_m[i] >= p.trough_water_m[p.downstream[i]]);
        if (p.trough_water_m[i] != 0.0F || bed > -100.0F || p.discharge_m3s[i] < 20.0F)
            continue;
        depths.push_back(-bed);
        if (filled[i] != 0)
            continue;
        // Across the middle of the cell there must be sea as deep as that, or nearly.
        double deepest = 0.0;
        for (int k = -60; k <= 60; ++k)
            for (const bool along : {false, true}) {
                const double off = 0.004 * k;
                const GroundPoint g =
                    terrain.at(static_cast<double>(p.latitude_deg[i]) + (along ? off : 0.0),
                               static_cast<double>(p.longitude_deg[i]) + (along ? 0.0 : 2.0 * off),
                               0.3, static_cast<uint32_t>(i));
                if (g.water == Water::sea)
                    deepest = std::min(deepest, g.elevation_m);
            }
        ++looked;
        wet += deepest < 0.5 * static_cast<double>(bed) ? 1 : 0;
    }
    std::sort(depths.begin(), depths.end());
    REQUIRE(depths.size() > 30);
    CAPTURE(depths.size(), depths[depths.size() / 2], depths.back(), looked, wet);
    // Earth's fjords are some hundreds of metres deep, the deepest about 2,000, and the
    // deepest trough under Antarctica's ice 3,500.
    CHECK(depths[depths.size() / 2] > 150.0F);
    CHECK(depths[depths.size() / 2] < 800.0F);
    CHECK(depths.back() < 5000.0F);
    CHECK(wet > 0.9 * looked);
}
