// Seas that open where plates move apart.

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "grid.h"
#include "made.h"
#include "stages.h"

using namespace worldgen;

namespace {

void check_seas(uint64_t seed) {
    double wide_seas = 0.0, open_there = 0.0, expected_km = 0.0, found_km = 0.0;
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    const WorldAtlas atlas = made(spec);
    const PhysicalLayer& p = atlas.physical;
    const Grid grid = build_grid(spec.base_resolution, spec.planet.radius_km);
    std::vector<uint32_t> continents;
    for (uint32_t i = 0; i < grid.size(); ++i)
        if (p.crust[i] == static_cast<uint8_t>(CrustType::continental))
            continents.push_back(i);
    const NearestSource nearest =
        nearest_source(grid, continents, [](uint32_t, uint32_t) { return true; });
    for (uint32_t i = 0; i < grid.size(); ++i) {
        if (p.boundary[i] != static_cast<uint8_t>(Boundary::divergent))
            continue;
        uint16_t other = p.plate[i];
        int plates = 1;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            if (p.plate[grid.neighbor[e]] != p.plate[i] && p.plate[grid.neighbor[e]] != other) {
                other = p.plate[grid.neighbor[e]];
                ++plates;
            }
        if (plates != 2)
            continue;  // three plates meet
        const double opened_km = -10.0 * static_cast<double>(p.closing_rate_cm_per_year[i]) *
                                 moving_myr(seed, p.plate[i], other);
        const double half_km = 0.5 * (opened_km - kBreaksAfterKm);
        if (half_km < 300.0)
            continue;
        wide_seas += 1.0;
        open_there += nearest.distance[i] > 0.0 ? 1.0 : 0.0;
        // A third plate can hold land nearer by than this sea is wide.
        expected_km += std::min(half_km, 600.0);
        found_km += std::min(nearest.distance[i], 600.0);
    }
    INFO(wide_seas << " cells, sea at " << open_there << ", " << found_km << " of " << expected_km
                   << " km");
    REQUIRE(wide_seas > 100.0);
    // Crust that fills the last of a small closed sea, and coasts that stray, take some.
    CHECK(open_there > 0.95 * wide_seas);
    CHECK(found_km > 0.7 * expected_km);
}

}  // namespace

// In two tests, as each planet takes a while.
TEST_CASE("worldgen: seas open between plates as wide as these have moved apart", "[worldgen]") {
    check_seas(633456);
}
TEST_CASE("worldgen: seas open as wide as plates have moved apart on one more", "[worldgen]") {
    check_seas(15);
}
