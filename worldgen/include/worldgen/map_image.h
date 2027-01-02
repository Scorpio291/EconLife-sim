#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/habitation.h"
#include "worldgen/magic.h"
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
    climate,  // ClimateZone
    rocks,    // the kind of rock at the surface
    people,   // how many live on each km2; only for a planet that has been settled
    roads,    // a road map; only for a planet that has been settled
    magic,    // fields and zones; only for a planet that has them
    ground,   // natural without light and shade, for a game that lights the land itself
};

// Accepts the enum's names. Throws WorldGenError for anything else.
MapLayer map_layer_from_name(const std::string& name);

struct MapImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;  // width * height * 3, north at the top, 180 W at the left
};

// What lies on top of the planet, each only if it is there. They must come from the
// same terrain. The natural map shows all of them.
struct Layers {
    Places* people = nullptr;
    Ways* ways = nullptr;
    const Magic* magic = nullptr;
};

// What lies on the ground, for a game that covers it with its own materials.
enum class GroundType : uint8_t { bed, sand, dry_grass, grass, tundra, forest, rock, snow };
inline constexpr std::size_t kGroundTypes = 8;
// How much of a place is of each type; together 1. `bed` is all that lies under water. Fields
// count as grass.
using GroundShares = std::array<float, kGroundTypes>;
// The ground behind each pixel of a picture, row by row from the top. Those beside
// the planet are empty.
struct GroundSamples {
    std::vector<GroundPoint> points;
    std::vector<GroundShares> shares;  // follow the natural layer, and mean nothing with others
};

// Equirectangular map of the whole planet, width : height = 2 : 1.
MapImage render_map(const Terrain& terrain, MapLayer layer, uint32_t width, const Layers& on = {},
                    GroundSamples* samples = nullptr);
MapImage render_map(const WorldAtlas& atlas, MapLayer layer, uint32_t width);

// The planet seen from straight above a point, as in a photograph from far away.
// `half_width` is in planet radii: 1 shows half the planet, 0.01 about 130 km of
// Earth. North is up at the centre. Pixels beside the planet are black. One call makes at most
// 4096 x 4096 pixels.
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
                     const Layers& on = {}, GroundSamples* samples = nullptr);

// A square of the planet, for a map that is made once, kept and put together again. The
// planet is wrapped in a cube; level 0 is a whole side of it and each level halves the
// squares. Tiles of one level fit together without a seam. Sides 0 to 3 lie around the
// equator from 0 E towards the east, 4 is the north and 5 the south. In tile coordinates
// s and t from 0 to 1, rightwards and down over the whole side, u = tan((s - 0.5) * pi / 2)
// and v = tan((0.5 - t) * pi / 2), the direction out + u * right + v * up is:
//   side  out  right  up        side  out  right  up
//   0     +x   +y     +z        3     -y   +x     +z
//   1     +y   -x     +z        4     +z   +y     -x
//   2     -x   -y     +z        5     -z   +y     +x
struct Tile {
    uint32_t face = 0;
    uint32_t level = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 256;  // pixels, and as many rows
};
MapImage render_tile(const Terrain& terrain, MapLayer layer, const Tile& tile,
                     const Layers& on = {});
void write_png(const MapImage& image, const std::string& file);

}  // namespace worldgen
