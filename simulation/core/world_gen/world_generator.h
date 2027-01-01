#pragma once

// WorldGenerator — creates a complete, game-ready WorldState from seed + CSV data.
//
// This is the V1 world generator. It reads goods definitions from CSV files,
// creates provinces with varied geography/climate/resources, seeds NPC populations
// and businesses, and wires all markets. The output is a WorldState ready for
// tick execution.
//
// The full 11-stage geological pipeline (WorldGen v0.18) is future scope.
// This generator produces economically diverse, playable worlds using
// DeterministicRNG for full reproducibility.

#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/rng/deterministic_rng.h"
#include "core/world_gen/facility_type_catalog.h"
#include "core/world_gen/goods_catalog.h"
#include "core/world_gen/recipe_catalog.h"
#include "core/world_gen/technology_catalog.h"
#include "core/world_gen/world_class.h"
#include "core/world_state/geography.h"
#include "core/world_state/player.h"
#include "core/world_state/world_state.h"

namespace worldgen {
struct WorldAtlas;
}

namespace econlife {

class PlanetRegion;
struct PlanetProvince;

// ---------------------------------------------------------------------------
// WorldGeneratorConfig — tuning knobs for world creation
// ---------------------------------------------------------------------------
struct WorldGeneratorConfig {
    uint64_t seed = 42;

    // A planet from the worldgen/ library, at resolution 4. Land, climate, rivers, rock,
    // deposits and where people live then come from it, and `seed` decides the rest.
    // None: the built-in generator makes the provinces, as always. See planet_region.h.
    std::shared_ptr<const worldgen::WorldAtlas> planet;
    // Where on the planet to start, in degrees. Without it, a peopled region
    // with as many different resources as possible.
    std::optional<std::pair<double, double>> planet_start;

    uint32_t province_count = 6;       // V1 target: 6
    uint32_t npc_count = 2000;         // V1 target: 2,000 significant NPCs
    uint8_t starting_era = 0;          // 0 = use the era_catalog's data-driven default
                                       // entry era (currently the modern anchor, era 5)
    uint8_t max_good_tier = 1;         // tier 0-1 goods available at start
    float resource_richness = 1.0f;    // 0.5-2.0 multiplier on deposit quantities
    float corruption_baseline = 0.2f;  // 0.0-1.0 starting corruption
    float criminal_baseline = 0.05f;   // 0.0-1.0 starting criminal dominance

    // Founding-seed mode (mechanical history generation, P0): emit the physical
    // substrate + a founding population but NO pre-built economy — businesses,
    // firms, and fortunes must EMERGE by running the orchestrator forward through
    // pre-game history, rather than being hand-seeded at t=0. Default false keeps
    // the current full-seed "instant world" path (the fast default / fallback).
    // See docs/design/EconLife_Mechanical_History_Generation_Plan.md.
    bool founding_seed_mode = false;
    // Founding population scale: multiplier on each province's generated population.
    // 1.0 = full modern-scale (market eras). World-gen lowers it automatically in the
    // pre-market commons regimes (subsistence/barter) so a dawn world starts as a
    // small dispersed band that fits inside the land's subsistence carrying capacity
    // instead of instantly famine-crashing. Override to tune; <1.0 is respected.
    float founding_population_scale = 1.0f;
    // World-spectrum Bounty dial: multiplier on each province's natural capital
    // (agricultural productivity, arable land, forage, fisheries), clamped to [0,1].
    // 1.0 = earthlike; >1 pushes toward a fertile paradise, <1 toward a barren world.
    float bounty_scale = 1.0f;
    // The world's physical hazards (gravity/disease/predators/...). Copied to
    // WorldState.hazard_settings; modules apply per-setting effects. Default = Earth.
    WorldHazardSettings hazard_settings;
    // Founding population hardiness: 0 = adapted to this world (natives, the default);
    // >0 = an explicit starting hardiness for transplant scenarios (e.g. a soft
    // garden-bred people, hardiness ~0.2, dropped onto a harsh world).
    float founding_hardiness = 0.0f;
    std::string goods_directory;    // path to packages/base_game/goods/
    std::string recipes_directory;  // path to packages/base_game/recipes/
    // Pre-market entry materialization (M7): a medieval-band start spins the town
    // economy up from the same laws the climb uses. Real units.
    float premarket_workers_per_workshop = 8.0f;  // a medieval workshop's headcount
    float premarket_endowment_fraction = 0.5f;    // founder's capital share endowed
                                                  // into the firm (conserved transfer)
    std::string
        facility_types_filepath;  // path to packages/base_game/facility_types/facility_types.csv
    std::string technology_directory;  // path to packages/base_game/technology/
    std::string eras_directory;  // path to packages/base_game/eras/ (data-driven era timeline)
    std::string
        occupations_directory;  // path to packages/base_game/occupations/ (livelihood vocabulary)
    std::string output_world_file;  // if non-empty, write world.json to this path after generation
    std::string output_encyclopedia_file;  // if non-empty, write world_encyclopedia.json
    CommentaryDepth commentary_depth = CommentaryDepth::full;  // §10.6: "full" | "minimal" | "none"

