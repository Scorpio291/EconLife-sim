// The generator as called from the browser viewer. Built by build.sh with
// Emscripten; not part of the normal build.

#include <cstdint>
#include <exception>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "worldgen/generator.h"
#include "worldgen/map_image.h"

namespace {
worldgen::WorldAtlas g_atlas;
std::optional<worldgen::Terrain> g_terrain;
worldgen::MapImage g_image;
std::vector<float> g_deposits;
std::string g_text;
}  // namespace

extern "C" {

// Returns 1 and keeps the planet, or returns 0 and leaves the reason in wg_text().
int wg_generate(const char* spec_json) {
    try {
        g_terrain.reset();
        g_atlas = worldgen::generate(worldgen::spec_from_json(spec_json));
        g_terrain.emplace(g_atlas);
        const worldgen::PlanetSummary& s = g_atlas.summary;
        std::ostringstream out;
        out << "{\"cells\":" << g_atlas.cell_count() << ",\"plates\":" << g_atlas.plates.size()
            << ",\"surface\":" << s.surface_area_km2 << ",\"land\":" << s.land_fraction
            << ",\"highest\":" << s.max_elevation_m << ",\"deepest\":" << s.min_elevation_m
            << ",\"mean_land\":" << s.mean_land_elevation_m
            << ",\"warmth\":" << s.mean_temperature_c
            << ",\"rain\":" << s.mean_land_precipitation_mm << ",\"river\":" << s.largest_river_m3s
            << ",\"deposits\":" << g_atlas.deposits.size() << ",\"hash\":\"" << std::hex
            << worldgen::content_hash(g_atlas) << "\"}";
        g_text = out.str();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

const char* wg_text() {
    return g_text.c_str();
}

// Six numbers for each deposit: latitude, longitude, type, million tonnes of ore,
// grade and depth in metres. wg_generate() tells how many there are.
const float* wg_deposits() {
    const worldgen::DepositLayer& d = g_atlas.deposits;
    g_deposits.clear();
    for (std::size_t i = 0; i < d.size(); ++i) {
        for (const float v :
             {static_cast<float>(d.latitude_deg[i]), static_cast<float>(d.longitude_deg[i]),
              static_cast<float>(d.type[i]), static_cast<float>(d.ore_tonnes[i] / 1.0e6),
              d.grade[i], d.depth_m[i]})
            g_deposits.push_back(v);
    }
    return g_deposits.data();
}

const char* wg_deposit_types() {
    g_text = worldgen::deposit_types_to_csv(g_atlas.deposit_types);
    return g_text.c_str();
}

// RGB pixels of the kept planet, width * width / 2 * 3 bytes; null on failure.
const uint8_t* wg_map(const char* layer, uint32_t width) {
    try {
        g_image =
            worldgen::render_map(g_terrain.value(), worldgen::map_layer_from_name(layer), width);
        return g_image.rgb.data();
    } catch (const std::exception& e) {
        g_text = e.what();
        return nullptr;
    }
}

// RGB pixels of the ground seen from above a place; null on failure.
const uint8_t* wg_view(const char* layer, double latitude_deg, double longitude_deg,
                       double half_width, uint32_t width, uint32_t height, uint32_t top,
                       uint32_t rows) {
    try {
        g_image = worldgen::render_view(
            g_terrain.value(), worldgen::map_layer_from_name(layer),
            {latitude_deg, longitude_deg, half_width, width, height, top, rows});
        return g_image.rgb.data();
    } catch (const std::exception& e) {
        g_text = e.what();
        return nullptr;
    }
}
}
