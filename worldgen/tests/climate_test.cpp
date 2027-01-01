#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "worldgen/generator.h"

using namespace worldgen;

namespace {
WorldSpec planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return spec;
}
bool is_ocean(const PhysicalLayer& p, std::size_t i) {
    return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
}
}  // namespace

TEST_CASE("worldgen: Earth's settings give a climate like Earth's", "[worldgen]") {
    // Earth: 14 C, and 700 to 850 mm a year on land depending on the source.
    // Another map of land and sea may differ, so the bounds are wide.
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        CAPTURE(seed);
        REQUIRE(atlas.summary.mean_temperature_c > 11.0);
        REQUIRE(atlas.summary.mean_temperature_c < 17.0);
        REQUIRE(atlas.summary.mean_land_precipitation_mm > 450.0);
        REQUIRE(atlas.summary.mean_land_precipitation_mm < 1300.0);
        // The Amazon carries about 200,000 m3/s, the Rhine 2,000.
        REQUIRE(atlas.summary.largest_river_m3s > 2000.0);
        REQUIRE(atlas.summary.largest_river_m3s < 300000.0);
    }
}

TEST_CASE("worldgen: it is colder near the poles, higher up and under a dimmer star",
          "[worldgen]") {
    const WorldAtlas atlas = generate(planet(3));
    const PhysicalLayer& p = atlas.physical;
    double tropics = 0.0, polar = 0.0, high = 0.0, low = 0.0;
    int tropics_n = 0, polar_n = 0, high_n = 0, low_n = 0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        const float latitude = std::abs(p.latitude_deg[i]);
        const auto t = static_cast<double>(p.temperature_c[i]);
        if (is_ocean(p, i)) {
            (latitude < 20.0f ? tropics : polar) += latitude < 20.0f || latitude > 70.0f ? t : 0.0;
            tropics_n += latitude < 20.0f ? 1 : 0;
            polar_n += latitude > 70.0f ? 1 : 0;
        } else if (latitude < 45.0f) {
            (p.elevation_m[i] > 2000.0f ? high : low) += t;
            ++(p.elevation_m[i] > 2000.0f ? high_n : low_n);
        }
    }
    REQUIRE(tropics / tropics_n > polar / polar_n + 25.0);
    REQUIRE(high / high_n < low / low_n - 8.0);

    WorldSpec dim = planet(3);
    dim.planet.star_luminosity_solar = 0.8;
    REQUIRE(generate(dim).summary.mean_temperature_c < atlas.summary.mean_temperature_c - 10.0);
}

TEST_CASE("worldgen: water runs down to the sea or to a lake without an outlet", "[worldgen]") {
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        const PhysicalLayer& p = atlas.physical;
        double to_sea = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            CAPTURE(seed, i);
            REQUIRE(p.water_level_m[i] >= (is_ocean(p, i) ? 0.0f : p.elevation_m[i]));
            REQUIRE(p.discharge_m3s[i] >= 0.0f);
            REQUIRE(p.precipitation_mm[i] >= 0.0f);
            std::size_t at = i;
            std::size_t steps = 0;
            while (p.downstream[at] != kNowhere) {
                const std::size_t next = p.downstream[at];
                if (!is_ocean(p, next))
                    REQUIRE(p.water_level_m[next] <= p.water_level_m[at]);
                else if (at == i)
                    to_sea += static_cast<double>(p.discharge_m3s[i]);
                at = next;
                REQUIRE(++steps < atlas.cell_count());
            }
        }
        // No more water reaches the sea than falls on land.
        double rain = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            if (!is_ocean(p, i))
                rain +=
                    static_cast<double>(p.precipitation_mm[i]) * p.area_km2[i] * 1000.0 / 3.156e7;
        }
        REQUIRE(to_sea > 0.0);
        REQUIRE(to_sea < rain);
    }
}
