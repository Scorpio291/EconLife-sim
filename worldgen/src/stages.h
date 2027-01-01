#pragma once

// The stages of the physical layer, in the order generator.cpp runs them.

#include <cstdint>
#include <vector>

#include "climate.h"
#include "grid.h"
#include "worldgen/world_atlas.h"
#include "worldgen/world_spec.h"

namespace worldgen {

// An enclosed area smaller than this share of the planet is a basin, not an
// ocean. On Earth it is about 1 million km2: more than the Caspian Sea, less
// than the Mediterranean.
inline constexpr double kSmallestOceanShare = 0.002;

// How strongly each process has worked on a cell, 0 to about 1. Relief knows this
// while it raises the land; geology reads it afterwards. Not part of the atlas.
struct Traces {
    std::vector<double> arc;        // volcanoes above a diving plate
    std::vector<double> squeezed;   // height gained, as a share of the most that can stand
    std::vector<double> old_belt;   // thickening left from belts of long ago
    std::vector<double> stretched;  // share of the crust's thickness lost
    std::vector<double> foreland;   // bent down beside a belt
    std::vector<double> margin;     // thinned edge of a continent
    std::vector<double> plume_km;   // height built by mantle plumes
};

// Fills plates, plate, crust, boundary, closing_rate and ocean_crust_age.
void build_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills crust_thickness, elevation (relative to sea level), surface and summary.
Traces build_relief(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills insolation and the solar constant.
void build_insolation(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills the climate columns. Reads elevation and insolation.
Climate build_climate(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Lowers elevation where rivers cut and fills hollows with what they carry.
void cut_valleys(const Grid& grid, const Climate& climate, WorldAtlas& atlas);

// Lets rain run off through the year: fills water_level, downstream and the flow
// of rivers.
void build_rivers(const Grid& grid, const Climate& climate, WorldAtlas& atlas);

// Fills rock, rock_age, sediment and setting.
void build_geology(const WorldSpec& spec, const Grid& grid, const Traces& traces,
                   WorldAtlas& atlas);

// Whether a type can form in a cell: the only rule for where deposits may lie.
bool can_form(const DepositType& type, const WorldSpec& spec, const PhysicalLayer& layer,
              std::size_t cell);

// Fills deposit_types and deposits. Reads the physical layer and changes nothing.
void build_deposits(const WorldSpec& spec, const Grid& grid, const std::vector<DepositType>& types,
                    WorldAtlas& atlas);

}  // namespace worldgen
