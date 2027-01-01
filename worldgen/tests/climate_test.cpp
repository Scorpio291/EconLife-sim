#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "store.h"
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

TEST_CASE("worldgen: months surround the year, and rivers have their seasons", "[worldgen]") {
    const WorldAtlas atlas = generate(planet(2));
    const PhysicalLayer& p = atlas.physical;
    double seasonal = 0.0, rivers = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        CAPTURE(i);
        REQUIRE(p.coldest_month_c[i] <= p.temperature_c[i] + 0.01f);
        REQUIRE(p.temperature_c[i] <= p.warmest_month_c[i] + 0.01f);
        REQUIRE(p.driest_month_mm[i] * 12.0f <= p.precipitation_mm[i] * 1.001f);
        REQUIRE(p.precipitation_mm[i] <= p.wettest_month_mm[i] * 12.0f * 1.001f);
        REQUIRE(p.low_flow_m3s[i] <= p.discharge_m3s[i] * 1.001f);
        REQUIRE(p.discharge_m3s[i] <= p.high_flow_m3s[i] * 1.001f);
        REQUIRE((p.climate_zone[i] == static_cast<uint8_t>(ClimateZone::sea)) == is_ocean(p, i));
        if (p.discharge_m3s[i] > 500.0f) {
            rivers += 1.0;
            seasonal += p.high_flow_m3s[i] > 2.0f * p.low_flow_m3s[i] ? 1.0 : 0.0;
        }
    }
    REQUIRE(rivers > 0.0);
    REQUIRE(seasonal > 0.5 * rivers);
}

TEST_CASE("worldgen: without a tilt there are no seasons", "[worldgen]") {
    WorldSpec upright = planet(1);
    upright.base_resolution = 2;
    upright.planet.axial_tilt_degrees = 0.0;
    const PhysicalLayer p = generate(upright).physical;
    for (std::size_t i = 0; i < p.cell.size(); ++i) {
        CAPTURE(i);
        REQUIRE(p.warmest_month_c[i] - p.coldest_month_c[i] < 0.5f);
    }
}

TEST_CASE("worldgen: most planets have deserts, rainforest and land that drains inland",
          "[worldgen]") {
    // Earth: a third of the land is desert or steppe, a fifth drains inland. Another map
    // may lack one of them, so this asks for the whole of six planets.
    double land = 0.0, dry = 0.0, jungle = 0.0, inland = 0.0;
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        const PhysicalLayer& p = atlas.physical;
        double own = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            if (is_ocean(p, i))
                continue;
            own += p.area_km2[i];
            const auto zone = static_cast<ClimateZone>(p.climate_zone[i]);
            dry += zone == ClimateZone::hot_desert || zone == ClimateZone::cold_desert ||
                           zone == ClimateZone::hot_steppe || zone == ClimateZone::cold_steppe
                       ? p.area_km2[i]
                       : 0.0;
            jungle += zone == ClimateZone::rainforest ? p.area_km2[i] : 0.0;
        }
        land += own;
        inland += atlas.summary.inland_drainage_fraction * own;
    }
    CAPTURE(dry / land, jungle / land, inland / land);
    REQUIRE(dry / land > 0.1);
    REQUIRE(dry / land < 0.6);
    REQUIRE(jungle / land > 0.02);
    REQUIRE(inland / land > 0.03);
    REQUIRE(inland / land < 0.5);
}

TEST_CASE("worldgen: a lake or groundwater gives back the year's water, no more", "[worldgen]") {
    // Run the same store for as long as it takes to settle, and compare.
    const auto by_force = [](const worldgen::Year& in, double months) {
        const double kept = months > 0.0 ? std::exp(-1.0 / months) : 0.0;
        double held = 0.0;
        worldgen::Year out{};
        for (int year = 0; year < 4000; ++year) {
            for (std::size_t m = 0; m < in.size(); ++m) {
                held += in[m];
                out[m] = held > 0.0 ? (1.0 - kept) * held : 0.0;
                held -= out[m];
            }
        }
        return out;
    };
    const auto halves = [](double wet, double dry) {
        worldgen::Year y{};
        for (std::size_t m = 0; m < y.size(); ++m)
            y[m] = m < 6 ? wet : dry;
        return y;
    };
    worldgen::Year storms{};
    for (std::size_t m = 0; m < storms.size(); ++m)
        storms[m] = m % 4 == 1 ? 90.0 : -25.0;  // brings a little more than it takes
    for (const worldgen::Year& in :
         {halves(30.0, 0.0), halves(100.0, -10.0), halves(-99.0, 100.0), storms}) {
        for (const double months : {0.0, 0.1, 0.73009, 2.19028, 12.0, 300.0}) {
            CAPTURE(in[0], in[6], months);
            worldgen::Year out = in;
            worldgen::pass_store(out, months);
            const worldgen::Year settled = by_force(in, months);
            double brought = 0.0, given = 0.0;
            for (std::size_t m = 0; m < in.size(); ++m) {
                CHECK(out[m] >= 0.0);
                CHECK(std::abs(out[m] - settled[m]) < 1e-6);
                brought += in[m];
                given += out[m];
            }
            CHECK(std::abs(given - brought) < 1e-9 * 1200.0);
        }
    }
    // A lake that hardly spills holds its water for ages, and spills evenly.
    worldgen::Year ages = halves(100.0, -99.0);
    worldgen::pass_store(ages, 1.0e18);
    for (const double q : ages)
        CHECK(std::abs(q - 0.5) < 1e-3);
    worldgen::Year dry = halves(10.0, -11.0);
    worldgen::pass_store(dry, 3.0);
    CHECK(dry == worldgen::Year{});
}