    // -----------------------------------------------------------------------
    // Scenario file parameters (§11) — high-level world gen controls.
    // Loaded from scenario JSON; defaults produce Earth-analog V1 worlds.
    // -----------------------------------------------------------------------
    // Only settings that a generation stage reads belong here. load_from_json() rejects
    // the rest by name, so a scenario can never ask for something it silently won't get.
    uint32_t tectonic_plate_count = 0;      // 0 = choose from province_count
    float resource_abundance_scale = 1.0f;  // multiplier on all resource deposit quantities
    float quantity_scale_factor =
        1.0f;  // global deposit quantity multiplier (both stack with resource_richness)
    std::string planetary_body_ref = "earth_analog";  // reference to planetary_bodies entry

    // Planetary parameters for the generated world. NO STAGE READS THESE YET: the stages
    // hard-code Earth's physics, so load_from_json() accepts only Earth's values.
    PlanetaryParameters planetary_params{};

    // Load config from a scenario JSON file. Reads the "world_generation" and
    // "planetary_bodies" sections. Fields not present in JSON keep their current value.
    // Returns false, and leaves `out` untouched, if the file cannot be read or holds any
    // setting that is unknown, malformed, or not read by a generation stage. `error`
    // names every offending setting, one per line; without it they go to stderr.
    static bool load_from_json(const std::string& path, WorldGeneratorConfig& out,
                               std::string* error = nullptr);

    // Fills escape velocity, solar constant and hydrology mode from the input fields.
    static void derive_planetary_fields(PlanetaryParameters& pp);

    // -----------------------------------------------------------------------
    // TerrainParams — thresholds for terrain detection and physical refinement
    // -----------------------------------------------------------------------
    struct TerrainParams {
        // Elevation scaling from terrain_roughness (Stage 4a).
        // Final factor = elev_roughness_base + roughness * elev_roughness_range.
        // roughness 0.0 → base; roughness 1.0 → base + range.
        float elev_roughness_base = 0.30f;   // factor at roughness = 0
        float elev_roughness_range = 1.50f;  // additional factor across [0, 1]
        float elev_floor_m = 5.0f;           // minimum elevation after scaling (m)

        // Mountain pass detection thresholds (Stage 2 derived).
        float pass_roughness_min = 0.65f;          // terrain_roughness floor to qualify
        float pass_elevation_min_m = 350.0f;       // elevation_avg_m floor to qualify
        float pass_low_neighbor_fraction = 0.60f;  // neighbor elev < this * pass elev = "low"
        float pass_transit_cost_factor = 0.60f;    // multiply link cost on pass routes
        float pass_transit_cost_floor = 0.10f;     // minimum after reduction

        // Permafrost special feature (Stage 7).
        // Scientific: Arctic Circle = 66.5°; keep default but allow fictional worlds to tune.
        float permafrost_latitude_min = 66.5f;  // provinces above this get has_permafrost
        float permafrost_ag_factor = 0.40f;     // ag_productivity *= this for permafrost
        float permafrost_ag_floor = 0.02f;      // ag_productivity minimum

