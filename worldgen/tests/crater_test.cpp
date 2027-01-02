#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <vector>

#include "craters.h"
#include "grid.h"
#include "made.h"
#include "stages.h"
#include "worldgen/generator.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

constexpr double kEarth = 9.81;
const double kAt45 = std::sqrt(0.5);

Hole falls(const Impactor& body, double sea_m = 0.0) {
    return hole_of(through_the_air(body, kEarth, sea_m), body.density, body.sine, kEarth);
}

WorldAtlas struck(uint64_t seed, double rate) {
    WorldSpec spec;
    spec.seed = seed;
    spec.planet.impact_rate = rate;
    return made(spec);
}

}  // namespace

TEST_CASE("known impacts leave craters of about the right size", "[worldgen][craters]") {
    // Meteor Crater in Arizona: 50 m of iron at 13 to 20 km/s, 1.2 km wide and 170 m deep now.
    const Hole arizona = falls({50.0, 7800.0, 15000.0, kAt45});
    CHECK(arizona.across_km > 0.9);
    CHECK(arizona.across_km < 1.8);
    CHECK(arizona.depth_m > 170.0);
    // Tunguska: some 60 m of stone burst in the air.
    CHECK(falls({60.0, 3000.0, 15000.0, kAt45}).across_km == 0.0);
    // Ries: about 1.5 km of stone, 24 km. Chicxulub: 10 to 17 km, about 180 to 200 km.
    const Hole ries = falls({1500.0, 2700.0, 20000.0, kAt45});
    CHECK(ries.across_km > 15.0);
    CHECK(ries.across_km < 30.0);
    const Hole chicxulub = falls({14000.0, 2700.0, 20000.0, kAt45});
    CHECK(chicxulub.across_km > 130.0);
    CHECK(chicxulub.across_km < 230.0);
    // Deep water takes most of the force of a small one.
    const Impactor stone{300.0, 3000.0, 17000.0, kAt45};
    CHECK(falls(stone, 4000.0).across_km < 0.3 * falls(stone).across_km);
    // On the Moon the walls slide in from about 15 to 20 km on.
    CHECK(complex_from_km(1.62) > 15.0);
    CHECK(complex_from_km(1.62) < 20.0);
}

TEST_CASE("a crater is a hole with a raised rim and no steps", "[worldgen][craters]") {
    for (const double size_m : {60.0, 200.0, 1000.0, 10000.0}) {
        const Hole hole = falls({size_m, 7800.0, 18000.0, kAt45});
        REQUIRE(hole.across_km > 0.3);
        const double radius = 0.5 * hole.across_km;
        double lowest = 0.0, highest = 0.0, before = lift_of(hole, 0.0, kEarth).height_m;
        for (int k = 1; k <= 9000; ++k) {
            const double off = radius * k / 3000.0;
            const Lift at = lift_of(hole, off, kEarth);
            CAPTURE(size_m, k);
            REQUIRE(std::abs(at.height_m - before) < 0.02 * hole.depth_m);
            // The slope is the one that the heights have.
            const double near = 1.0e-4 * radius;
            const double rise = (lift_of(hole, off + near, kEarth).height_m -
                                 lift_of(hole, off - near, kEarth).height_m) /
                                (2.0 * near);
            if (k != 3000)
                REQUIRE(std::abs(at.rise_m_km - rise) < 0.02 * hole.depth_m / radius);
            lowest = std::min(lowest, at.height_m);
            highest = std::max(highest, at.height_m);
            before = at.height_m;
        }
        CHECK(std::abs(highest - hole.rim_m) < 0.01 * hole.depth_m);
        CHECK(std::abs(highest - lowest - hole.depth_m) < 0.02 * hole.depth_m);
        CHECK(lift_of(hole, reach_km(hole), kEarth).height_m < 1.1);
    }
}

TEST_CASE("more impacts leave more craters, and time wears them down", "[worldgen][craters]") {
    const WorldAtlas none = struck(4, 0.0);
    CHECK(none.craters.size() == 0);
    const Grid grid = build_grid(none.spec.base_resolution, none.spec.planet.radius_km);
    const auto fall = [&](double rate) {
        WorldAtlas atlas = none;
        atlas.spec.planet.impact_rate = rate;
        strike(atlas.spec, grid, atlas);
        return atlas;
    };
    const WorldAtlas few = fall(1.0), many = fall(4.0);
    const auto wide = [](const WorldAtlas& atlas) {
        return static_cast<double>(std::count_if(atlas.craters.across_km.begin(),
                                                 atlas.craters.across_km.end(),
                                                 [](float km) { return km > 1.0F; }));
    };
    // By chance alone the ratio strays by a few hundredths.
    REQUIRE(wide(few) > 1000.0);
    CHECK(wide(many) / wide(few) > 3.6);
    CHECK(wide(many) / wide(few) < 4.4);

    const CraterLayer& c = many.craters;
    const PhysicalLayer& p = many.physical;
    double young = 0.0, old = 0.0;
    int young_count = 0, old_count = 0;
    for (std::size_t k = 0; k < c.size(); ++k) {
        REQUIRE(c.left[k] > 0.0F);
        REQUIRE(c.left[k] <= 1.0F);
        REQUIRE(many.index_at(c.latitude_deg[k], c.longitude_deg[k]) == c.cell[k]);
        const bool deep = p.surface[c.cell[k]] == static_cast<uint8_t>(Surface::ocean) &&
                          p.crust[c.cell[k]] == static_cast<uint8_t>(CrustType::oceanic);
        // None is older than the sea floor it lies on.
        if (deep)
            REQUIRE(c.age_myr[k] <= p.ocean_crust_age_myr[c.cell[k]]);
        (c.age_myr[k] < 2.0F ? young : old) += static_cast<double>(c.left[k]);
        ++(c.age_myr[k] < 2.0F ? young_count : old_count);
    }
    CHECK(young / young_count > 1.5 * old / old_count);
}

