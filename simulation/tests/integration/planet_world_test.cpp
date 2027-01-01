// A game played on a planet from the standalone generator in worldgen/.
//
// Making the planet is the slow part, so all tests share one.

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/tick/thread_pool.h"
#include "core/world_gen/h3_utils.h"
#include "core/world_gen/planet_region.h"
#include "core/world_gen/world_generator.h"
#include "modules/game_bootstrap.h"
#include "modules/persistence/persistence_module.h"
#include "worldgen/generator.h"

using namespace econlife;

namespace {

// Land at both poles and in between.
std::shared_ptr<const worldgen::WorldAtlas> planet() {
    static const auto made = [] {
        worldgen::WorldSpec spec;
        spec.seed = 3;
        spec.base_resolution = static_cast<int>(kPlanetResolution);
        return std::make_shared<const worldgen::WorldAtlas>(worldgen::generate(spec));
    }();
    return made;
}

bool is_ocean(const worldgen::WorldAtlas& atlas, std::size_t i) {
    return atlas.physical.surface[i] == static_cast<uint8_t>(worldgen::Surface::ocean);
}

// Wood and stone are everywhere that trees and the right rock are; the rest is ore.
bool is_ore(const ResourceDeposit& d) {
    switch (d.type) {
        case ResourceType::IronOre:
        case ResourceType::Copper:
        case ResourceType::Bauxite:
        case ResourceType::Lithium:
        case ResourceType::Coal:
        case ResourceType::CrudeOil:
        case ResourceType::NaturalGas:
        case ResourceType::Gold:
        case ResourceType::Uranium:
        case ResourceType::Potash:
        case ResourceType::PlatinumGroupMetals:
            return true;
        default:
            return false;
    }
}

// The rest are the built-in generator's own: sand, gravel, sunlight, wind and heat.
bool from_the_planet(const ResourceDeposit& d) {
    return is_ore(d) || d.type == ResourceType::LimestoneSilica || d.type == ResourceType::Timber;
}

uint64_t people(const WorldState& world) {
    uint64_t sum = 0;
    for (const Province& p : world.provinces)
        sum += p.demographics.total_population;
    return sum;
}

}  // namespace