        // Fjord special feature (Stage 7).
        float fjord_min_coastal_km = 100.0f;    // coastal_length_km threshold
        float fjord_min_roughness = 0.55f;      // terrain_roughness threshold
        float fjord_min_latitude = 50.0f;       // latitude threshold (glacial origin)
        float fjord_maritime_cost_add = 0.15f;  // added to Maritime link transit_terrain_cost

        // Estuary special feature (Stage 7).
        float estuary_min_river_access = 0.40f;  // river_access threshold for estuary
        float estuary_min_coastal_km = 20.0f;    // coastal_length_km threshold
        float estuary_max_roughness = 0.45f;     // terrain must be moderate or lower
        float estuary_port_min = 0.55f;          // port_capacity range for estuaries
        float estuary_port_max = 0.75f;

        // Ria coast special feature (Stage 7).
        float ria_min_roughness = 0.30f;   // moderate terrain (drowned valleys)
        float ria_max_roughness = 0.55f;   // but not extreme (that's fjord territory)
        float ria_max_latitude = 50.0f;    // below glacial threshold (non-glacial origin)
        float ria_min_coastal_km = 50.0f;  // needs significant coastline
        float ria_port_min = 0.70f;        // port_capacity range for rias
        float ria_port_max = 0.90f;
    } terrain{};

    // -----------------------------------------------------------------------
    // EconomyParams — weights for trade openness, wildfire, and employment
    // -----------------------------------------------------------------------
    struct EconomyParams {
        // Trade openness (Stage 4b).
        // geo_openness = port * port_w + river * river_w + infra * infra_w
        //              - (is_landlocked ? landlocked_penalty : 0)
        //              - (island_isolation ? island_penalty : 0)
        float trade_port_weight = 0.50f;
        float trade_river_weight = 0.15f;
        float trade_infra_weight = 0.10f;
        float trade_landlocked_penalty = 0.10f;
        float trade_island_penalty = 0.05f;
        // When archetype already set trade_openness: blend(existing, geo) with these weights.
        float trade_existing_blend = 0.65f;
        float trade_geo_blend = 0.35f;

        // Wildfire base vulnerability by climate group (Stage 4b).
        float wildfire_mediterranean = 0.50f;   // Csa, Csb
        float wildfire_steppe_savanna = 0.35f;  // BSh, BSk, Aw
        float wildfire_desert = 0.20f;          // BWh, BWk
        float wildfire_temperate = 0.15f;       // Cfa, Cfb, Cfc, Cwa, Dfa, Dfb
        float wildfire_boreal = 0.20f;          // Dfc, Dfd
        float wildfire_wet_tropical = 0.06f;    // Af, Am
        float wildfire_polar = 0.02f;           // ET, EF
        float wildfire_drought_amp = 0.50f;     // base_wildfire *= (1 + drought_vuln * this)

        // Formal employment adjustments (Stage 4b).
        // adjustment = (infra - 0.5) * infra_scale
        //            - corruption * corruption_scale
        //            - inequality * inequality_scale
        float employment_infra_scale = 0.15f;
        float employment_corruption_scale = 0.18f;
        float employment_inequality_scale = 0.10f;
    } economy{};

    // -----------------------------------------------------------------------
    // PopulationParams — weights for settlement attractiveness (Stage 9)
    // -----------------------------------------------------------------------
    struct PopulationParams {
        // §9.1 — Settlement attractiveness weights (sum to 1.0).
        float w_ag_productivity = 0.35f;   // agricultural_productivity
        float w_port_capacity = 0.20f;     // port_capacity (coastal trade access)
        float w_river_access = 0.20f;      // river_access (navigation + irrigation)
        float w_terrain_flatness = 0.10f;  // (1.0 - terrain_roughness)
        float w_alluvial_soil = 0.08f;     // soil_type == Alluvial bonus
        float w_geothermal = 0.02f;        // has geothermal deposit
        float w_volcanic_soil = 0.05f;     // soil_type == Andisol bonus

        // §9.1 — Altitude ceiling multipliers.
        float alt_1500m_mult = 0.80f;
        float alt_2500m_mult = 0.45f;
        float alt_3500m_mult = 0.15f;
        float alt_4500m_mult = 0.03f;

