#pragma once

// WorldAtlas: the generated world, read-only to the games that use it.
//
// Per-cell data is stored as columns. Entry i of every column describes
// cell[i], and cells are sorted by their H3 index.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/geology.h"
#include "worldgen/world_spec.h"

namespace worldgen {

inline constexpr uint32_t kAtlasSchemaVersion = 11;

// Stored values: append new ones at the end, never renumber.
enum class CrustType : uint8_t { oceanic = 0, continental = 1 };

enum class Surface : uint8_t {
    ocean = 0,
    land = 1,
    basin = 2,  // below sea level but cut off from the ocean; counts as land
};

// The plate boundary a cell lies on. A cell in a plate's interior is `none`.
enum class Boundary : uint8_t {
    none = 0,
    divergent = 1,         // plates part: mid-ocean ridge or continental rift
    transform = 2,         // plates slide past each other
    collision = 3,         // continent against continent
    subduction_upper = 4,  // the other plate dives under this one
    subduction_lower = 5,  // this plate dives under the other one
};

// Climate by warmth, rain and the season it falls in: the classes of Koppen and
// Geiger, joined where a game would hardly tell them apart. Their letters follow.
enum class ClimateZone : uint8_t {
    sea = 0,
    rainforest = 1,         // Af
    monsoon_forest = 2,     // Am
    savanna = 3,            // Aw, As
    hot_desert = 4,         // BWh
    cold_desert = 5,        // BWk
    hot_steppe = 6,         // BSh
    cold_steppe = 7,        // BSk
    mediterranean = 8,      // Cs: dry summers
    humid_subtropical = 9,  // Cfa, Cwa: hot summers
    oceanic = 10,           // Cfb, Cfc, Cwb, Cwc: mild all year
    continental = 11,       // Da, Db: cold winters, warm summers
    subarctic = 12,         // Dc, Dd: cold winters, short summers
    tundra = 13,            // ET
    ice = 14,               // EF
};
inline constexpr std::size_t kClimateZones = 15;
const char* climate_zone_name(ClimateZone zone);

// Stands for "no cell" in PhysicalLayer::downstream.
inline constexpr uint32_t kNowhere = 0xFFFFFFFFu;

struct Plate {
    double axis_x = 0.0, axis_y = 0.0, axis_z = 1.0;  // rotation axis, unit vector
    double speed_cm_per_year = 0.0;                   // at 90 degrees from the axis
    double area_km2 = 0.0;
    double continental_fraction = 0.0;
};

struct PhysicalLayer {
    std::vector<uint64_t> cell;  // H3 index
    std::vector<float> latitude_deg;
    std::vector<float> longitude_deg;
    std::vector<double> area_km2;
    std::vector<uint16_t> plate;    // index into WorldAtlas::plates
    std::vector<uint8_t> crust;     // CrustType
    std::vector<uint8_t> boundary;  // Boundary
    std::vector<uint8_t> surface;   // Surface
    // Speed at which the two plates close (+) or part (-). 0 off a boundary.
    std::vector<float> closing_rate_cm_per_year;
    std::vector<float> crust_thickness_km;
    std::vector<float> ocean_crust_age_myr;  // 0 on continental crust
    std::vector<float> elevation_m;          // relative to sea level
    std::vector<float> insolation_wm2;       // annual mean at the top of the atmosphere
    std::vector<float> temperature_c;        // yearly mean at the ground
    std::vector<float> coldest_month_c;      // mean of the coldest and the warmest month
    std::vector<float> warmest_month_c;
    std::vector<float> precipitation_mm;  // a year, rain and snow
    std::vector<float> driest_month_mm;   // in the months with the least and the most
    std::vector<float> wettest_month_mm;
    std::vector<uint8_t> climate_zone;  // ClimateZone
    // Height of standing or sea water; the same as elevation_m on dry land.
    std::vector<float> water_level_m;
    // Where water leaves the cell: a position in these columns, or kNowhere in
    // the ocean and at the lowest point of a basin without an outlet.
    std::vector<uint32_t> downstream;
    std::vector<float> discharge_m3s;  // yearly mean flow out of the cell
    std::vector<float> low_flow_m3s;   // the same in the months with the least and the most;
    std::vector<float> high_flow_m3s;  // a river whose low flow is 0 dries up every year
    std::vector<uint8_t> rock;         // Rock at the surface
    std::vector<float> rock_age_myr;   // since it was laid down, cooled or squeezed
    std::vector<float> sediment_km;    // depth of layered rock
    std::vector<uint16_t> setting;     // Setting bits
    // How far the cell's river has cut below the land around it, and from there to the
    // rim on either side. Cuts too old to show as such are part of elevation_m.
    std::vector<float> gorge_depth_m;
    std::vector<float> gorge_side_km;
    // Mean thickness of the ice at the height of an ice age.
    std::vector<float> ice_age_ice_m;
    // How far the ground that the ice pressed down has yet to rise, and the highest that the sea
    // has stood there since the ice left, above the sea of today; 0 where it never came.
    std::vector<float> still_low_m;
    std::vector<float> old_shore_m;
    // The trough that ice has carved along the cell's river, below water_level_m: how deep a
    // parabola of its width would be, how deep its bed lies, and the height of the water
    // where it leaves the cell, in a lake or an arm of the sea if that is above the bed.
    std::vector<float> trough_depth_m;
    std::vector<float> trough_bed_m;
    std::vector<float> trough_water_m;
    // Where the cell's river ends in the sea, a lake or a delta, as a share of its way through
    // the cell: 1 if it runs on, 0 if it has ended farther up. And the height of the water there.
    std::vector<float> river_ends, river_meets_m;
    std::vector<uint8_t> through_lake;  // 1 if it ended in a lake, through which it runs on
    // The same for its way through the next cell, where it joins a larger river.
    std::vector<float> side_ends, side_meets_m;
    // When the sea lay lower, rivers ran on over its floor and cut valleys that it has drowned
    // since: the next cell on such a river's way out, or kNowhere, and what it carried.
    std::vector<uint32_t> drowned_to;
    std::vector<float> drowned_m3s;
    // What the craters of impacts that are wider than cells have added to elevation_m.
    std::vector<float> crater_m;
};

// Entry i of every column describes one deposit.
struct DepositLayer {
    std::vector<uint16_t> type;  // position in WorldAtlas::deposit_types
    std::vector<uint32_t> cell;  // position in the physical columns
    std::vector<double> latitude_deg;
    std::vector<double> longitude_deg;
    std::vector<double> ore_tonnes;  // rock to be dug; oil and gas: what can be recovered
    std::vector<float> grade;        // mass fraction of the main commodity
    std::vector<float> depth_m;      // to the top

