// The length of the day and the thickness of the air.

#include "air.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "craters.h"
#include "made.h"
#include "worldgen/generator.h"

using namespace worldgen;
using Catch::Approx;

namespace {
PlanetSpec with(double day_hours, double air_bar) {
    PlanetSpec planet;
    planet.day_hours = day_hours;
    planet.air_bar = air_bar;
    return planet;
}
WorldSpec world(double day_hours, double air_bar) {
    WorldSpec spec;
    spec.seed = 3;
    spec.planet = with(day_hours, air_bar);
    return spec;
}
// Mean warmth between two latitudes, north and south.
double warmth(const WorldAtlas& atlas, double from, double to) {
    const PhysicalLayer& p = atlas.physical;
    double sum = 0.0, area = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        const double at = std::abs(static_cast<double>(p.latitude_deg[i]));
        if (at < from || at >= to)
            continue;
        sum += static_cast<double>(p.temperature_c[i]) * p.area_km2[i];
        area += p.area_km2[i];
    }
    return sum / area;
}
}  // namespace

TEST_CASE("worldgen: Earth's day and air leave Earth's numbers as they are", "[worldgen]") {
    const PlanetSpec earth;
    REQUIRE(spin_of(earth) == 1.0);
    REQUIRE(lapse_k_per_km(earth) == Approx(4.5));
    REQUIRE(thick_air_warms_k(earth, 254.6) == Approx(0.0).margin(1e-9));
    REQUIRE(carries_warmth(earth) == 1.0);
    REQUIRE(sinks_at(earth, 36.8) == Approx(36.8));
    REQUIRE(rises_at(earth, 20.0) == Approx(20.0));
    const Belts belts = belts_of(earth);
    REQUIRE(belts.at_deg.size() == 4);
    REQUIRE(belts(0.0) == Approx(1012.9));
    REQUIRE(belts(36.8) == Approx(1018.2));
    REQUIRE(belts(62.9) == Approx(996.6));
    REQUIRE(belts(90.0) == Approx(1004.7));
}

TEST_CASE("worldgen: a short day makes narrow belts of wind, and a long one wide belts",
          "[worldgen]") {
    // Hill, Bordoni and Mitchell (2022): about as the root of the day's length, but never as
    // far as the pole.
    REQUIRE(sinks_at(with(12.0, 1.0), 36.8) == Approx(36.8 / std::sqrt(2.0)).margin(2.0));
    double before = 0.0;
    std::size_t belts = 100;
    for (const double day : {6.0, 12.0, 24.0, 48.0, 96.0, 240.0}) {
        CAPTURE(day);
        const double at = sinks_at(with(day, 1.0), 36.8);
        REQUIRE(at > before);
        REQUIRE(at < 90.0);
        before = at;
        const Belts b = belts_of(with(day, 1.0));
        REQUIRE(b.at_deg.size() <= belts);
        REQUIRE(b.at_deg.back() == 90.0);
        for (std::size_t k = 1; k < b.at_deg.size(); ++k)
            REQUIRE(b.at_deg[k] > b.at_deg[k - 1]);
        belts = b.at_deg.size();
    }
    REQUIRE(belts_of(with(6.0, 1.0)).at_deg.size() > 5);
    REQUIRE(belts_of(with(240.0, 1.0)).at_deg.size() == 3);
}

TEST_CASE("worldgen: twice the nitrogen warms a planet by about 4 degrees", "[worldgen]") {
    // Goldblatt and others (2009): 4.4 K.
    REQUIRE(thick_air_warms_k(with(24.0, 2.0), 254.6) == Approx(4.4).margin(0.1));
    REQUIRE(thick_air_warms_k(with(24.0, 0.5), 254.6) < -3.0);
    // Dry air cools by 9.8 K with each km and the wettest by about 3.5.
    const double thick = lapse_k_per_km(with(24.0, 4.0)) / 4.5;
    const double thin = lapse_k_per_km(with(24.0, 0.25)) / 4.5;
    REQUIRE(thick > 1.1);
    REQUIRE(thick < 2.0);
    REQUIRE(thin < 0.9);
    REQUIRE(thin > 0.5);
}

TEST_CASE("worldgen: poles are warmer where days are long or the air is thick", "[worldgen]") {
    const auto contrast = [](const WorldAtlas& atlas) {
        return warmth(atlas, 0.0, 20.0) - warmth(atlas, 65.0, 90.0);
    };
    const WorldAtlas earth = made(world(24.0, 1.0));
    REQUIRE(contrast(made(world(96.0, 1.0))) < contrast(earth) - 3.0);
    REQUIRE(contrast(made(world(8.0, 1.0))) > contrast(earth) + 3.0);
    const WorldAtlas thick = made(world(24.0, 4.0));
    REQUIRE(contrast(thick) < contrast(earth) - 1.0);
    REQUIRE(thick.summary.mean_temperature_c > earth.summary.mean_temperature_c + 5.0);
}

TEST_CASE("worldgen: winds move the rain about but cannot make more of it", "[worldgen]") {
    // Heat lifts the water, and the sun gives no more of it where the planet turns faster.
    const auto yearly = [](const WorldAtlas& atlas) {
        const PhysicalLayer& p = atlas.physical;
        double sum = 0.0, area = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            sum += static_cast<double>(p.precipitation_mm[i]) * p.area_km2[i];
            area += p.area_km2[i];
        }
        return sum / area;
    };
    const double earth = yearly(made(world(24.0, 1.0)));
    for (const double day : {8.0, 96.0}) {
        CAPTURE(day);
        REQUIRE(yearly(made(world(day, 1.0))) == Approx(earth).epsilon(0.05));
    }
    // Thick air takes the heat itself.
    REQUIRE(yearly(made(world(24.0, 4.0))) < 0.8 * earth);
}

TEST_CASE("worldgen: thin air lets smaller meteors through", "[worldgen]") {
    Impactor stone;
    stone.size_m = 60.0;
    stone.density = 3000.0;
    stone.speed_ms = 17000.0;
    stone.sine = 0.707;
    const double thin = through_the_air(stone, 9.81, 0.0, 0.25).speed_ms;
    REQUIRE(thin > through_the_air(stone, 9.81, 0.0, 1.0).speed_ms);
    REQUIRE(thin > through_the_air(stone, 9.81, 0.0, 4.0).speed_ms);
}
