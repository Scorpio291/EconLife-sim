#include "ice.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "made.h"
#include "stages.h"
#include "vec3.h"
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
        in.form.assign(n, 0.3);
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

TEST_CASE("worldgen: land rises slowly when the ice is gone", "[worldgen]") {
    Island island(-15.0F, 1.0F);
    const Island thaw(20.0F, 1.0F);
    island.in.warm = &thaw.climate;
    const IceAges ages = follow_ice(island.grid, island.in);
    double ice_m = 0.0, low_m = 0.0, shore_m = 0.0;
    for (std::size_t i = 0; i < island.grid.size(); ++i) {
        if (island.grid.latitude_deg[i] < 70.0) {
            REQUIRE(ages.still_low_m[i] < 1.0);
            REQUIRE(ages.old_shore_m[i] < 1.0);
        }
        if (ages.thickest_m[i] > ice_m) {
            ice_m = ages.thickest_m[i];
            low_m = ages.still_low_m[i];
            shore_m = ages.old_shore_m[i];
        }
    }
    CAPTURE(ice_m, low_m, shore_m);
    // By the Gulf of Bothnia some 3 km of ice have left 90 to 130 m still to rise, and a shore
    // 286 m above the sea (Poutanen and Steffen 2014).
    REQUIRE(ice_m > 2000.0);
    CHECK(low_m / ice_m > 0.02);
    CHECK(low_m / ice_m < 0.05);
    CHECK(shore_m / ice_m > 0.05);
    CHECK(shore_m / ice_m < 0.2);

    // Ice that is still there holds the ground down: that is the height it has.
    const Island cold(-15.0F, 1.0F);
    for (const double low : follow_ice(cold.grid, cold.in).still_low_m)
        REQUIRE(low < 20.0);
}

TEST_CASE("worldgen: the sea lies over land that is still low after the ice", "[worldgen]") {
    const WorldAtlas atlas = planet(3);
    const PhysicalLayer& p = atlas.physical;
    const Grid grid = build_grid(3, atlas.spec.planet.radius_km);
    int emerging = 0, risen = 0;
    for (uint32_t i = 0; i < grid.size(); ++i) {
        REQUIRE(p.still_low_m[i] >= 0.0F);
        if (sea(p, i)) {
            REQUIRE(p.elevation_m[i] <= 0.0F);
            emerging += p.elevation_m[i] + p.still_low_m[i] > 0.0F ? 1 : 0;
            continue;
        }
        if (p.old_shore_m[i] <= std::max(0.0F, p.elevation_m[i]))
            continue;
        // The sea has been here, so it came in from a neighbour.
        ++risen;
        bool way = false;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const uint32_t b = grid.neighbor[e];
            way = way || sea(p, b) || p.old_shore_m[b] > p.elevation_m[b];
        }
        REQUIRE(way);
    }
    CAPTURE(emerging, risen);
    CHECK(risen > 5);
    CHECK(emerging > 0);
}

TEST_CASE("worldgen: ice digs valleys deeper in rough land, and none in flat land", "[worldgen]") {
    const auto deepest_m = [](double rough_m) {
        Island land(-5.0F, 3.0F);
        const Grid& grid = land.grid;
        for (uint32_t i = 0; i < grid.size(); ++i) {
            if (land.in.ocean[i] != 0)
                continue;
            land.in.rough_m[i] = rough_m;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                if (grid.latitude_deg[grid.neighbor[e]] < grid.latitude_deg[i])
                    land.in.downstream[i] = grid.neighbor[e];
        }
        const IceAges ages = follow_ice(grid, land.in);
        double most = 0.0;
        for (const double m2 : ages.bed_m2)
            most = std::max(most, std::sqrt(1.5 * 0.3 * m2));
        return most;
    };
    const double flat = deepest_m(0.0), hills = deepest_m(100.0), mountains = deepest_m(600.0);
    CAPTURE(flat, hills, mountains);
    CHECK(flat < 0.1 * mountains);
    CHECK(hills < 0.5 * mountains);
    CHECK(mountains > 300.0);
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
    std::vector<uint32_t> above(atlas.cell_count(), kNowhere);  // the largest river into a cell
    for (uint32_t c = 0; c < atlas.cell_count(); ++c) {
        const uint32_t to = p.downstream[c];
        if (to != kNowhere && p.discharge_m3s[c] > 2.0F &&
            (above[to] == kNowhere || p.discharge_m3s[c] > p.discharge_m3s[above[to]]))
            above[to] = c;
    }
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
        // Across the middle of the cell there must be sea as deep as that, or nearly. Where a
        // river begins there, so does its trough, and it is as deep a little farther down.
        const Vec3 look = normalized(terrain.river_course(static_cast<uint32_t>(i), above[i],
                                                          above[i] == kNowhere ? 0.35 : 0.5));
        const double lat = std::asin(look.z) * 180.0 / kPi;
        const double lng = std::atan2(look.y, look.x) * 180.0 / kPi;
        double deepest = 0.0;
        for (int k = -60; k <= 60; ++k)
            for (const bool along : {false, true}) {
                const double off = 0.004 * k;
                const GroundPoint g =
                    terrain.at(lat + (along ? off : 0.0), lng + (along ? 0.0 : 2.0 * off), 0.3,
                               static_cast<uint32_t>(i));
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