    std::size_t size() const { return type.size(); }
};

// Land that rivers have built out into the sea since it came to rest at its present height, and
// into lakes.
// Places are in km on the flat around the river's old mouth, x out to sea and y to the left.
// The ground bends with the small bends of rivers, so ask Terrain for real places.
struct DeltaLayer {
    // Entry i of these describes one delta.
    std::vector<uint32_t> cell;  // where its river reaches the sea
    std::vector<double> latitude_deg, longitude_deg, seaward_deg;  // the last from north by east
    std::vector<float> water_level_m;    // heights below are above this: 0, or that of a lake
    std::vector<float> load_mt_a_year;   // mud and sand that the river brings
    std::vector<float> waves_mt_a_year;  // the most sand that waves can carry along the shore
    // Its land: rows of `wide` cells, `spacing_km` apart, from `left` and `bottom`.
    std::vector<float> spacing_km;
    std::vector<int16_t> left, bottom, wide, tall;
    std::vector<uint32_t> first_ground, first_channel;  // where its entries below begin
    // All cells of all deltas: height above the water, or 0 where nothing is built.
    std::vector<float> height_m;
    // All channels of all deltas, in straight pieces down the river.
    std::vector<float> from_x_km, from_y_km, to_x_km, to_y_km;
    std::vector<float> from_level_m, to_level_m, flow_m3s;

    std::size_t size() const { return cell.size(); }
};

// The windings of the planet's rivers on soft, flat ground: one long stretch that all of them
// follow, each from a place of its own. In widths of the river, x down the valley and y to the
// left. Ask Terrain for real places.
struct MeanderLayer {
    std::vector<float> x, y;
    // Bends that the river has cut off, piece by piece, and their age: 0 new, 1 silted up.
    std::vector<uint32_t> oxbow;  // which one the point belongs to
    std::vector<float> oxbow_x, oxbow_y, oxbow_age;
};

// Craters that still show. Entry i of every column describes one.
struct CraterLayer {
    std::vector<uint32_t> cell;  // that its middle lies in
    std::vector<double> latitude_deg, longitude_deg;
    std::vector<float> across_km;  // from rim to rim
    std::vector<float> depth_m;    // below the rim, and the rim above the land, when new
    std::vector<float> rim_m;
    std::vector<float> left;  // share of that height which time has left
    std::vector<float> age_myr;
    std::vector<float> impactor_m;  // how wide the body was before it met the air
    std::vector<uint8_t> iron;      // 1 iron, 0 stone
    // How high mud has filled it, and how high rain would fill it if its rim were whole, next to
    // the land around; where there is none, minus infinity. See Terrain::crater_place.
    std::vector<float> mud_m, water_m;

    std::size_t size() const { return cell.size(); }
};

// Planet-wide results. Everything here follows from the spec.
struct PlanetSummary {
    double surface_area_km2 = 0.0;
    double land_fraction = 0.0;
    double ocean_volume_km3 = 0.0;
    double max_elevation_m = 0.0;
    double min_elevation_m = 0.0;
    double mean_land_elevation_m = 0.0;
    double solar_constant_wm2 = 0.0;
    double mean_temperature_c = 0.0;
    double mean_land_precipitation_mm = 0.0;
    double lake_area_km2 = 0.0;
    double largest_river_m3s = 0.0;
    double inland_drainage_fraction = 0.0;  // of the land, from where no water reaches the sea
};

struct WorldAtlas {
    uint32_t schema_version = kAtlasSchemaVersion;
    WorldSpec spec;
    std::vector<Plate> plates;
    PhysicalLayer physical;
    std::vector<DepositType> deposit_types;
    DepositLayer deposits;
    DeltaLayer deltas;
    MeanderLayer meanders;
    CraterLayer craters;
    PlanetSummary summary;

    std::size_t cell_count() const { return physical.cell.size(); }
    // Position of an H3 cell in the columns. Throws if it is not in the atlas.
    std::size_t index_of(uint64_t h3_cell) const;
    // The stored cell that contains a point.
    std::size_t index_at(double latitude_deg, double longitude_deg) const;
};

// Identifies the contents: equal atlases have equal hashes.
uint64_t content_hash(const WorldAtlas& atlas);

// Writes manifest.json, plates.json, deposit_types.csv and one little-endian array
// per column in physical/, deposits/ and deltas/, described in the manifest so any language can
// read them.
void save_atlas(const WorldAtlas& atlas, const std::string& directory);
// Refuses missing files, unknown versions and contents that fail their hash.
WorldAtlas load_atlas(const std::string& directory);

// One row per cell, for spreadsheets and quick checks.
void export_csv(const WorldAtlas& atlas, const std::string& file);
// One row per deposit, with names instead of numbers.
void export_deposits_csv(const WorldAtlas& atlas, const std::string& file);

}  // namespace worldgen
