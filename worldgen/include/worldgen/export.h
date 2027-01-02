#pragma once

// Part of a planet, or all of it, as files that game engines and 3D programs can read: heights,
// water, colours and ground types as pictures of one size, and the deposits as a list.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "worldgen/terrain.h"

namespace worldgen {

// Engines differ in the sizes of land that they take, and in the numbers that they ask for.
enum class Engine : uint8_t { any, unity, unreal, godot, blender };
// Accepts the enum's names. Throws WorldGenError for anything else.
Engine engine_from_name(const std::string& name);

// A square of land, laid flat as seen from straight above its middle, north up.
struct ExportArea {
    double latitude_deg = 0.0;
    double longitude_deg = 0.0;
    double across_km = 50.0;  // from the first point to the last; at most half a planet radius
};

struct ExportOptions {
    Engine engine = Engine::any;
    uint32_t points = 0;   // along each side; 0 = a size that suits the engine
    uint32_t threads = 0;  // 0 = as many as the machine has. The files are the same with any number
};

// Gets each file when it is done. So a game can put them where it likes.
using TakeFile = std::function<void(const std::string& name, const std::vector<uint8_t>& bytes)>;

// Refuses sizes that the engine would not take, and names those that it does.
void export_area(const Terrain& terrain, const ExportArea& area, const ExportOptions& options,
                 const TakeFile& take);
// The whole planet, twice as wide as high, each degree of latitude and of longitude equally long
// (equirectangular), for a ball to be seen from space. `width` is in pixels.
void export_planet(const Terrain& terrain, uint32_t width, const TakeFile& take);

}  // namespace worldgen