        // §9.1 — Environmental penalties (multiplicative).
        float desert_mult = 0.12f;                 // BWh, BWk
        float ice_cap_mult = 0.02f;                // EF
        float tundra_mult = 0.15f;                 // ET
        float extreme_terrain_mult = 0.25f;        // terrain_roughness > 0.85
        float island_isolation_mult = 0.60f;       // island_isolation
        float continuous_permafrost_mult = 0.05f;  // has_permafrost

        // §9.2 — Disease burden.
        float disease_max_penalty = 0.50f;  // base *= (1 - disease_burden * this)

        // §9.3 — Infrastructure derivation from attractiveness.
        float infra_attract_scale = 0.70f;   // infra = attractiveness * this
        float infra_flood_penalty = 0.15f;   // - flood_vulnerability * this
        float infra_variance_sigma = 0.12f;  // random variance magnitude

        // Population multiplier from score:
        //   multiplier = multiplier_base + score * multiplier_range
        float multiplier_base = 0.60f;
        float multiplier_range = 0.80f;

        // Per-province RNG variation: multiplier *= (rng_variation_base + rng *
        // rng_variation_range)
        float rng_variation_base = 0.95f;
        float rng_variation_range = 0.10f;

        uint32_t population_floor = 10000u;  // minimum total_population after adjustment
    } population{};

    // -----------------------------------------------------------------------
    // AtmosphereParams — thresholds for Stage 4 atmosphere pass
    // -----------------------------------------------------------------------
    struct AtmosphereParams {
        // Base temperature from latitude: T = temp_equator - |lat| * temp_lat_rate
        float temp_equator_c = 30.0f;
        float temp_lat_rate = 0.70f;  // °C per degree latitude

        // Continentality: 1.0 - 1.0/(1.0 + distance_proxy * cont_decay)
        float cont_decay = 0.005f;            // decay rate for distance-to-coast proxy
        float cont_precip_base_mm = 1200.0f;  // precipitation at continentality=0
        float cont_precip_min_mm = 300.0f;    // precipitation at continentality=1

        // Rain shadow
        float rain_shadow_lift_coeff = 0.80f;     // mountain moisture extraction efficiency
        float rain_shadow_precip_eff = 0.60f;     // fraction of lifted moisture deposited as rain
        float rain_shadow_evap_return = 0.10f;    // vegetation-recycled moisture per province
        float rain_shadow_max_depletion = 0.70f;  // maximum moisture reduction from shadow

        // Monsoon
        float monsoon_lat_min = 10.0f;
        float monsoon_lat_max = 25.0f;
        float monsoon_precip_bonus = 0.40f;  // fractional precipitation increase
        float monsoon_seasonality = 0.75f;   // base seasonality for monsoon provinces
        float monsoon_flood_bonus = 0.15f;   // added to flood_vulnerability

        // Cold current
        float cold_current_temp_drop = 3.0f;            // °C temperature reduction
        float cold_current_precip_suppression = 0.35f;  // multiply precipitation by this
        float cold_current_lat_min = 15.0f;
        float cold_current_lat_max = 35.0f;

        // Warm current
        float warm_current_temp_boost = 4.0f;     // °C temperature increase
        float warm_current_precip_boost = 0.20f;  // fractional precipitation increase
        float warm_current_lat_min = 40.0f;
        float warm_current_lat_max = 65.0f;

        // ENSO
        float enso_strength = 0.70f;  // Earth analog; 0.05-1.50

        // ITCZ convective precipitation (0-8° latitude)
        float itcz_lat_max = 8.0f;
        float itcz_precip_mm = 2000.0f;  // base precipitation in ITCZ zone
    } atmosphere{};

    // -----------------------------------------------------------------------
    // HydrologyParams — thresholds for Stage 3 hydrology pass
    // -----------------------------------------------------------------------
    struct HydrologyParams {
        // Snowline derivation: snowline_m = max(0, snowline_base - |lat| * snowline_lat_rate)
        float snowline_base_m = 5000.0f;       // snowline at equator (tropical glaciers)
        float snowline_lat_rate = 75.0f;       // drop per degree latitude
        float snowpack_retention = 0.70f;      // fraction of high-altitude precip held as snow
        float snowmelt_river_scale = 0.0005f;  // snowpack → river_access conversion
        float melt_decay_km = 500.0f;  // exponential decay distance for snowmelt propagation

