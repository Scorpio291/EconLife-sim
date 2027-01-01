#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/habitation.h"
#include "worldgen/network.h"
#include "worldgen/terrain.h"
#include "worldgen/world_atlas.h"

namespace worldgen {

enum class MapLayer : uint8_t {
    elevation,
    plates,
    boundaries,
    crust_age,
    insolation,
    natural,  // the colours of the ground as seen from above
    temperature,
    precipitation,
    rocks,   // the kind of rock at the surface
    people,  // how many live on each km2; only for a planet that has been settled
    roads,   // a road map; only for a planet that has been settled
};

// Accepts the enum's names. Throws WorldGenError for anything else.
MapLayer map_layer_from_name(const std::string& name);

struct MapImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;  // width * height * 3, north at the top, 180 W at the left
};

// Equirectangular map of the whole planet, width : height = 2 : 1.
// With `people`, farmland, villages and towns are drawn on the natural map too. They
// must come from the same terrain.
MapImage render_map(const Terrain& terrain, MapLayer layer, uint32_t width,
                    Places* people = nullptr, Ways* ways = nullptr);
MapImage render_map(const WorldAtlas& atlas, MapLayer layer, uint32_t width);

// The planet seen from straight above a point, as in a photograph from far away.
// `half_width` is in planet radii: 1 shows half the planet, 0.01 about 130 km of
// Earth. North is up at the centre. Pixels beside the planet are black.
struct View {
    double latitude_deg = 0.0;
    double longitude_deg = 0.0;
    double half_width = 1.0;
    uint32_t width = 1024;
    uint32_t height = 1024;
    // Only these rows of the picture, so that it can be made in parts; rows 0
    // stands for all from `top` down.
    uint32_t top = 0;
    uint32_t rows = 0;
};
MapImage render_view(const Terrain& terrain, MapLayer layer, const View& view,
                     Places* people = nullptr, Ways* ways = nullptr);
void write_png(const MapImage& image, const std::string& file);

}  // namespace worldgen
