#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <set>
#include <vector>

#include "made.h"
#include "worldgen/generator.h"

using namespace worldgen;
using Catch::Matchers::WithinRel;

namespace {

// Resolution 2 has 5,882 cells: a whole planet, quick enough for debug builds.
WorldSpec small_planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 2;
    return spec;
}

bool is(uint8_t stored, Boundary kind) {
    return stored == static_cast<uint8_t>(kind);
}

}  // namespace

TEST_CASE("worldgen: cells cover the whole planet", "[worldgen]") {
    WorldSpec spec = small_planet(1);
    spec.planet.radius_km = 5000.0;
    const WorldAtlas atlas = generate(spec);
    REQUIRE(atlas.cell_count() == 5882);
    double total = 0.0;
    for (const double a : atlas.physical.area_km2)
        total += a;
    REQUIRE_THAT(total, WithinRel(4.0 * 3.14159265358979 * 5000.0 * 5000.0, 0.001));
    REQUIRE_THAT(atlas.summary.surface_area_km2, WithinRel(total, 1e-12));
}

namespace {
// In six tests, as each planet takes a while.
void check_land(double wanted, uint64_t first) {
    for (uint64_t seed = first; seed < first + 6; ++seed) {
        WorldSpec spec = small_planet(seed);
        spec.surface.land_fraction = wanted;
        const WorldAtlas atlas = generate(spec);
        double dry = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            const bool ocean = atlas.physical.surface[i] == static_cast<uint8_t>(Surface::ocean);
            if (!ocean)
                dry += atlas.physical.area_km2[i];
            if (ocean)
                REQUIRE(atlas.physical.elevation_m[i] <= 0.0f);
        }
        INFO("seed " << seed << ", wanted " << wanted);
        const double got = dry / atlas.summary.surface_area_km2;
        REQUIRE(std::abs(got - wanted) <= 0.02);
        REQUIRE_THAT(atlas.summary.land_fraction, WithinRel(got, 1e-9));
    }
}
}  // namespace

TEST_CASE("worldgen: the sea leaves the requested share of land", "[worldgen]") {
    check_land(0.3, 1);
}
TEST_CASE("worldgen: the sea leaves the requested share of land on six more", "[worldgen]") {
    check_land(0.3, 7);
}
TEST_CASE("worldgen: the sea leaves as little land as requested", "[worldgen]") {
    check_land(0.1, 1);
}
TEST_CASE("worldgen: the sea leaves as little land as requested on six more", "[worldgen]") {
    check_land(0.1, 7);
}
TEST_CASE("worldgen: the sea leaves as much land as requested", "[worldgen]") {
    check_land(0.6, 1);
}
TEST_CASE("worldgen: the sea leaves as much land as requested on six more", "[worldgen]") {
    check_land(0.6, 7);
}

TEST_CASE("worldgen: boundary types follow the relative motion of the plates", "[worldgen]") {
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = made(small_planet(seed));
        const PhysicalLayer& p = atlas.physical;
        std::set<uint8_t> kinds;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            const uint8_t b = p.boundary[i];
            const float closing = p.closing_rate_cm_per_year[i];
            kinds.insert(b);
            if (is(b, Boundary::none))
                REQUIRE(closing == 0.0f);
            if (is(b, Boundary::divergent))
                REQUIRE(closing < 0.0f);
            if (is(b, Boundary::collision) || is(b, Boundary::subduction_upper) ||
                is(b, Boundary::subduction_lower))
                REQUIRE(closing > 0.0f);
        }
        INFO("seed " << seed);
        REQUIRE(kinds.size() >= 5);
    }
}

TEST_CASE("worldgen: sea floor is young at ridges and older away from them", "[worldgen]") {
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = made(small_planet(seed));
        const PhysicalLayer& p = atlas.physical;
        double elsewhere = 0.0;
        int n = 0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            if (p.crust[i] == static_cast<uint8_t>(CrustType::continental)) {
                REQUIRE(p.ocean_crust_age_myr[i] == 0.0f);
                continue;
            }
            if (is(p.boundary[i], Boundary::divergent)) {
                REQUIRE(p.ocean_crust_age_myr[i] == 0.0f);
            } else {
                elsewhere += static_cast<double>(p.ocean_crust_age_myr[i]);
                ++n;
            }
        }
        INFO("seed " << seed);
        REQUIRE(elsewhere / n > 20.0);
    }
}