        // Drainage basin: river_access from catchment area
        float catchment_river_scale = 0.15f;  // catchment_area_fraction → river_access weight
        float precip_river_scale = 0.0008f;   // precipitation_mm → river_access weight

        // Groundwater
        float alluvial_gw_bonus = 0.30f;     // groundwater_reserve bonus for alluvial fill
        float sedimentary_gw_bonus = 0.20f;  // groundwater_reserve bonus for sedimentary
        float floodplain_gw_bonus =
            0.15f;                        // extra groundwater for high river_access + flat terrain
        float gw_precip_scale = 0.0004f;  // precipitation contribution to groundwater

        // Alluvial fan detection
        float fan_roughness_min = 0.55f;  // neighbor terrain_roughness threshold
        float fan_elev_drop_m = 300.0f;   // elevation drop from neighbor to qualify
        float fan_ag_bonus = 0.12f;       // agricultural_productivity boost
        float fan_gw_bonus = 0.15f;       // groundwater_reserve boost

        // Delta detection
        float delta_catchment_min = 0.40f;  // minimum upstream fraction to qualify as major delta
        float delta_ag_cap = 0.85f;         // agricultural_productivity cap for deltas
        float delta_flood_floor = 0.40f;    // minimum flood_vulnerability for deltas
        float delta_port_min = 0.35f;       // port_capacity range for deltas (min)
        float delta_port_max = 0.55f;       // port_capacity range for deltas (max)

        // Spring/oasis detection
        float spring_gw_min = 0.35f;          // minimum groundwater_reserve for spring detection
        float spring_elev_diff_m = 200.0f;    // recharge zone must be this much higher
        float spring_precip_min_mm = 400.0f;  // recharge neighbor must have this precipitation
        float artesian_flow_scale = 0.50f;    // scaling for spring_flow_index
        float spring_attract_weight = 0.25f;  // spring contribution to settlement attractiveness
        float oasis_bonus = 0.15f;            // extra attractiveness for oasis provinces

        // Port capacity baseline
        float port_coast_norm_km = 150.0f;     // coastal_length_km normalisation reference
        float port_roughness_penalty = 0.50f;  // terrain_roughness penalty factor
        float port_elev_cap_m = 2000.0f;       // elevation for max penalty
        float port_elev_max_penalty = 0.50f;   // maximum elevation penalty
        float port_river_mouth_bonus = 0.25f;  // river_access contribution at coast

        // Endorheic basin
        float endorheic_lithium_chance = 0.40f;  // probability of lithium brine in endorheic basin
    } hydrology{};

    // -----------------------------------------------------------------------
    // SoilsParams — blending ratios for Stage 5+6 soil and biome pass
    // -----------------------------------------------------------------------
    struct SoilsParams {
        // Per-geology-type soil multipliers are calibrated from real soil science and
        // kept as code constants (see derive_soils_and_biomes). These fields control
        // the blending and bounding of the derived values.

        // Forest coverage blend: final = archetype * forest_archetype_blend
        //                               + climate_expected * forest_climate_blend
        float forest_archetype_blend = 0.60f;
        float forest_climate_blend = 0.40f;

        // Drought/flood vulnerability blend with archetype-set values.
        float climate_vuln_blend = 0.50f;    // weight for climate-derived value
        float archetype_vuln_blend = 0.50f;  // weight for archetype-set value

        // Agricultural productivity bounds after soil/climate adjustment.
        float ag_min = 0.02f;
        float ag_max = 1.00f;
    } soils{};

    // -----------------------------------------------------------------------
    // NationFormationParams — tuning knobs for Stage 9.5 nation formation
    // -----------------------------------------------------------------------
    struct NationFormationParams {
        // §9.5.1 — Seed placement.
        float seed_count_scale = 1.8f;  // target = sqrt(habitable) × this
        uint32_t seed_count_min = 20;   // minimum nation count (Earth-scale worlds)
        uint32_t seed_count_max = 400;  // maximum nation count (huge worlds)
        uint32_t seed_separation = 3;   // min H3 grid-disk distance between seed provinces

