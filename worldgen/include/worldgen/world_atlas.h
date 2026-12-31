#pragma once

// WorldAtlas: the generated world, read-only to the games that use it.
//
// Per-cell data is stored as columns. Entry i of every column describes
// cell[i], and cells are sorted by their H3 index.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/world_spec.h"

namespace worldgen {

inline constexpr uint32_t kAtlasSchemaVersion = 1;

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
};

struct WorldAtlas {
    uint32_t schema_version = kAtlasSchemaVersion;
    WorldSpec spec;
    std::vector<Plate> plates;
    PhysicalLayer physical;
    PlanetSummary summary;

    std::size_t cell_count() const { return physical.cell.size(); }
    // Position of an H3 cell in the columns. Throws if it is not in the atlas.
    std::size_t index_of(uint64_t h3_cell) const;
    // The stored cell that contains a point.
    std::size_t index_at(double latitude_deg, double longitude_deg) const;
};

// Identifies the contents: equal atlases have equal hashes.
uint64_t content_hash(const WorldAtlas& atlas);

// Writes manifest.json, plates.json and physical/<column>.bin, one little-endian
// array per column, described in the manifest so any language can read them.
void save_atlas(const WorldAtlas& atlas, const std::string& directory);
// Refuses missing files, unknown versions and contents that fail their hash.
WorldAtlas load_atlas(const std::string& directory);

// One row per cell, for spreadsheets and quick checks.
void export_csv(const WorldAtlas& atlas, const std::string& file);

}  // namespace worldgen