TEST_CASE("worldgen: colliding continents raise mountains and rifts sink", "[worldgen]") {
    double collision = 0.0, rift = 0.0, interior = 0.0;
    int collision_n = 0, rift_n = 0, interior_n = 0;
    for (uint64_t seed = 1; seed <= 8; ++seed) {
        const WorldAtlas atlas = made(small_planet(seed));
        const PhysicalLayer& p = atlas.physical;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
            if (p.crust[i] != static_cast<uint8_t>(CrustType::continental))
                continue;
            const auto h = static_cast<double>(p.elevation_m[i]);
            if (is(p.boundary[i], Boundary::collision)) {
                collision += h;
                ++collision_n;
            } else if (is(p.boundary[i], Boundary::divergent)) {
                rift += h;
                ++rift_n;
            } else if (is(p.boundary[i], Boundary::none)) {
                interior += h;
                ++interior_n;
            }
        }
    }
    REQUIRE(collision_n > 0);
    REQUIRE(rift_n > 0);
    REQUIRE(collision / collision_n > interior / interior_n + 1000.0);
    REQUIRE(rift / rift_n < interior / interior_n - 500.0);
}

TEST_CASE("worldgen: planet settings change the planet in the expected direction", "[worldgen]") {
    const WorldAtlas earth = made(small_planet(3));

    SECTION("weaker gravity carries higher mountains") {
        WorldSpec spec = small_planet(3);
        spec.planet.surface_gravity_ms2 = 3.7;
        REQUIRE(generate(spec).summary.max_elevation_m > earth.summary.max_elevation_m + 500.0);
    }
    SECTION("sunlight falls with the square of the distance") {
        WorldSpec spec = small_planet(3);
        spec.planet.solar_distance_au = 2.0;
        const WorldAtlas far = generate(spec);
        for (std::size_t i = 0; i < far.cell_count(); i += 97)
            REQUIRE_THAT(far.physical.insolation_wm2[i] * 4.0f,
                         WithinRel(earth.physical.insolation_wm2[i], 1e-5f));
        // The rock below does not depend on the sun. The height of the land does,
        // because rain cuts valleys and a frozen planet has little of it.
        REQUIRE(far.physical.crust_thickness_km == earth.physical.crust_thickness_km);
        // Nor do coasts stay where ice has pressed the land down below the sea, which can then also
        // reach basins behind it.
        const auto sea = static_cast<uint8_t>(Surface::ocean);
        for (std::size_t i = 0; i < far.cell_count(); ++i) {
            const PhysicalLayer &a = far.physical, &b = earth.physical;
            CAPTURE(i, a.elevation_m[i], b.elevation_m[i]);
            if ((a.surface[i] == sea) != (b.surface[i] == sea))
                REQUIRE((a.still_low_m[i] + b.still_low_m[i] > 0.0F ||
                         (a.elevation_m[i] < 0.0F && b.elevation_m[i] < 0.0F)));
            if (a.surface[i] == sea && b.surface[i] == sea && a.still_low_m[i] == 0.0F &&
                b.still_low_m[i] == 0.0F)
                REQUIRE(a.elevation_m[i] == b.elevation_m[i]);
        }
    }
    SECTION("more tilt brings more yearly sunlight to the poles") {
        WorldSpec spec = small_planet(3);
        spec.planet.axial_tilt_degrees = 45.0;
        const WorldAtlas tilted = generate(spec);
        const std::size_t pole = earth.index_at(89.9, 0.0);
        const std::size_t equator = earth.index_at(0.0, 0.0);
        REQUIRE(tilted.physical.insolation_wm2[pole] > earth.physical.insolation_wm2[pole]);
        REQUIRE(tilted.physical.insolation_wm2[equator] < earth.physical.insolation_wm2[equator]);
    }
}

TEST_CASE("worldgen: annual sunlight matches known values for Earth", "[worldgen]") {
    // Global mean is a quarter of the solar constant for any tilt. The equator
    // gets about 417 W/m2 and the poles about 173.
    const WorldAtlas atlas = made(small_planet(1));
    double sum = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i)
        sum += static_cast<double>(atlas.physical.insolation_wm2[i]) * atlas.physical.area_km2[i];
    REQUIRE_THAT(sum / atlas.summary.surface_area_km2, WithinRel(1361.0 / 4.0, 0.002));
    REQUIRE_THAT(atlas.physical.insolation_wm2[atlas.index_at(0.0, 0.0)], WithinRel(417.0f, 0.01f));
    REQUIRE_THAT(atlas.physical.insolation_wm2[atlas.index_at(89.9, 0.0)],
                 WithinRel(173.0f, 0.02f));
}