        // §9.5.2 — Voronoi growth terrain resistance multipliers.
        float maritime_resistance = 0.50f;      // added cost for maritime link crossing
        float steep_terrain_threshold = 0.50f;  // transit_terrain_cost above this triggers scaling
        float river_crossing_mult = 1.30f;      // multiplier for river link crossing
        float uninhabitable_mult = 3.00f;  // multiplier for provinces with attractiveness < 0.05

        // §9.5 — Uninhabitable threshold: provinces below this are unclaimed territory.
        float uninhabitable_threshold = 0.02f;  // settlement_attractiveness below this → no nation

        // §9.5.3 — Language family neighbor propagation probability.
        float language_propagation_chance = 0.60f;

        // §9.5.4 — Border change seeding.
        float border_instability = 0.30f;
        float resource_instability = 0.25f;
        float attractiveness_instability = 0.15f;
        float chokepoint_instability = 0.15f;
        float colonial_instability = 0.20f;
        float instability_to_expected = 2.50f;  // instability × this = Poisson expected count
        int32_t max_border_changes = 6;

        // §9.6 — Nomadic population.
        float nomadic_realisation_factor = 0.60f;  // pastoral_cap × this = nomadic fraction
    } nation_formation{};
};

// ---------------------------------------------------------------------------
// WorldGenerator — produces complete WorldState
// ---------------------------------------------------------------------------
class WorldGenerator {
   public:
    // Generate a complete WorldState from config + CSV data.
    // Returns a fully wired WorldState ready for tick execution.
    // The PlayerCharacter must be wired separately (world.player = &player).
    static WorldState generate(WorldGeneratorConfig config);

    // Generate and also create a default PlayerCharacter.
    // Returns {WorldState, PlayerCharacter} pair.
    struct WorldWithPlayer {
        WorldState world;
        PlayerCharacter player;
    };
    static WorldWithPlayer generate_with_player(const WorldGeneratorConfig& config);

    // Stage 11 — Serialize WorldState to JSON (world.json format).
    // Returns the JSON object; also writes to config.output_world_file if non-empty.
    static nlohmann::json to_world_json(const WorldState& world);

    // Write a WorldState to disk as world.json.
    static void write_world_json(const WorldState& world, const std::string& path);

    // Stage 10.5 — Encyclopedia JSON output (WorldGen v0.18).
    // Produces world_encyclopedia.json for the UI layer. Simulation never reads this.
    static nlohmann::json to_encyclopedia_json(const WorldState& world,
                                               const WorldGeneratorConfig& config);
    static void write_encyclopedia_json(const WorldState& world, const WorldGeneratorConfig& config,
                                        const std::string& path);

   private:
    // Province archetypes for economic diversity.
    enum class ProvinceArchetype : uint8_t {
        industrial_hub = 0,    // manufacturing, technology, high infrastructure
        agricultural = 1,      // farming, food processing, high arable land
        resource_rich = 2,     // mining, energy extraction, geological deposits
        coastal_trade = 3,     // port city, trade hub, maritime connections
        financial_center = 4,  // banking, services, high education
        mixed_economy = 5,     // balanced, no strong specialization
    };

    static void create_nation(WorldState& world, uint32_t province_count);
    // With a region from a planet, the provinces are its cells. Null: made up here.
    static void create_provinces(WorldState& world, DeterministicRNG& rng,
                                 const WorldGeneratorConfig& config, const PlanetRegion* region);
    static ProvinceArchetype planet_archetype(const std::vector<PlanetProvince>& all,
                                              std::size_t index);
    static void apply_planet(const WorldState& world, Province& province,
                             const PlanetProvince& facts, const WorldGeneratorConfig& config);
    static void finish_planet_provinces(WorldState& world, const PlanetRegion& region,
                                        DeterministicRNG& atmosphere_rng,
                                        DeterministicRNG& hydrology_rng,
                                        const WorldGeneratorConfig& config);
    static void create_province_links(WorldState& world);
    static void create_markets(WorldState& world, DeterministicRNG& rng,
                               const GoodsCatalog& catalog, const WorldGeneratorConfig& config);
    static ProvinceArchetype assign_archetype(DeterministicRNG& rng, uint32_t province_idx,
                                              uint32_t province_count);
    static void apply_archetype(Province& province, ProvinceArchetype archetype,
                                DeterministicRNG& rng, const WorldGeneratorConfig& config);
    static void seed_resource_deposits(Province& province, ProvinceArchetype archetype,
                                       DeterministicRNG& rng, float richness);

