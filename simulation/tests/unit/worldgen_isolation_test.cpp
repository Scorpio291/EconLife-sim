// World-generation isolation tests (WG-01).
//
// The physical world is a function of the seed and the physical settings. Who lives on
// it, and when, must not move the ore. These tests hold that line, together with its
// counterpart: a setting that is accepted has an effect, and one that has none is refused.

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdio>
#include <fstream>
#include <functional>
#include <ios>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/world_gen/world_generator.h"
#include "core/world_gen/worldgen_streams.h"

using namespace econlife;
using Catch::Matchers::ContainsSubstring;

namespace {

// Every physical field of every province, with floats written exactly.
std::string physical_dump(const WorldState& world) {
    std::ostringstream o;
    o << std::hexfloat;
    const auto put = [&](const char* name, auto v) { o << ' ' << name << '=' << v; };
    for (const auto& p : world.provinces) {
        const auto& g = p.geography;
        const auto& c = p.climate;
        o << "province " << p.id << " cell " << p.h3_index << '\n';
        put("lat", g.latitude);
        put("lng", g.longitude);
        put("area", g.area_km2);
        put("elev", g.elevation_avg_m);
        put("rough", g.terrain_roughness);
        put("forest", g.forest_coverage);
        put("arable", g.arable_land_fraction);
        put("coast", g.coastal_length_km);
        put("landlocked", g.is_landlocked);
        put("port", g.port_capacity);
        put("river", g.river_access);
        put("endorheic", g.is_endorheic);
        put("delta", g.is_delta);
        put("snowmelt", g.snowmelt_fed);
        put("fan", g.has_alluvial_fan);
        put("artesian", g.has_artesian_spring);
        put("oasis", g.is_oasis);
        put("groundwater", g.groundwater_reserve);
        put("snowpack", g.snowpack_contribution);
        put("spring", g.spring_flow_index);
        put("regime", static_cast<int>(g.river_flow_regime));
        o << '\n';
        put("koppen", static_cast<int>(c.koppen_zone));
        put("t_avg", c.temperature_avg_c);
        put("t_min", c.temperature_min_c);
        put("t_max", c.temperature_max_c);
        put("precip", c.precipitation_mm);
        put("seasonality", c.precipitation_seasonality);
        put("drought", c.drought_vulnerability);
        put("flood", c.flood_vulnerability);
        put("wildfire", c.wildfire_vulnerability);
        put("continentality", c.continentality);
        put("enso", c.enso_susceptibility);
        put("cold_current", c.cold_current_adjacent);
        put("monsoon", c.is_monsoon);
        o << '\n';
        put("tectonic", static_cast<int>(p.tectonic_context));
        put("rock", static_cast<int>(p.rock_type));
        put("geology", static_cast<int>(p.geology_type));
        put("stress", p.tectonic_stress);
        put("plate_age", p.plate_age);
        put("soil", static_cast<int>(p.soil_type));
        put("productivity", p.agricultural_productivity);
        put("karst", p.has_karst);
        put("permafrost", p.has_permafrost);
        put("fjord", p.has_fjord);
        put("crater_km", p.impact_crater_diameter_km);
        put("loess", p.has_loess);
        put("salt_flat", p.is_salt_flat);
        put("fish", p.fisheries.carrying_capacity);
        o << '\n';
        for (const auto& d : p.deposits) {
            o << "  deposit";
            put("id", d.id);
            put("type", static_cast<int>(d.type));
            put("quantity", d.quantity);
            put("quality", d.quality);
            put("depth", d.depth);
            put("access", d.accessibility);
            put("depletion", d.depletion_rate);
            put("remaining", d.quantity_remaining);
            put("era", static_cast<int>(d.era_unlock));
            o << '\n';
        }
    }
    return o.str();
}

WorldGeneratorConfig base_config(uint64_t seed) {
    WorldGeneratorConfig config{};
    config.seed = seed;
    config.npc_count = 60;
    config.commentary_depth = CommentaryDepth::none;
    return config;
}

struct LoadResult {
    bool ok = false;
    std::string error;
    WorldGeneratorConfig config{};
};

LoadResult load_scenario(const std::string& json) {
    const std::string path = "test_worldgen_isolation_scenario.json";
    {
        std::ofstream out(path);
        out << json;
    }
    LoadResult result;
    result.ok = WorldGeneratorConfig::load_from_json(path, result.config, &result.error);
    std::remove(path.c_str());
    return result;
}

double total_tonnage(const WorldState& world, ResourceType type) {
    double total = 0.0;
    for (const auto& p : world.provinces)
        for (const auto& d : p.deposits)
            if (d.type == type)
                total += static_cast<double>(d.quantity);
    return total;
}

}  // namespace

// ===========================================================================
// Isolation: period and people never touch the physical world
// ===========================================================================

