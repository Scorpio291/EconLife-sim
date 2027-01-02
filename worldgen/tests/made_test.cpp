// First in the list, so that a run one by one makes the planets here, each in a test of its
// own, and no later test has to make six.

#include "made.h"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace worldgen;

TEMPLATE_TEST_CASE_SIG("worldgen: a planet kept on disk is the planet that was made", "[worldgen]",
                       ((int Seed), Seed), 1, 2, 3, 4, 5, 6) {
    for (const int resolution : {2, 3}) {
        WorldSpec spec;
        spec.seed = Seed;
        spec.base_resolution = resolution;
        const uint64_t first = content_hash(made(spec));
        REQUIRE(std::filesystem::exists(made_detail::place(spec)));
        REQUIRE(content_hash(made(spec)) == first);
    }
}