    // Stage 1 — Tectonic context (WorldGen v0.18).
    // Generates a small set of tectonic plates, assigns each province a tectonic
    // context based on plate boundary proximity, and derives rock_type / geology_type /
    // tectonic_stress / plate_age. Must run after create_provinces() so province
    // geography fields (lat/lng, elevation) are available.
    static void generate_plates(WorldState& world, DeterministicRNG& rng,
                                const WorldGeneratorConfig& config);

    // Called from generate_plates(). Seeds additional resource deposits driven by
    // tectonic context (copper/gold from subduction, coal/oil from sedimentary basin,
    // etc.), layered on top of the archetype-driven deposits from create_provinces().
    static void seed_tectonic_deposits(Province& province, DeterministicRNG& rng, float richness);

    // Stage 8 — Age-dependent resource modifiers (WorldGen v0.18).
    // Applies radiogenic decay/accumulation modifiers to deposits based on
    // plate_age. Uranium/Thorium quantities decrease with age; Lead quantities
    // increase; NaturalGas helium_fraction increases; Geothermal decreases.
    // Also seeds Peat on Histosol provinces and cobalt_fraction on Nickel/Copper.
    // Must run after derive_soils_and_biomes() (reads soil_type for peat) and
    // after all deposit seeding (modifies existing deposits).
    static void apply_age_modifiers(WorldState& world, DeterministicRNG& rng,
                                    const WorldGeneratorConfig& config);

    // Stage 8 — Deterministic resource seeding (WorldGen v0.18).
    // Sand, aggregate, solar potential, wind potential. Derived from geology,
    // climate, and geography rather than tectonic probability table.
    static void seed_deterministic_resources(WorldState& world, DeterministicRNG& rng,
                                             const WorldGeneratorConfig& config);

    // Stage 4 — Atmosphere (WorldGen v0.18; simplified province-level pass).
    // Derives temperature, precipitation, rain shadow, monsoon, ocean currents,
    // ENSO susceptibility, continentality, geographic vulnerability, and
    // re-derives Köppen zones from physics. Must run after generate_plates()
    // and create_province_links() (reads adjacency for wind propagation).
    static void simulate_atmosphere(WorldState& world, DeterministicRNG& rng,
                                    const WorldGeneratorConfig& config);

    // Parts of the two stages above and below that only read a province's own climate,
    // ground and rivers. A planet from worldgen/ brings those, and then uses these.
    static void derive_rain_rhythm(WorldState& world, DeterministicRNG& rng);
    static void derive_climate_hazards(WorldState& world, DeterministicRNG& rng);
    static void classify_river_flow(WorldState& world);
    static void derive_groundwater(WorldState& world, DeterministicRNG& rng,
                                   const WorldGeneratorConfig& config);
    static void derive_springs(WorldState& world, const WorldGeneratorConfig& config);

    // Stage 3 — Hydrology (WorldGen v0.18).
    // Computes drainage basins, river networks, snowpack, snowmelt propagation,
    // groundwater, springs, alluvial fans, deltas, endorheic basins, and port
    // capacity baseline. Refines archetype-set river_access with physically
    // derived values. Must run after generate_plates() and create_province_links().
    static void calculate_hydrology(WorldState& world, DeterministicRNG& rng,
                                    const WorldGeneratorConfig& config);

    // Stage 2 derived — Terrain flag detection (WorldGen v0.18).
    // Detects mountain passes (high-terrain chokepoints) and island isolation.
    // Must run after create_province_links() so ProvinceLink vectors are populated.
    static void detect_terrain_flags(WorldState& world, const WorldGeneratorConfig& config);

