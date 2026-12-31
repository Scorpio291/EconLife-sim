#pragma once

// The stages of the physical layer, in the order generator.cpp runs them.

#include <cstdint>
#include <vector>

#include "grid.h"
#include "worldgen/world_atlas.h"
#include "worldgen/world_spec.h"

namespace worldgen {

// An enclosed area smaller than this share of the planet is a basin, not an
// ocean. On Earth it is about 1 million km2: more than the Caspian Sea, less
// than the Mediterranean.
inline constexpr double kSmallestOceanShare = 0.002;

// Fills plates, plate, crust, boundary, closing_rate and ocean_crust_age.
void build_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills crust_thickness, elevation (relative to sea level), surface and summary.
void build_relief(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills insolation and the solar constant.
void build_insolation(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills temperature and precipitation. Reads elevation and insolation.
void build_climate(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Lets rain run off: lowers elevation where rivers cut, fills hollows, and fills
// water_level, downstream and discharge.
void build_rivers(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

}  // namespace worldgen