TEST_CASE("worldgen: same spec same planet, other seed other planet", "[worldgen]") {
    REQUIRE(content_hash(generate(small_planet(5))) == content_hash(generate(small_planet(5))));
    REQUIRE(generate(small_planet(5)).physical.elevation_m !=
            generate(small_planet(6)).physical.elevation_m);
}

TEST_CASE("worldgen: one stage's settings do not disturb another stage", "[worldgen]") {
    const WorldAtlas base = generate(small_planet(7));

    WorldSpec more_land = small_planet(7);
    more_land.surface.land_fraction = 0.6;
    REQUIRE(generate(more_land).physical.plate == base.physical.plate);

    WorldSpec more_plates = small_planet(7);
    more_plates.surface.plate_count = 40;
    const WorldAtlas split = generate(more_plates);
    REQUIRE(split.physical.plate != base.physical.plate);
    // Seas open between plates, so other plates leave other continents, but as much of them:
    // only scraps of sea floor caught inside one, which are filled, may add up differently.
    const auto continents = [](const WorldAtlas& atlas) {
        double out = 0.0;
        for (std::size_t i = 0; i < atlas.cell_count(); ++i)
            if (atlas.physical.crust[i] == static_cast<uint8_t>(CrustType::continental))
                out += atlas.physical.area_km2[i];
        return out;
    };
    REQUIRE_THAT(continents(split), WithinRel(continents(base), 0.02));

    WorldSpec more_hits = small_planet(7);
    more_hits.planet.impact_rate = 5.0;
    const WorldAtlas struck = generate(more_hits);
    REQUIRE(struck.craters.cell.size() > base.craters.cell.size());
    REQUIRE(struck.physical.plate == base.physical.plate);
    REQUIRE(struck.physical.crust == base.physical.crust);
}

TEST_CASE("worldgen: the plate count is respected and plates cover the planet", "[worldgen]") {
    WorldSpec spec = small_planet(9);
    spec.surface.plate_count = 25;
    const WorldAtlas atlas = generate(spec);
    REQUIRE(atlas.plates.size() == 25);
    double total = 0.0;
    for (const Plate& p : atlas.plates) {
        REQUIRE(p.area_km2 > 0.0);
        REQUIRE(p.speed_cm_per_year >= 1.0);
        REQUIRE(p.speed_cm_per_year <= 10.0);
        total += p.area_km2;
    }
    REQUIRE_THAT(total, WithinRel(atlas.summary.surface_area_km2, 1e-9));
}

TEST_CASE("worldgen: a finer grid shows the same planet", "[worldgen]") {
    // Compares each coarse cell with the average of the fine cells inside it.
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const WorldAtlas coarse = made(small_planet(seed));
        WorldSpec spec = small_planet(seed);
        spec.base_resolution = 3;
        const WorldAtlas fine = made(spec);

        std::vector<double> sum(coarse.cell_count(), 0.0);
        std::vector<int> count(coarse.cell_count(), 0);
        for (std::size_t i = 0; i < fine.cell_count(); ++i) {
            const std::size_t parent =
                coarse.index_at(static_cast<double>(fine.physical.latitude_deg[i]),
                                static_cast<double>(fine.physical.longitude_deg[i]));
            sum[parent] += static_cast<double>(fine.physical.elevation_m[i]);
            ++count[parent];
        }
        double a = 0.0, b = 0.0, aa = 0.0, bb = 0.0, ab = 0.0, n = 0.0;
        for (std::size_t i = 0; i < sum.size(); ++i) {
            if (count[i] == 0)
                continue;
            const double x = static_cast<double>(coarse.physical.elevation_m[i]);
            const double y = sum[i] / count[i];
            a += x, b += y, aa += x * x, bb += y * y, ab += x * y, n += 1.0;
        }
        const double correlation =
            (n * ab - a * b) / std::sqrt((n * aa - a * a) * (n * bb - b * b));
        INFO("seed " << seed << ", correlation " << correlation);
        REQUIRE(correlation > 0.9);
    }
}

TEST_CASE("worldgen: nothing stands higher than its weight allows", "[worldgen]") {
    // Slow plates once let volcanoes pile up to 31 km.
    for (uint64_t seed = 1; seed <= 12; ++seed) {
        const WorldAtlas atlas = made(small_planet(seed));
        INFO("seed " << seed);
        REQUIRE(atlas.summary.max_elevation_m > 3000.0);
        REQUIRE(atlas.summary.max_elevation_m < 10000.0);
    }
}
