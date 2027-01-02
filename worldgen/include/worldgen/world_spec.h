#pragma once

// WorldSpec: everything the generator is told about a world.
//
// Every field here is read by a stage. A setting nobody reads does not belong
// in this struct, and loading a file that names one is an error.

#include <cstdint>
#include <stdexcept>
#include <string>

namespace worldgen {

inline constexpr uint32_t kSpecSchemaVersion = 1;

// Raised for a spec or an atlas that cannot be used. The message lists every
// problem found, not only the first.
struct WorldGenError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct PlanetSpec {
    double radius_km = 6371.0;
    double surface_gravity_ms2 = 9.81;
    double axial_tilt_degrees = 23.44;
    double day_hours = 24.0;  // from noon to noon
    double air_bar = 1.0;  // weight of the air on the ground; what differs from Earth is nitrogen
    double solar_distance_au = 1.0;
    double star_luminosity_solar = 1.0;  // the Sun = 1
    double impact_rate = 1.0;            // how often comets and asteroids fall, next to Earth
};

struct SurfaceSpec {
    uint32_t plate_count = 0;     // 0 = drawn from the seed
    double land_fraction = 0.29;  // share of the surface that is not ocean
};

// When life learnt what leaves its mark in the rocks, in millions of years before
// now. 0 = never. Earth's values, rounded.
struct LifeSpec {
    double photosynthesis_myr_ago = 3000.0;  // oxygen: iron and manganese beds
    double sea_life_myr_ago = 600.0;         // oil, gas and phosphate
    double land_plants_myr_ago = 400.0;      // coal and peat, and all that is green
};

struct ResourceSpec {
    double richness = 1.0;  // scales every tonnage; never adds a deposit
};

struct WorldSpec {
    uint32_t schema_version = kSpecSchemaVersion;
    uint64_t seed = 1;
    int base_resolution = 3;  // H3 resolution of the stored planet
    PlanetSpec planet;
    SurfaceSpec surface;
    LifeSpec life;
    ResourceSpec resources;
};

// Throws WorldGenError when any value is outside what the stages can model.
void validate(const WorldSpec& spec);

// Strict JSON: unknown keys, wrong types and bad values are refused. Missing
// keys keep their defaults, except schema_version, which is required.
WorldSpec spec_from_json(const std::string& text);
std::string spec_to_json(const WorldSpec& spec);

}  // namespace worldgen