TEST_CASE("craters lie in the ground, and lakes in them stand level", "[worldgen][craters]") {
    const WorldAtlas atlas = struck(4, 2.0);
    const Terrain terrain(atlas);
    const CraterLayer& c = atlas.craters;
    int seen = 0, lakes = 0;
    for (std::size_t k = 0; k < c.size() && seen < 30; ++k) {
        // New ones on land that no river has filled. Those in valleys of ice are gone.
        const uint32_t cell = c.cell[k];
        if (atlas.physical.surface[cell] != static_cast<uint8_t>(Surface::land) ||
            c.left[k] < 0.8F || c.across_km[k] < 2.0F || c.across_km[k] > 15.0F ||
            std::isfinite(c.mud_m[k]) || atlas.physical.trough_bed_m[cell] > 0.0F ||
            atlas.physical.gorge_depth_m[cell] > 0.0F)
            continue;
        // No other one may lie on its rim.
        const double radius = 0.5 * static_cast<double>(c.across_km[k]);
        const double deg_km = 180.0 / 3.14159265 / atlas.spec.planet.radius_km;
        const double east = 1.0 / std::cos(c.latitude_deg[k] / 180.0 * 3.14159265);
        const bool crowded = [&] {
            for (std::size_t j = 0; j < c.size(); ++j)
                if (j != k && std::hypot(c.latitude_deg[j] - c.latitude_deg[k],
                                         (c.longitude_deg[j] - c.longitude_deg[k]) / east) /
                                      deg_km <
                                  2.0 * radius + static_cast<double>(c.across_km[j]))
                    return true;
            return false;
        }();
        if (crowded)
            continue;
        ++seen;
        CAPTURE(k, c.latitude_deg[k], c.longitude_deg[k], c.across_km[k]);
        double floor = 0.0, rim = 0.0, level = 0.0;
        int wet = 0;
        constexpr int kRound = 16;
        for (int q = 0; q < kRound; ++q) {
            const double turn = 2.0 * 3.14159265 * q / kRound;
            const auto at = [&](double share) {
                return terrain.at(
                    c.latitude_deg[k] + share * radius * deg_km * std::cos(turn),
                    c.longitude_deg[k] + share * radius * deg_km * east * std::sin(turn), 0.02,
                    cell);
            };
            const GroundPoint low = at(0.5), high = at(1.0);
            floor += low.elevation_m / kRound;
            rim += high.elevation_m / kRound;
            if (low.water == Water::lake) {
                if (wet++ > 0)
                    REQUIRE(low.water_level_m == level);
                level = low.water_level_m;
            }
        }
        CHECK(rim - floor > 0.35 * static_cast<double>(c.depth_m[k]));
        if (wet > 0) {
            ++lakes;
            CHECK(level < rim);
        }
    }
    REQUIRE(seen > 15);
    CHECK(lakes > 5);
}

TEST_CASE("of two craters the later one lies on top, however they are listed",
          "[worldgen][craters]") {
    const WorldAtlas none = struck(4, 0.0);
    const PhysicalLayer& p = none.physical;
    // A place on land, far from rivers and their mud, which is younger than any crater.
    uint32_t cell = 0;
    while (p.surface[cell] != static_cast<uint8_t>(Surface::land) || p.discharge_m3s[cell] > 2.0F ||
           p.elevation_m[cell] < 100.0F || p.trough_bed_m[cell] > 0.0F ||
           p.water_level_m[cell] > p.elevation_m[cell])
        ++cell;
    const double lat = p.latitude_deg[cell], lng = p.longitude_deg[cell];
    const double deg_km = 180.0 / 3.14159265 / none.spec.planet.radius_km;
    const auto two = [&](bool old_first) {
        WorldAtlas atlas = none;
        CraterLayer& c = atlas.craters;
        for (const bool old : {old_first, !old_first}) {
            c.cell.push_back(cell);
            c.latitude_deg.push_back(old ? lat : lat + 4.0 * deg_km);
            c.longitude_deg.push_back(lng);
            c.across_km.push_back(old ? 10.0F : 9.0F);
            c.depth_m.push_back(500.0F);
            c.rim_m.push_back(150.0F);
            c.left.push_back(1.0F);
            c.age_myr.push_back(old ? 20.0F : 1.0F);
            c.impactor_m.push_back(500.0F);
            c.iron.push_back(0);
            c.mud_m.push_back(-std::numeric_limits<float>::infinity());
            c.water_m.push_back(-std::numeric_limits<float>::infinity());
        }
        return atlas;
    };
    const WorldAtlas one = two(true), other = two(false);
    const Terrain a(one), b(other);
    for (double km = -6.0; km <= 10.0; km += 0.5)
        CHECK(a.at(lat + km * deg_km, lng, 0.05, cell).elevation_m ==
              b.at(lat + km * deg_km, lng, 0.05, cell).elevation_m);
    // The floor of the later one lies where the rim of the other was.
    CHECK(a.at(lat + 5.0 * deg_km, lng, 0.05, cell).elevation_m <
          a.at(lat - 5.0 * deg_km, lng, 0.05, cell).elevation_m - 200.0);
}
