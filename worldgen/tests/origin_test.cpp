// What follows from a planet's mass, suns, moons and seas.

#include "worldgen/origin.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>

#include "made.h"
#include "worldgen/generator.h"

using namespace worldgen;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {
double day_of(const OriginSpec& origin, double land = 0.29) {
    WorldSpec rest;
    rest.surface.land_fraction = land;
    return follow(origin, rest).planet.day_hours;
}
}  // namespace

TEST_CASE("worldgen: Earth's causes give Earth", "[worldgen]") {
    const Followed earth = follow(OriginSpec{});
    const PlanetSpec known;
    REQUIRE(earth.planet.radius_km == known.radius_km);
    REQUIRE(earth.planet.surface_gravity_ms2 == known.surface_gravity_ms2);
    REQUIRE(earth.planet.air_bar == known.air_bar);
    REQUIRE(earth.planet.day_hours == known.day_hours);
    REQUIRE(earth.planet.year_days == known.year_days);
    REQUIRE(earth.planet.star_luminosity_solar == known.star_luminosity_solar);
    REQUIRE(earth.moons.size() == 1);
    REQUIRE(earth.moons[0].away_km == Approx(384400.0).epsilon(0.01));
    REQUIRE(earth.moons[0].month_days == Approx(27.32).epsilon(0.01));
}

TEST_CASE("worldgen: tides lengthen the day as old mud shows that they did", "[worldgen]") {
    // Layers that tides laid down (Daher and others 2021, table 7): days of 21.9 +- 0.4 hours
    // 650 million years ago and 18.8 +- 1.1 at 2,450, with the moon at 58.2 +- 0.3 and
    // 54.6 +- 3.9 Earth radii. Nothing was fitted to them.
    OriginSpec young;
    young.age_gyr -= 0.65;
    const Followed then = follow(young);
    REQUIRE(then.planet.day_hours == Approx(21.9).margin(0.8));
    REQUIRE(then.moons[0].away_km / 6371.0 == Approx(58.2).margin(0.9));
    young.age_gyr = 4.5 - 2.45;
    REQUIRE(follow(young).planet.day_hours == Approx(18.8).margin(1.1));
    REQUIRE(follow(young).moons[0].away_km / 6371.0 == Approx(54.6).margin(3.9));
}

TEST_CASE("worldgen: moons, seas and a near sun slow a planet down", "[worldgen]") {
    const double earth = day_of({});
    OriginSpec moonless;
    moonless.moons.clear();
    REQUIRE(day_of(moonless) < 6.0);
    REQUIRE(day_of({}, 0.9) < earth - 3.0);  // little sea to rub
    REQUIRE(day_of({}, 0.05) > earth + 3.0);

    // As much light from a weaker sun means a nearer one, which pulls harder.
    OriginSpec orange;
    orange.sun_mass = 0.8;
    orange.distance_au = 0.66;
    REQUIRE(day_of(orange) > earth + 10.0);
    REQUIRE(follow(orange).planet.year_days ==
            Approx(365.25 * std::sqrt(0.66 * 0.66 * 0.66 / 0.8)));
}

TEST_CASE("worldgen: a heavy planet is larger and has more weight and air", "[worldgen]") {
    OriginSpec heavy;
    heavy.mass_earths = 3.0;
    const PlanetSpec planet = follow(heavy).planet;
    REQUIRE(planet.radius_km == Approx(6371.0 * std::pow(3.0, 1.0 / 3.7)));
    const double gravity = planet.surface_gravity_ms2 / 9.81;
    REQUIRE(gravity > 1.5);
    REQUIRE(planet.air_bar == Approx(gravity * gravity));

    OriginSpec venus;  // its gravity and size are measured
    venus.mass_earths = 0.815;
    venus.moons.clear();
    REQUIRE(follow(venus).planet.radius_km == Approx(6052.0).epsilon(0.01));
    REQUIRE(follow(venus).planet.surface_gravity_ms2 == Approx(8.87).epsilon(0.02));
}

