#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/world_atlas.h"

namespace worldgen {

enum class MapLayer : uint8_t { elevation, plates, boundaries, crust_age, insolation };

// Accepts the enum's names. Throws WorldGenError for anything else.
MapLayer map_layer_from_name(const std::string& name);

struct MapImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;  // width * height * 3, north at the top, 180 W at the left
};

// Equirectangular map of the whole planet, width : height = 2 : 1.
MapImage render_map(const WorldAtlas& atlas, MapLayer layer, uint32_t width);
void write_png(const MapImage& image, const std::string& file);

}  // namespace worldgen
