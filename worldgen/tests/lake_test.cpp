// Lakes smaller than a cell: hollows that the ice ages have left.

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <vector>

#include "made.h"
#include "random.h"
#include "streams.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

constexpr double kRadiusKm = 6371.0;

// The lakes of one size around some places, on a gentle plain high above the sea.
std::vector<Pond> lakes(double iced, double thawed, double mud_m, double evaporates) {
    const Streams streams(7, kRadiusKm, 120.0, 3);
    const Streams::Ground ground = [&](const Vec3& at, std::size_t, uint32_t) {
        StreamGround g;
        g.height_m = 3000.0 + 2000.0 * at.z;
        g.above_m = 3000.0;
        g.relief_m = 30.0;
        g.iced = iced;
        g.thawed = thawed;
        g.mud_m = mud_m;
        g.evaporates = evaporates;
        return g;
    };
    std::vector<Pond> out;
    for (int k = 0; k < 40; ++k) {
        const Vec3 at = normalized({1.0, 0.1 * k, 0.3});
        for (const Pond& p : streams.ponds(at, 2, 0, ground))
            out.push_back(p);
    }
    return out;
}

WorldSpec planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return spec;
}

}  // namespace

TEST_CASE("worldgen: hollows hold lakes only where ice or frost has made them", "[worldgen]") {
    const std::vector<Pond> none = lakes(0.0, 0.0, 0.0, 0.0);
    const std::vector<Pond> ice = lakes(1.0, 0.0, 0.0, 0.0);
    const std::vector<Pond> frost = lakes(0.0, 1.0, 0.0, 0.0);
    REQUIRE(none.empty());
    REQUIRE(ice.size() > 10);
    for (const Pond& p : ice) {
        REQUIRE(p.depth_m > 0.0);
        REQUIRE(p.depth_m <= 120.0);
        REQUIRE(p.shore_km > 0.0);
    }
    // Frozen ground sinks by a few metres at most.
    REQUIRE(!frost.empty());
    for (const Pond& p : frost)
        REQUIRE(p.depth_m <= 3.0);
}

TEST_CASE("worldgen: mud fills shallow lakes and dry air shrinks them", "[worldgen]") {
    const std::vector<Pond> clean = lakes(1.0, 0.0, 0.0, 0.0);
    const std::vector<Pond> muddy = lakes(1.0, 0.0, 2.0, 0.0);
    const std::vector<Pond> dry = lakes(1.0, 0.0, 0.0, 100.0);
    REQUIRE(muddy.size() < clean.size());
    REQUIRE(!muddy.empty());
    for (const Pond& p : muddy)
        REQUIRE(p.floor_m < p.level_m);
    const auto deepest = [](const std::vector<Pond>& of) {
        double most = 0.0;
        for (const Pond& p : of)
            most = std::max(most, p.depth_m);
        return most;
    };
    REQUIRE(deepest(dry) < 0.5 * deepest(clean));
}

TEST_CASE("worldgen: a river that no desert can dry up ends in a lake", "[worldgen]") {
    for (const uint64_t seed : {3u, 9u}) {
        const WorldAtlas atlas = made(planet(seed));
        const PhysicalLayer& p = atlas.physical;
        const double radius = atlas.spec.planet.radius_km;
        const double area_km2 =
            4.0 * 3.14159265 * radius * radius / static_cast<double>(atlas.cell_count());
        const auto dry_land = [&](uint32_t i) {
            return p.surface[i] != static_cast<uint8_t>(Surface::ocean);
        };
        std::vector<double> comes(atlas.cell_count(), 0.0);
        for (uint32_t i = 0; i < atlas.cell_count(); ++i) {
            const uint32_t to = p.downstream[i];
            if (to != kNowhere && dry_land(i) && dry_land(to))
                comes[to] += static_cast<double>(p.discharge_m3s[i]);
        }
        int basins = 0;
        for (uint32_t i = 0; i < atlas.cell_count(); ++i) {
            if (!dry_land(i) || p.downstream[i] != kNowhere || comes[i] == 0.0)
                continue;
            ++basins;
            if (p.water_level_m[i] > p.elevation_m[i])
                continue;
            // What the air can take in a year from open water, by Turc's rule for its warmth.
            const double warm = std::max(0.0, static_cast<double>(p.temperature_c[i]));
            const double takes_mm = 300.0 + 25.0 * warm + 0.05 * warm * warm * warm;
            CAPTURE(seed, i, comes[i]);
            CHECK(comes[i] < takes_mm * area_km2 * 1000.0 / (365.25 * 86400.0));
        }
        CHECK(basins > 20);
    }
}

TEST_CASE("worldgen: most small lakes lie where ice has been", "[worldgen]") {
    const WorldAtlas atlas = made(planet(3));
    const Terrain terrain(atlas);
    const PhysicalLayer& p = atlas.physical;
    double iced = 0.0, iced_lakes = 0.0, other = 0.0, other_lakes = 0.0;
    uint32_t near = 0;
    for (uint64_t k = 0; k < 16000; ++k) {
        const Vec3 at = random_direction(1, Stage::lakes, k);
        const GroundPoint g = terrain.at_direction(at.x, at.y, at.z, 0.5, near);
        near = g.cell;
        // Lakes as wide as a cell, in craters or along rivers have causes of their own.
        if (g.water == Water::sea || p.water_level_m[g.cell] > p.elevation_m[g.cell])
            continue;
        const bool ice = p.ice_age_ice_m[g.cell] > 0.0F;
        (ice ? iced : other) += 1.0;
        if (g.water == Water::lake)
            (ice ? iced_lakes : other_lakes) += 1.0;
    }
    CAPTURE(iced, iced_lakes, other, other_lakes);
    REQUIRE(iced > 300.0);
    // Two thirds of Earth's lakes lie in Canada and Alaska alone (Messager and others 2016).
    REQUIRE(iced_lakes / iced > 10.0 * other_lakes / other);
    REQUIRE(iced_lakes / iced > 0.01);
    REQUIRE(iced_lakes / iced < 0.15);
}

TEST_CASE("worldgen: no water stands above the land beside it", "[worldgen]") {
    const WorldAtlas atlas = made(planet(3));
    const Terrain terrain(atlas);
    const PhysicalLayer& p = atlas.physical;
    const double step = 0.03 / atlas.spec.planet.radius_km;  // 30 m
    int shores = 0, leaks = 0;
    for (uint64_t k = 0; k < 40000 && shores < 150; ++k) {
        const Vec3 at = random_direction(2, Stage::lakes, k);
        const uint32_t cell = terrain.nearest_cell(at.x, at.y, at.z);
        if (p.ice_age_ice_m[cell] < 500.0F ||
            p.surface[cell] != static_cast<uint8_t>(Surface::land))
            continue;
        GroundPoint before = terrain.at_direction(at.x, at.y, at.z, 0.03, cell);
        if (before.water != Water::lake)
            continue;
        const Vec3 way = normalized(cross(at, {0.0, 0.0, 1.0}));
        for (int s = 1; s < 1000; ++s) {
            const Vec3 next = normalized(at + way * (step * s));
            const GroundPoint now = terrain.at_direction(next.x, next.y, next.z, 0.03, before.cell);
            if (now.water != Water::lake) {
                ++shores;
                // A river that leaves the lake is the way out.
                if (now.water == Water::none && now.elevation_m < before.water_level_m - 1.0)
                    ++leaks;
                break;
            }
            before = now;
        }
    }
    CAPTURE(shores, leaks);
    REQUIRE(shores > 30);
    REQUIRE(leaks * 20 <= shores);
}