TEST_CASE("Worldgen isolation: era, NPC count and founding mode leave the planet identical",
          "[world_gen][isolation][scenario]") {
    const std::map<std::string, std::function<void(WorldGeneratorConfig&)>> changes = {
        {"medieval start", [](auto& c) { c.starting_era = 5; }},
        {"neolithic start", [](auto& c) { c.starting_era = 1; }},
        {"more NPCs", [](auto& c) { c.npc_count = 75; }},
        {"no NPCs", [](auto& c) { c.npc_count = 0; }},
        {"founding seed", [](auto& c) { c.founding_seed_mode = true; }},
        {"with commentary", [](auto& c) { c.commentary_depth = CommentaryDepth::full; }},
    };
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        const std::string baseline = physical_dump(WorldGenerator::generate(base_config(seed)));
        for (const auto& [name, change] : changes) {
            WorldGeneratorConfig config = base_config(seed);
            change(config);
            INFO("seed " << seed << ", " << name);
            REQUIRE(physical_dump(WorldGenerator::generate(config)) == baseline);
        }
    }
}

TEST_CASE("Worldgen isolation: the dump does see a different planet",
          "[world_gen][isolation][scenario]") {
    CHECK(physical_dump(WorldGenerator::generate(base_config(1))) !=
          physical_dump(WorldGenerator::generate(base_config(2))));
}

TEST_CASE("Worldgen isolation: stage streams are distinct and depend only on seed and id",
          "[world_gen][isolation]") {
    const std::vector<WorldGenStage> stages = {
        WorldGenStage::provinces,
        WorldGenStage::plates,
        WorldGenStage::atmosphere,
        WorldGenStage::hydrology,
        WorldGenStage::soils_and_biomes,
        WorldGenStage::special_features,
        WorldGenStage::age_modifiers,
        WorldGenStage::deterministic_resources,
        WorldGenStage::npcs,
        WorldGenStage::population_attractiveness,
        WorldGenStage::nations,
        WorldGenStage::nomads,
        WorldGenStage::markets,
        WorldGenStage::businesses,
        WorldGenStage::facilities,
        WorldGenStage::technology,
        WorldGenStage::premarket_genesis,
        WorldGenStage::named_features,
        WorldGenStage::province_histories,
        WorldGenStage::pre_game_events,
        WorldGenStage::loading_commentary,
        WorldGenStage::province_lore,
    };
    for (uint64_t seed : {uint64_t{0}, uint64_t{42}, uint64_t{7}}) {
        std::set<uint64_t> first_draws;
        for (WorldGenStage stage : stages) {
            const uint64_t draw = worldgen_stage_rng(seed, stage).next_u64();
            CHECK(draw == worldgen_stage_rng(seed, stage).next_u64());
            first_draws.insert(draw);
        }
        CHECK(first_draws.size() == stages.size());
    }
}

// ===========================================================================
// Every accepted setting has an effect
// ===========================================================================

TEST_CASE("Worldgen settings: deposit multipliers scale tonnage and nothing else",
          "[world_gen][scenario]") {
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        const auto base = WorldGenerator::generate(base_config(seed));
        WorldGeneratorConfig config = base_config(seed);
        config.resource_abundance_scale = 2.0f;
        config.quantity_scale_factor = 1.5f;
        const auto rich = WorldGenerator::generate(config);

        INFO("seed " << seed);
        for (ResourceType type : {ResourceType::IronOre, ResourceType::Coal, ResourceType::Copper,
                                  ResourceType::Lithium, ResourceType::PlatinumGroupMetals}) {
            const double before = total_tonnage(base, type);
            CHECK_THAT(total_tonnage(rich, type),
                       Catch::Matchers::WithinRel(before * 3.0, 1e-4) ||
                           Catch::Matchers::WithinAbs(before * 3.0, 1e-9));
        }
        REQUIRE(base.provinces.size() == rich.provinces.size());
        for (size_t i = 0; i < base.provinces.size(); ++i) {
            CHECK(base.provinces[i].deposits.size() == rich.provinces[i].deposits.size());
            CHECK(base.provinces[i].tectonic_context == rich.provinces[i].tectonic_context);
        }
    }
}

TEST_CASE("Worldgen settings: tectonic_plate_count sets the number of plates",
          "[world_gen][scenario]") {
    // plate_age is copied from the plate, so distinct ages count the plates in use.
    const auto plates_seen = [](const WorldState& w) {
        std::set<float> ages;
        for (const auto& p : w.provinces)
            ages.insert(p.plate_age);
        return ages.size();
    };
    size_t most_with_eight = 0;
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        WorldGeneratorConfig config = base_config(seed);
        config.province_count = 40;
        config.tectonic_plate_count = 1;
        CHECK(plates_seen(WorldGenerator::generate(config)) == 1);
        config.tectonic_plate_count = 8;
        const size_t seen = plates_seen(WorldGenerator::generate(config));
        CHECK(seen <= 8);
        most_with_eight = std::max(most_with_eight, seen);
    }
    CHECK(most_with_eight > 5);  // More than the automatic choice can ever give.
}

