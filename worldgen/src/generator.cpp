#include "worldgen/generator.h"

#include "grid.h"
#include "ice.h"
#include "meanders.h"
#include "stages.h"

namespace worldgen {

WorldAtlas generate(const WorldSpec& spec, const std::vector<DepositType>& deposit_types) {
    validate(spec);
    const Grid grid = build_grid(spec.base_resolution, spec.planet.radius_km);

    WorldAtlas atlas;
    atlas.spec = spec;
    PhysicalLayer& layer = atlas.physical;
    layer.cell = grid.cell;
    layer.latitude_deg.assign(grid.latitude_deg.begin(), grid.latitude_deg.end());
    layer.longitude_deg.assign(grid.longitude_deg.begin(), grid.longitude_deg.end());
    layer.area_km2 = grid.area_km2;

    build_plates(spec, grid, atlas);
    const Traces traces = build_relief(spec, grid, atlas);
    build_insolation(spec, grid, atlas);
    // Rain decides what rivers cut, and valleys and worn mountains change the climate.
    cut_valleys(grid, build_climate(spec, grid, atlas), atlas);
    strike(spec, grid, atlas);
    const Climate climate = build_climate(spec, grid, atlas);
    build_rivers(grid, climate, atlas);
    build_geology(spec, grid, traces, atlas);
    // Ice follows the valleys and the rock, and rivers run over the ground that it leaves.
    const IceAges ages = follow_ice_ages(spec, grid, climate, atlas);
    let_rise(grid, ages, atlas);
    build_rivers(grid, climate, atlas);
    build_geology(spec, grid, traces, atlas);
    cut_gorges(grid, traces, atlas);
    carve_ice(grid, ages, atlas);
    build_deltas(climate, atlas);
    atlas.meanders = grow_meanders(spec.seed);
    fill_craters(grid, climate, atlas);
    build_deposits(spec, grid, deposit_types, atlas);
    return atlas;
}

std::size_t WorldAtlas::index_of(uint64_t h3_cell) const {
    const uint32_t i = find_cell(physical.cell, h3_cell);
    if (i == kNoCell)
        throw WorldGenError("cell is not part of this atlas");
    return i;
}

std::size_t WorldAtlas::index_at(double latitude_deg, double longitude_deg) const {
    return index_of(cell_at(latitude_deg, longitude_deg, spec.base_resolution));
}

}  // namespace worldgen