TEST_CASE("planet: provinces are what the planet says they are", "[integration][planet]") {
    const auto atlas = planet();
    static const uint64_t before = worldgen::content_hash(*atlas);
    WorldGeneratorConfig config{};
    config.seed = 7;
    config.npc_count = 200;
    config.planet = atlas;
    // Once for all the sections below, which only read it.
    static const WorldState world = WorldGenerator::generate(config);
    REQUIRE(world.provinces.size() == config.province_count);

    std::vector<H3Index> reached{world.provinces[0].h3_index};
    for (std::size_t k = 0; k < reached.size(); ++k) {
        for (const H3Index n : h3_utils::grid_neighbors(reached[k])) {
            if (world.h3_province_map.count(n) != 0 &&
                std::find(reached.begin(), reached.end(), n) == reached.end())
                reached.push_back(n);
        }
    }
    CHECK(reached.size() == world.provinces.size());  // one piece of land

    std::size_t ores = 0;
    for (const Province& p : world.provinces) {
        CAPTURE(p.id);
        const std::size_t i = atlas->index_of(p.h3_index);
        CHECK_FALSE(is_ocean(*atlas, i));
        CHECK(p.geography.latitude == atlas->physical.latitude_deg[i]);
        CHECK(p.geography.longitude == atlas->physical.longitude_deg[i]);
        CHECK(p.geography.elevation_avg_m == atlas->physical.elevation_m[i]);
        CHECK(p.climate.temperature_avg_c == atlas->physical.temperature_c[i]);
        CHECK(p.climate.precipitation_mm == atlas->physical.precipitation_mm[i]);
        CHECK(p.climate.temperature_min_c < p.climate.temperature_avg_c);
        CHECK(p.climate.temperature_max_c > p.climate.temperature_avg_c);
        CHECK(p.geography.terrain_roughness >= 0.0f);
        CHECK(p.geography.terrain_roughness <= 1.0f);
        CHECK(p.geography.is_landlocked == (p.geography.coastal_length_km <= 0.0f));
        CHECK_FALSE(p.has_impact_crater);

        // Every ore lies in this cell or off its shore, and none was made up.
        std::size_t at_hand = 0;
        for (std::size_t d = 0; d < atlas->deposits.size(); ++d) {
            const uint32_t cell = atlas->deposits.cell[d];
            if (cell == i ||
                (is_ocean(*atlas, cell) &&
                 h3_utils::shared_border_km(atlas->physical.cell[cell], p.h3_index) > 0.0f))
                ++at_hand;
        }
        std::size_t here = 0;
        for (const ResourceDeposit& d : p.deposits) {
            CHECK(d.quantity >= 0.0);
            CHECK(d.quality >= 0.0f);
            CHECK(d.quality <= 1.0f);
            CHECK(d.depth < 1.0f);
            if (is_ore(d))
                ++here;
        }
        CHECK(here <= at_hand);
        ores += here;
    }
    CHECK(ores > 0);

    SECTION("the same again, and the planet is left as it was") {
        const WorldState again = WorldGenerator::generate(config);
        CHECK(PersistenceModule::serialize(again) == PersistenceModule::serialize(world));
        CHECK(worldgen::content_hash(*atlas) == before);
    }

    SECTION("another economy on the same ground") {
        WorldGeneratorConfig other = config;
        other.seed = 8;
        other.npc_count = 400;
        other.planet_start = {static_cast<double>(world.provinces[0].geography.latitude),
                              static_cast<double>(world.provinces[0].geography.longitude)};
        const WorldState rich = WorldGenerator::generate(other);
        const Province& was = world.provinces[0];
        const auto now =
            std::find_if(rich.provinces.begin(), rich.provinces.end(),
                         [&](const Province& p) { return p.h3_index == was.h3_index; });
        REQUIRE(now != rich.provinces.end());  // the chosen start is in the region
        CHECK(now->geography.terrain_roughness == was.geography.terrain_roughness);
        CHECK(now->demographics.total_population == was.demographics.total_population);
        const auto ore_tonnes = [](const Province& p) {
            std::vector<double> out;
            for (const ResourceDeposit& d : p.deposits) {
                if (is_ore(d))
                    out.push_back(d.quantity);
            }
            return out;
        };
        CHECK(ore_tonnes(*now) == ore_tonnes(was));
        CHECK(worldgen::content_hash(*atlas) == before);
    }

    SECTION("an earlier period has fewer people") {
        WorldGeneratorConfig medieval = config;
        medieval.eras_directory = resolve_base_game_paths(find_base_game_root()).eras_dir;
        medieval.planet_start = {static_cast<double>(world.provinces[0].geography.latitude),
                                 static_cast<double>(world.provinces[0].geography.longitude)};
        WorldGeneratorConfig modern = medieval;
        medieval.starting_era = 5;
        modern.starting_era = 8;
        CHECK(people(WorldGenerator::generate(medieval)) <
              people(WorldGenerator::generate(modern)));
    }

    SECTION("deposits hold the planet's tonnes, in every period") {
        // Every ore of the planet by size, as the game should show it at this richness.
        WorldGeneratorConfig rich = config;
        rich.eras_directory = resolve_base_game_paths(find_base_game_root()).eras_dir;
        rich.planet_start = {static_cast<double>(world.provinces[0].geography.latitude),
                             static_cast<double>(world.provinces[0].geography.longitude)};
        rich.resource_richness = 1.5f;
        const auto& on_planet = atlas->deposits.ore_tonnes;
        for (const uint8_t era : {uint8_t{5}, uint8_t{6}, uint8_t{8}}) {
            CAPTURE(static_cast<int>(era));
            rich.starting_era = era;
            const WorldState w = WorldGenerator::generate(rich);
            double least = 1.0e300;
            double most = 0.0;
            for (const Province& p : w.provinces) {
                for (const ResourceDeposit& d : p.deposits) {
                    CAPTURE(static_cast<int>(d.type));
                    CHECK((d.unit == StockUnit::Tonnes) == from_the_planet(d));
                    CHECK(d.quantity_remaining == d.quantity);
                    if (!is_ore(d))
                        continue;
                    CHECK(std::any_of(on_planet.begin(), on_planet.end(),
                                      [&](double t) { return t * 1.5 == d.quantity; }));
                    least = std::min(least, d.quantity);
                    most = std::max(most, d.quantity);
                }
            }
            CHECK(most > 100.0 * least);  // nothing is cut to one size
        }
    }

    SECTION("the far south freezes like the far north") {
        bool polar = false;
        for (std::size_t i = 0; i < atlas->cell_count() && !polar; ++i)
            polar = !is_ocean(*atlas, i) && atlas->physical.latitude_deg[i] < -75.0f;
        REQUIRE(polar);  // this planet has land there
        WorldGeneratorConfig south = config;
        south.province_count = 1;
        south.planet_start = {-85.0, 0.0};
        const WorldState cold = WorldGenerator::generate(south);
        CHECK(cold.provinces[0].geography.latitude < -66.5f);
        CHECK(cold.provinces[0].has_permafrost);
    }

    SECTION("more land than there is") {
        WorldGeneratorConfig huge = config;
        huge.province_count = static_cast<uint32_t>(atlas->cell_count());
        huge.planet_start = {0.0, 0.0};
        CHECK_THROWS_AS(WorldGenerator::generate(huge), std::invalid_argument);
    }
}

TEST_CASE("planet: a planet of another resolution is refused", "[integration][planet]") {
    worldgen::WorldSpec spec;
    spec.base_resolution = 2;
    WorldGeneratorConfig config{};
    config.planet = std::make_shared<const worldgen::WorldAtlas>(worldgen::generate(spec));
    CHECK_THROWS_AS(WorldGenerator::generate(config), std::invalid_argument);
}

TEST_CASE("planet: the game runs on a planet, now and in the Middle Ages",
          "[integration][planet]") {
    const auto atlas = planet();
    for (const uint8_t era : {uint8_t{8}, uint8_t{5}}) {
        CAPTURE(static_cast<int>(era));
        GameSetup setup{};
        setup.npc_count = 300;
        setup.planet = atlas;
        setup.declared_overrides = {"starting era"};
        setup.override_world_config = [era](WorldGeneratorConfig& c) { c.starting_era = era; };
        const auto session = create_game_session(setup);
        WorldState& world = session->world;
        ThreadPool pool(1);
        for (int day = 0; day < 60; ++day)
            session->orchestrator.execute_tick(world, pool);
        CHECK(world.current_tick == 60);
        for (const Province& p : world.provinces) {
            CAPTURE(p.id);
            CHECK(p.cohort_stats->total_population > 0);
            CHECK(std::isfinite(p.conditions.stability_score));
            for (const ResourceDeposit& d : p.deposits)
                CHECK(d.quantity_remaining <= d.quantity);
        }
        for (const RegionalMarket& m : world.regional_markets)
            REQUIRE(std::isfinite(m.spot_price));
    }
}