// ===========================================================================
// A setting with no effect is refused, by name
// ===========================================================================

TEST_CASE("Scenario file: a setting no stage reads is refused by name", "[world_gen][scenario]") {
    const std::map<std::string, std::string> refused = {
        {"landmass_fraction", "0.35"},
        {"climate_model", "\"full_koppen\""},
        {"prevailing_wind_direction", "\"westerly\""},
        {"archipelago_probability", "0.08"},
        {"mountain_coverage_target", "0.2"},
        {"glaciation_intensity", "1.0"},
        {"raster_resolution_override", "null"},
        {"tectonic_plate_cuont", "6"},  // a typo is refused too
    };
    for (const auto& [key, value] : refused) {
        INFO(key);
        const auto r =
            load_scenario(R"({"world_generation": {"seed": 9, ")" + key + "\": " + value + "}}");
        CHECK_FALSE(r.ok);
        CHECK_THAT(r.error, ContainsSubstring("world_generation." + key));
        CHECK(r.config.seed == WorldGeneratorConfig{}.seed);  // nothing half-applied
    }
}

TEST_CASE("Scenario file: every problem is reported at once", "[world_gen][scenario]") {
    const auto r = load_scenario(R"({
        "world_generation": {
            "province_count": -3, "resource_abundance_scale": "lots",
            "commentary_depth": "chatty", "mode": "gis", "planetary_body": "nowhere"
        },
        "economy": {}
    })");
    CHECK_FALSE(r.ok);
    for (const char* name : {"province_count", "resource_abundance_scale", "commentary_depth",
                             "mode", "planetary_body", "economy"})
        CHECK_THAT(r.error, ContainsSubstring(name));
}

TEST_CASE("Scenario file: malformed JSON is refused", "[world_gen][scenario]") {
    CHECK_FALSE(load_scenario("{ not json").ok);
    CHECK_FALSE(load_scenario("[]").ok);
}

TEST_CASE("Scenario file: a planet the generator cannot make is refused", "[world_gen][scenario]") {
    const auto r = load_scenario(R"({
        "world_generation": {"planetary_body": "mars_analog"},
        "planetary_bodies": [{
            "id": "mars_analog", "body_name": "Mars-analog", "body_type": "Terrestrial",
            "surface_gravity_ms2": 3.72, "solar_distance_au": 1.52, "planet_age_gyr": 4.6
        }]
    })");
    CHECK_FALSE(r.ok);
    CHECK_THAT(r.error, ContainsSubstring("surface_gravity_ms2"));
    CHECK_THAT(r.error, ContainsSubstring("solar_distance_au"));
    CHECK_THAT(r.error, !ContainsSubstring("planet_age_gyr"));  // equal to Earth's
}

TEST_CASE("Planetary parameters: derived fields follow the inputs", "[world_gen][scenario]") {
    PlanetaryParameters mars{};
    mars.radius_km = 3389.5f;
    mars.surface_gravity_ms2 = 3.72f;
    mars.surface_pressure_kpa = 0.6f;
    mars.solar_distance_au = 1.52f;
    WorldGeneratorConfig::derive_planetary_fields(mars);
    CHECK_THAT(static_cast<double>(mars.solar_constant_wm2),
               Catch::Matchers::WithinAbs(1361.0 / (1.52 * 1.52), 1.0));
    CHECK_THAT(static_cast<double>(mars.escape_velocity_kms),
               Catch::Matchers::WithinAbs(5.02, 0.02));
    CHECK(mars.hydrology_mode == HydrologyMode::PalaeoActive);
}

// ===========================================================================
// Defect exposed by re-rolling the later stages
// ===========================================================================

TEST_CASE("Worldgen: loess on permafrost does not escape the permafrost reduction",
          "[world_gen][permafrost]") {
    // The 20-seed permafrost test passed by luck: over 2,000 seeds, 109 of 3,310
    // permafrost provinces broke its bound, every one of them with loess.
    int with_loess = 0;
    for (uint64_t seed = 1; seed <= 500; ++seed) {
        WorldGeneratorConfig config = base_config(seed);
        config.npc_count = 0;
        const auto world = WorldGenerator::generate(config);
        for (const auto& p : world.provinces) {
            if (!p.has_permafrost)
                continue;
            with_loess += p.has_loess ? 1 : 0;
            INFO("seed " << seed << ", province " << p.id);
            CHECK(p.agricultural_productivity <= 0.35f);
        }
    }
    CHECK(with_loess > 0);
}