TEST_CASE("worldgen: a moon too heavy for its planet stops it", "[worldgen]") {
    // Both then turn as one, as Pluto and Charon do: a day is as long as a month.
    OriginSpec twin;
    twin.moons = {{8.0, 0.0}};
    const Followed both = follow(twin);
    REQUIRE(both.moons.size() == 1);
    const double stars = 1.0 / (1.0 / both.planet.day_hours + 1.0 / (24.0 * 365.25));
    REQUIRE(stars == Approx(24.0 * both.moons[0].month_days).epsilon(0.01));
}

TEST_CASE("worldgen: moons whose paths cross become one", "[worldgen]") {
    OriginSpec two;
    two.moons = {{0.3, 0.0}, {0.3, 100000.0}};
    const Followed met = follow(two);
    REQUIRE(met.moons.size() == 1);
    REQUIRE(met.moons[0].mass == Approx(0.6));
    two.moons = {{0.3, 0.0}, {0.05, 600000.0}};
    const Followed apart = follow(two);
    REQUIRE(apart.moons.size() == 2);
    REQUIRE(apart.moons[0].away_km < apart.moons[1].away_km);
}

TEST_CASE("worldgen: planets that cannot be are refused with the reason", "[worldgen]") {
    const auto refused = [](const OriginSpec& origin, const char* why) {
        REQUIRE_THROWS_MATCHES(follow(origin), WorldGenError,
                               MessageMatches(ContainsSubstring(why)));
    };
    OriginSpec near;
    near.distance_au = 0.8;
    refused(near, "boil");
    OriginSpec light;
    light.mass_earths = 0.15;
    refused(light, "blown its air away");
    OriginSpec red;
    red.sun_mass = 0.5;
    red.distance_au = 0.28;
    refused(red, "one side would always have day");
    OriginSpec great;
    great.sun_mass = 1.5;
    great.distance_au = 2.2;
    refused(great, "burns out");
    OriginSpec wrong;
    wrong.mass_earths = -1.0;
    refused(wrong, "origin.mass_earths");
}

TEST_CASE("worldgen: a file may give a planet's causes", "[worldgen]") {
    const WorldSpec spec = spec_from_json(R"({
        "schema_version": 1,
        "origin": {"mass_earths": 2.0, "moons": [{"mass": 0.5}, {"mass": 0.01, "born_at_km": 7e5}]},
        "planet": {"air_bar": 1.25}
    })");
    REQUIRE(spec.origin->moons.size() == 2);
    REQUIRE(spec.planet.radius_km > 7600.0);
    REQUIRE(spec.planet.air_bar == 1.25);  // what a file says itself counts
    const WorldSpec back = spec_from_json(spec_to_json(spec));
    REQUIRE(spec_to_json(back) == spec_to_json(spec));
    REQUIRE_FALSE(spec_from_json(R"({"schema_version": 1})").origin.has_value());
    REQUIRE_THROWS_AS(
        spec_from_json(R"({"schema_version": 1, "origin": {"moons": [{"colour": 1}]}})"),
        WorldGenError);
}

TEST_CASE("worldgen: a short year leaves less time for summer and winter", "[worldgen]") {
    const auto swing = [](double year_days) {
        WorldSpec spec;
        spec.seed = 3;
        spec.planet.year_days = year_days;
        const PhysicalLayer p = made(spec).physical;
        double sum = 0.0, area = 0.0;
        for (std::size_t i = 0; i < p.cell.size(); ++i) {
            if (std::abs(p.latitude_deg[i]) < 40.0F)
                continue;
            sum += static_cast<double>(p.warmest_month_c[i] - p.coldest_month_c[i]) * p.area_km2[i];
            area += p.area_km2[i];
        }
        return sum / area;
    };
    const double earth = swing(365.25);
    REQUIRE(swing(120.0) < 0.8 * earth);
    REQUIRE(swing(1000.0) > 1.1 * earth);
}
