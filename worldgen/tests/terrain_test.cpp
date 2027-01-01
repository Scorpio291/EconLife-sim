#include "worldgen/terrain.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <vector>

#include "worldgen/generator.h"
#include "worldgen/map_image.h"

using namespace worldgen;

namespace {
WorldAtlas planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return generate(spec);
}

// Root mean square height difference over a distance, on lines across the planet.
double swing(const Terrain& terrain, double apart_km, double spacing_km) {
    const double step = apart_km / terrain.atlas().spec.planet.radius_km * 180.0 / 3.14159265;
    double sum = 0.0;
    int count = 0;
    for (double lat = -60.0; lat <= 60.0; lat += 2.7) {
        for (double lng = -180.0; lng < 180.0; lng += 3.1) {
            const double d = terrain.at(lat + step, lng, spacing_km).elevation_m -
                             terrain.at(lat, lng, spacing_km).elevation_m;
            sum += d * d;
            ++count;
        }
    }
    return std::sqrt(sum / count);
}
}  // namespace

TEST_CASE("worldgen: ground height does not depend on where the search starts", "[worldgen]") {
    const WorldAtlas atlas = planet(5);
    const Terrain terrain(atlas);
    const Terrain again(atlas);
    const auto last = static_cast<uint32_t>(atlas.cell_count() - 1);
    for (double lat = -89.5; lat < 90.0; lat += 7.3) {
        for (double lng = -180.0; lng < 180.0; lng += 11.9) {
            const GroundPoint a = terrain.at(lat, lng, 0.5);
            const GroundPoint b = again.at(lat, lng, 0.5, last);
            REQUIRE(a.elevation_m == b.elevation_m);
            REQUIRE(a.water == b.water);
            REQUIRE(a.cell == b.cell);
        }
    }
}

TEST_CASE("worldgen: zooming in keeps the planet and adds smaller hills", "[worldgen]") {
    const WorldAtlas atlas = planet(5);
    const Terrain terrain(atlas);
    const double cell = terrain.cell_spacing_km();

    // Seen in steps of a cell, the ground at a cell's centre is near its height.
    double miss = 0.0, spread = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count(); i += 7) {
        const auto height = static_cast<double>(atlas.physical.elevation_m[i]);
        const double ground = terrain
                                  .at(static_cast<double>(atlas.physical.latitude_deg[i]),
                                      static_cast<double>(atlas.physical.longitude_deg[i]), cell)
                                  .elevation_m;
        miss += (ground - height) * (ground - height);
        spread += height * height;
    }
    REQUIRE(miss < 0.01 * spread);

    // Measured landscapes: a tenth of the distance has between about a tenth
    // (smooth) and half (very rugged) of the height difference.
    for (const double apart : {cell / 2.0, cell / 5.0, cell / 10.0}) {
        const double ratio = swing(terrain, apart / 10.0, 0.05) / swing(terrain, apart, 0.05);
        CAPTURE(apart, ratio);
        REQUIRE(ratio > 0.1);
        REQUIRE(ratio < 0.5);
    }
}

TEST_CASE("worldgen: the ground has no steps between cells", "[worldgen]") {
    const WorldAtlas atlas = planet(9);
    const Terrain terrain(atlas);
    // Without detail, over points 100 m apart, height moves by a few metres only.
    const double none = 10.0 * terrain.cell_spacing_km();
    const double step = 0.1 / atlas.spec.planet.radius_km * 180.0 / 3.14159265;
    for (double start = -70.0; start < 70.0; start += 9.0) {
        double before = terrain.at(start, 20.0, none).elevation_m;
        for (int k = 1; k <= 4000; ++k) {
            const double now = terrain.at(start + k * step, 20.0, none).elevation_m;
            REQUIRE(std::abs(now - before) < 25.0);
            before = now;
        }
    }
}

TEST_CASE("worldgen: a view shows the ground below it", "[worldgen]") {
    const WorldAtlas atlas = planet(5);
    const Terrain terrain(atlas);
    View view;
    view.width = 64;
    view.height = 32;
    view.half_width = 0.05;
    REQUIRE(render_view(terrain, MapLayer::elevation, view).rgb.size() == 64u * 32u * 3u);
    // Made in two parts, it is the same picture.
    const MapImage whole = render_view(terrain, MapLayer::natural, view);
    View part = view;
    part.rows = 20;
    std::vector<uint8_t> joined = render_view(terrain, MapLayer::natural, part).rgb;
    part.top = 20;
    part.rows = 12;
    const MapImage rest = render_view(terrain, MapLayer::natural, part);
    joined.insert(joined.end(), rest.rgb.begin(), rest.rgb.end());
    REQUIRE(joined == whole.rgb);

    // From far away the corners are beside the planet.
    view.half_width = 2.0;
    const MapImage far = render_view(terrain, MapLayer::plates, view);
    REQUIRE(far.rgb[0] == 0);
    REQUIRE(far.rgb[(16 * 64 + 32) * 3] > 0);

    view.half_width = 0.0;
    REQUIRE_THROWS_AS(render_view(terrain, MapLayer::elevation, view), WorldGenError);
    view.half_width = 1.0;
    view.latitude_deg = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_THROWS_AS(render_view(terrain, MapLayer::elevation, view), WorldGenError);
}
