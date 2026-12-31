#pragma once

// Ground height at any point and any level of detail, from an atlas.
//
// The atlas holds one height for each cell, tens of kilometres wide. Terrain
// draws a smooth surface through those and adds fractal detail below the size of
// a cell: every halving of the scale adds smaller hills to the ones already
// there. The detail depends only on the seed, the place and the atlas, so any
// region can be looked at alone, in any order, and always comes out the same.

#include <array>
#include <cstdint>
#include <vector>

#include "worldgen/world_atlas.h"

namespace worldgen {

struct GroundPoint {
    double elevation_m = 0.0;  // relative to sea level
    bool sea = false;
    uint32_t cell = 0;  // position in the atlas columns
};

class Terrain {
   public:
    // Keeps a reference: the atlas must outlive the terrain and stay unchanged.
    explicit Terrain(const WorldAtlas& atlas);

    // The ground at a point. Hills smaller than about twice `spacing_km`, the
    // distance between the points asked for, are left out: sampled so far apart
    // they would only be noise. `near_cell` is any cell to start looking from;
    // a close one is faster.
    GroundPoint at(double latitude_deg, double longitude_deg, double spacing_km,
                   uint32_t near_cell = 0) const;
    // The same for a unit vector: x to 0 N 0 E, z to the north pole.
    GroundPoint at_direction(double x, double y, double z, double spacing_km,
                             uint32_t near_cell = 0) const;

    const WorldAtlas& atlas() const { return *atlas_; }
    double cell_spacing_km() const { return spacing_km_; }

   private:
    const WorldAtlas* atlas_;
    double spacing_km_ = 0.0;
    // Per cell: its centre, itself and its neighbours, the slope through them,
    // how far its influence reaches and how rough the land around it is.
    std::vector<std::array<double, 3>> center_;
    std::vector<std::array<uint32_t, 7>> around_;
    std::vector<std::array<double, 3>> slope_;
    std::vector<double> reach_;
    std::vector<double> roughness_m_;
    std::vector<uint8_t> can_flood_;
};

}  // namespace worldgen
