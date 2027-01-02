#pragma once

// WorldSpec: everything the generator is told about a world.
//
// Every field here is read by a stage. A setting nobody reads does not belong
// in this struct, and loading a file that names one is an error.

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace worldgen {

inline constexpr uint32_t kSpecSchemaVersion = 1;

// Raised for a spec or an atlas that cannot be used. The message lists every
// problem found, not only the first.
struct WorldGenError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct MoonSpec {
    double mass = 1.0;        // the Moon = 1
    double born_at_km = 0.0;  // from the middle of the planet; 0 = as near as moons can gather
};

// What made the planet what it is. Masses and distance next to Earth's, the Sun's and the
// Moon's own. See follow() in origin.h.
struct OriginSpec {
    double mass_earths = 1.0;
    double sun_mass = 1.0;
    double second_sun_mass = 0.0;  // 0 = none; the two circle each other close together
    double distance_au = 1.0;
    std::vector<MoonSpec> moons = {MoonSpec{}};
    double age_gyr = 4.5;  // since the planet was last molten and its moons were made
    // Chance decides these two, in the impacts that build a planet.
    double birth_day_hours = 4.8826;
    double air_share = 1.0;  // gases for its mass
};

struct PlanetSpec {
    double radius_km = 6371.0;
    double surface_gravity_ms2 = 9.81;
    double axial_tilt_degrees = 23.44;
    double day_hours = 24.0;  // from noon to noon
    double air_bar = 1.0;  // weight of the air on the ground; what differs from Earth is nitrogen
    double year_days = 365.25;  // of Earth's; sets how far summer and winter get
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
    // Where given, a file's planet follows from it, but for what the file says of the planet
    // itself. In code: spec.planet = follow(*spec.origin, spec).planet.
    std::optional<OriginSpec> origin;
    PlanetSpec planet;
    SurfaceSpec surface;
    LifeSpec life;
    ResourceSpec resources;
};

// Throws WorldGenError when any value is outside what the stages can model.
void validate(const WorldSpec& spec);
void validate(const OriginSpec& origin);

// As far as the climate models reach that the winds are scaled by. On longer days the night
// side freezes, which months cannot show; on shorter ones the planet bulges.
inline constexpr double kShortestDayHours = 4.0, kLongestDayHours = 240.0;

// Strict JSON: unknown keys, wrong types and bad values are refused. Missing
// keys keep their defaults, except schema_version, which is required.
WorldSpec spec_from_json(const std::string& text);
std::string spec_to_json(const WorldSpec& spec);

}  // namespace worldgen