    // Stage 4a — Province geography refinement (WorldGen v0.18; simplified pass).
    // Applies terrain_roughness → elevation correlation so mountainous provinces have
    // physically consistent altitude. Applies elevation lapse rate to all three
    // temperature fields (6.5 °C / 1 000 m environmental lapse rate).
    // Must run BEFORE detect_terrain_flags() so mountain pass detection uses corrected
    // elevation. No RNG needed — fully deterministic from already-set Province fields.
    static void refine_province_geography(WorldState& world, const WorldGeneratorConfig& config);

    // Stage 4b — Economic geography seeding (WorldGen v0.18; simplified pass).
    // Derives trade_openness from port_capacity + river_access + landlocked/island status,
    // fixing the V1 archetype bug where only coastal_trade sets trade_openness (others 0.0).
    // Refines wildfire_vulnerability from KoppenZone + drought_vulnerability.
    // Adjusts formal_employment_rate for infrastructure richness and corruption.
    // Must run AFTER detect_special_features() so island_isolation and has_permafrost
    // flags are available. No RNG needed.
    static void seed_economic_geography(WorldState& world, const WorldGeneratorConfig& config);

    // Stage 5+6 — Soils and Biomes (WorldGen v0.18; simplified pass).
    // Adjusts agricultural_productivity from geology_type + KoppenZone soil fertility model.
    // Refines forest_coverage, drought_vulnerability, flood_vulnerability from climate zone.
    // Must run after generate_plates() (reads geology_type) and apply_archetype() (reads
    // koppen_zone and initializes agricultural_productivity / forest_coverage baselines).
    static void derive_soils_and_biomes(WorldState& world, DeterministicRNG& rng,
                                        const WorldGeneratorConfig& config);

    // Stage 7 — Special terrain features (WorldGen v0.18; complete pass).
    // Sets has_permafrost (latitude > 66.5 or ET/EF koppen) and has_fjord (coastal high-relief
    // high-latitude). Applies permafrost accessibility lock to CrudeOil / NaturalGas deposits.
    // Must run after derive_soils_and_biomes() and create_province_links().
    static void detect_special_features(WorldState& world, DeterministicRNG& rng,
                                        const WorldGeneratorConfig& config);

    // Stage 10.0 — Province archetype classification (WorldGen v0.18).
    // Assigns one of 24 archetype labels per the §10.0 taxonomy. Used by
    // history generation and current_character text selection.
    static std::string classify_province_archetype(const Province& prov);

    // Stage 10.1 — Named feature detection (WorldGen v0.18).
    // Detects geographic features (mountains, rivers, deserts, etc.) from
    // province fields and links. Produces NamedFeature records.
    static void detect_named_features(WorldState& world, DeterministicRNG& rng,
                                      const WorldGeneratorConfig& config);

    // Stage 10.2 — Province history generation (WorldGen v0.18).
    // Reads simulation data backwards to generate historical events that
    // explain infrastructure anomalies, resource context, and geopolitical status.
    static void generate_province_histories(WorldState& world, DeterministicRNG& rng,
                                            const WorldGeneratorConfig& config);

    // Stage 10.3 — Pre-game event extraction (WorldGen v0.18).
    // Extracts HistoricalEvents within 40 years of game start as PreGameEvent records
    // with active economic effects. Seeds living-witness flags.
    static void seed_pre_game_events(WorldState& world, DeterministicRNG& rng,
                                     const WorldGeneratorConfig& config);

    // Stage 10.4 — Loading screen commentary (WorldGen v0.18).
    // Generates world-specific stage commentary and sidebar facts from simulation data.
    static void generate_loading_commentary(WorldState& world, DeterministicRNG& rng,
                                            const WorldGeneratorConfig& config);

    // Stage 10 — World commentary (WorldGen v0.18).
    // Generates province_lore strings from tectonic context, climate, and archetype.
    // Must run after generate_plates() and create_provinces() (reads all province fields).
    static void generate_commentary(WorldState& world, DeterministicRNG& rng);
};

}  // namespace econlife
