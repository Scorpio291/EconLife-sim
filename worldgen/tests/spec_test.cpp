#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <limits>

#include "worldgen/generator.h"

using namespace worldgen;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

TEST_CASE("worldgen: a spec survives being written and read", "[worldgen]") {
    WorldSpec spec;
    spec.seed = std::numeric_limits<uint64_t>::max();
    spec.planet.surface_gravity_ms2 = 7.123456789012345;
    spec.surface.plate_count = 12;
    const WorldSpec back = spec_from_json(spec_to_json(spec));
    REQUIRE(back.seed == spec.seed);
    REQUIRE(back.planet.surface_gravity_ms2 == spec.planet.surface_gravity_ms2);
    REQUIRE(back.surface.plate_count == 12);
    REQUIRE(spec_to_json(back) == spec_to_json(spec));
}

TEST_CASE("worldgen: every problem in a spec is reported by name", "[worldgen]") {
    const char* text = R"({
        "schema_version": 1,
        "tax_rate": 0.2,
        "planet": {"radius_km": -5, "moons": 2},
        "surface": {"land_fraction": "most"}
    })";
    REQUIRE_THROWS_MATCHES(
        spec_from_json(text), WorldGenError,
        MessageMatches(ContainsSubstring("tax_rate") && ContainsSubstring("planet.moons") &&
                       ContainsSubstring("planet.radius_km") &&
                       ContainsSubstring("surface.land_fraction")));
}

TEST_CASE("worldgen: broken or outdated specs are refused", "[worldgen]") {
    for (const char* text :
         {"", "[]", "{", "{}", R"({"schema_version": 2})", R"({"schema_version": 1, "seed": -1})",
          R"({"schema_version": 1, "seed": 1.5})", R"({"schema_version": 1, "planet": 3})"}) {
        INFO(text);
        REQUIRE_THROWS_AS(spec_from_json(text), WorldGenError);
    }
}

TEST_CASE("worldgen: values set in code are checked too", "[worldgen]") {
    WorldSpec spec;
    spec.surface.land_fraction = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_THROWS_AS(generate(spec), WorldGenError);
    spec = WorldSpec{};
    spec.base_resolution = 9;
    REQUIRE_THROWS_AS(generate(spec), WorldGenError);
}
