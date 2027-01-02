#include "worldgen/terrain.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "made.h"
#include "streams.h"
#include "worldgen/generator.h"
#include "worldgen/map_image.h"

using namespace worldgen;

namespace {
WorldAtlas planet(uint64_t seed, int resolution = 3) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = resolution;
    return made(spec);
}

// The height difference over a break between two points, if there is one: between points ever
// closer together a slope rises ever less, and a break as much as before.
double break_between(const Terrain& terrain, double low, double high, double lng, double spacing_km,
                     uint32_t near) {
    double at_low = terrain.at(low, lng, spacing_km, near).elevation_m;
    double at_high = terrain.at(high, lng, spacing_km, near).elevation_m;
    for (int half = 0; half < 14; ++half) {
        const double middle = 0.5 * (low + high);
        const double there = terrain.at(middle, lng, spacing_km, near).elevation_m;
        if (std::abs(there - at_low) > std::abs(at_high - there)) {
            high = middle;
            at_high = there;
        } else {
            low = middle;
            at_low = there;
        }
    }
    return std::abs(at_high - at_low);
}

// Root mean square height difference over a distance, on lines across the planet.
double swing(const Terrain& terrain, double apart_km, double spacing_km) {
    const double step = apart_km / terrain.atlas().spec.planet.radius_km * 180.0 / 3.14159265;
    double sum = 0.0;
    int count = 0;
    for (double lat = -60.0; lat <= 60.0; lat += 5.4) {
        for (double lng = -180.0; lng < 180.0; lng += 6.2) {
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
    // Without detail, over points 100 m apart, height moves by a few metres only, or by a
    // slope: ice leaves walls steeper than that. (A river has banks.)
    const double none = 10.0 * terrain.cell_spacing_km();
    const double step = 0.1 / atlas.spec.planet.radius_km * 180.0 / 3.14159265;
    for (double start = -70.0; start < 70.0; start += 9.0) {
        GroundPoint before = terrain.at(start, 20.0, none);
        for (int k = 1; k <= 4000; ++k) {
            const GroundPoint now = terrain.at(start + k * step, 20.0, none);
            if (now.water == before.water && std::abs(now.elevation_m - before.elevation_m) > 25.0)
                REQUIRE(break_between(terrain, start + (k - 1) * step, start + k * step, 20.0, none,
                                      before.cell) < 0.5);
            before = now;
        }
    }
}

TEST_CASE("worldgen: valleys have no steps, whatever was asked before", "[worldgen]") {
    const WorldAtlas atlas = planet(9);
    const Terrain terrain(atlas), again(atlas);
    // Points 10 m apart with every detail there is. Cliffs are fine, breaks are not: between
    // two points ever closer together a cliff rises ever less, and a break as much as before.
    const double step = 0.01 / atlas.spec.planet.radius_km * 180.0 / 3.14159265;
    for (double start = -56.0; start < 60.0; start += 13.0) {
        for (const double lng : {20.0, 110.0, -70.0}) {
            GroundPoint before = terrain.at(start, lng, 0.01);
            for (int k = 1; k <= 1500; ++k) {
                const GroundPoint now = terrain.at(start + k * step, lng, 0.01, before.cell);
                if (now.water == Water::none && before.water == Water::none) {
                    CAPTURE(start, lng, k);
                    if (std::abs(now.elevation_m - before.elevation_m) > 5.0) {
                        REQUIRE(break_between(terrain, start + (k - 1) * step, start + k * step,
                                              lng, 0.01, before.cell) < 0.5);
                    }
                }
                before = now;
            }
            // Coming from elsewhere, the last point is the same.
            REQUIRE(again.at(start + 1500 * step, lng, 0.01).elevation_m == before.elevation_m);
        }
    }
}

TEST_CASE("worldgen: small streams join into larger ones and run downhill", "[worldgen]") {
    WorldSpec spec;
    const double radius = spec.planet.radius_km;
    const Streams streams(7, radius, 120.0, 3);
    REQUIRE(streams.levels().size() > 4);
    // A plane that falls to the south and lies high above the sea. The rock is too even to
    // leave hollows.
    const Streams::Ground ground = [&](const Vec3& at, std::size_t, uint32_t) {
        StreamGround g;
        g.height_m = 3000.0 + 20.0 * radius * at.z;
        g.relief_m = 5.0;
        return g;
    };
    const Vec3 middle = normalized({1.0, 0.2, 0.3});
    for (std::size_t level = 0; level < streams.levels().size(); ++level) {
        const std::vector<Stretch> all = streams.near(middle, level, 0, ground);
        REQUIRE(all.size() > 2);
        bool meets = false;
        for (const Stretch& s : all) {
            REQUIRE(s.to_m < s.from_m);
            REQUIRE(s.to_km2 >= s.from_km2);
            REQUIRE(length(s.to - s.from) * radius < 2.7 * streams.levels()[level].apart_km);
            // It goes on from where it ends.
            bool on = false;
            for (const Stretch& next : streams.near(s.to, level, 0, ground)) {
                on = on || length(next.from - s.to) == 0.0;
                meets = meets || (length(next.to - s.to) == 0.0 && length(next.from - s.from) > 0);
            }
            REQUIRE(on);
        }
        REQUIRE(meets);
    }
}

TEST_CASE("worldgen: no stream runs uphill where the relief changes", "[worldgen]") {
    WorldSpec spec;
    const double radius = spec.planet.radius_km;
    const Streams streams(7, radius, 120.0, 3);
    // Relief from 10 to 590 m, so that many a stream would cut deeper than the next one down.
    const Streams::Ground ground = [&](const Vec3& at, std::size_t, uint32_t) {
        StreamGround g;
        g.height_m = 3000.0 + 20.0 * radius * at.z;
        g.relief_m = 300.0 + 290.0 * std::sin(at.y * 9.0e4);
        return g;
    };
    for (double y = 0.0; y < 0.5; y += 0.01) {
        const Vec3 middle = normalized({1.0, y, 0.3});
        for (std::size_t level = 0; level < streams.levels().size(); ++level) {
            for (const Stretch& s : streams.near(middle, level, 0, ground)) {
                CAPTURE(y, level);
                REQUIRE(s.to_m <= s.from_m);
            }
        }
    }
}

TEST_CASE("worldgen: rivers leave no ridges in the lakes they cross", "[worldgen]") {
    // (The sea has come into the lakes of planet 15, where ice has pressed the land down.)
    const WorldAtlas atlas = planet(5, 4);
    const Terrain terrain(atlas);
    const PhysicalLayer& p = atlas.physical;
    const auto deep = [&](uint32_t i) {
        return p.surface[i] != static_cast<uint8_t>(Surface::ocean) &&
               p.water_level_m[i] > p.elevation_m[i] + 200.0F;
    };
    int looked = 0, dry = 0;
    for (uint32_t i = 0; i < atlas.cell_count(); ++i) {
        const uint32_t to = p.downstream[i];
        if (to == kNowhere || p.discharge_m3s[i] < 100.0F || !deep(i) || !deep(to))
            continue;
        // All of the way from the middle of one deep cell to the middle of the next.
        const float away = p.longitude_deg[to] - p.longitude_deg[i];
        if (std::abs(away) > 90.0F)
            continue;
        for (int k = 0; k <= 40; ++k) {
            const auto t = static_cast<double>(k) / 40.0;
            const GroundPoint g = terrain.at(
                static_cast<double>(p.latitude_deg[i]) * (1.0 - t) +
                    static_cast<double>(p.latitude_deg[to]) * t,
                static_cast<double>(p.longitude_deg[i]) + static_cast<double>(away) * t, 0.5, i);
            ++looked;
            dry += g.water == Water::lake ? 0 : 1;
        }
    }
    CAPTURE(looked, dry);
    REQUIRE(looked > 400);
    REQUIRE(dry < looked / 100);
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

TEST_CASE("worldgen: map tiles lie where they say and fit together", "[worldgen]") {
    const WorldAtlas atlas = planet(5);
    const Terrain terrain(atlas);
    constexpr double pi = 3.14159265358979323846;
    // The sides as map_image.h gives them: out, right and up.
    constexpr double sides[6][3][3] = {
        {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},   {{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}},
        {{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}},  {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}};
    for (uint32_t face = 0; face < 6; ++face) {
        for (const auto& [x, y] : {std::pair{1u, 6u}, {5u, 2u}}) {
            const Tile tile{face, 3, x, y, 17};
            const double a = std::tan(((x + 0.5) / 8.0 - 0.5) * pi / 2);
            const double b = std::tan((0.5 - (y + 0.5) / 8.0) * pi / 2);
            double d[3];
            for (int k = 0; k < 3; ++k)
                d[k] = (sides[face][0][k] + a * sides[face][1][k] + b * sides[face][2][k]) /
                       std::sqrt(1 + a * a + b * b);
            View view;
            view.latitude_deg = std::asin(d[2]) * 180.0 / pi;
            view.longitude_deg = std::atan2(d[1], d[0]) * 180.0 / pi;
            view.width = view.height = 17;
            view.half_width = 0.1;
            // The pixel in the middle is the same place in both.
            const size_t middle = (8 * 17 + 8) * 3;
            const MapImage square = render_tile(terrain, MapLayer::plates, tile);
            const MapImage above = render_view(terrain, MapLayer::plates, view);
            for (size_t k = middle; k < middle + 3; ++k)
                REQUIRE(square.rgb[k] == above.rgb[k]);
        }
    }

    // Four tiles make the tile above them at twice the size, seams and all.
    for (const MapLayer layer : {MapLayer::natural, MapLayer::elevation}) {
        const MapImage whole = render_tile(terrain, layer, {2, 4, 9, 5, 64});
        for (uint32_t quarter = 0; quarter < 4; ++quarter) {
            const uint32_t right = quarter % 2, down = quarter / 2;
            const MapImage part = render_tile(terrain, layer, {2, 5, 18 + right, 10 + down, 32});
            for (uint32_t row = 0; row < 32; ++row) {
                const auto from = whole.rgb.begin() + ((row + 32 * down) * 64 + 32 * right) * 3;
                REQUIRE(std::equal(from, from + 32 * 3, part.rgb.begin() + row * 32 * 3));
            }
        }
    }

    const MapLayer layer = MapLayer::elevation;
    REQUIRE_THROWS_AS(render_tile(terrain, layer, {6, 0, 0, 0, 32}), WorldGenError);
    REQUIRE_THROWS_AS(render_tile(terrain, layer, {0, 2, 4, 0, 32}), WorldGenError);
    REQUIRE_THROWS_AS(render_tile(terrain, layer, {0, 2, 0, 4, 32}), WorldGenError);
    REQUIRE_THROWS_AS(render_tile(terrain, layer, {0, 21, 0, 0, 32}), WorldGenError);
    REQUIRE_THROWS_AS(render_tile(terrain, layer, {0, 0, 0, 0, 0}), WorldGenError);
}

TEST_CASE("worldgen: valleys come in many sizes, not one repeated", "[worldgen]") {
    // Lines of 100 km, each compared with itself moved along. What stands out of the 19 km
    // around it turns over after half a valley, and comes back after a whole one where valleys
    // of one width lie side by side. In elevation maps of eight regions of Earth the two
    // are -0.29 to -0.33 and at most 0.02. The first version of these valleys, which looked
    // like wrinkled cloth from far away, had -0.51 to -0.56 and 0.07 to 0.13.
    // The widest small valleys are as far apart here as the sizes measured on Earth.
    const WorldAtlas atlas = planet(9, 4);
    const Terrain terrain(atlas);
    constexpr std::size_t kPoints = 48, kAround = 4, kShifts = 12;
    const double apart_km = 2.1;
    const double step = apart_km / atlas.spec.planet.radius_km * 180.0 / 3.14159265;
    std::array<double, kShifts + 1> alike{};
    std::size_t lines = 0;
    for (double lat = -58.0; lat < 60.0; lat += 3.0) {
        for (double lng = -178.0; lng < 180.0; lng += 6.0) {
            std::array<double, kPoints> line{};
            bool land = true;
            uint32_t cell = 0;
            for (std::size_t k = 0; k < kPoints && land; ++k) {
                const GroundPoint g =
                    terrain.at(lat + static_cast<double>(k) * step, lng, apart_km, cell);
                cell = g.cell;
                line[k] = g.elevation_m;
                land = g.near_sea == 0.0;
            }
            if (!land)
                continue;
            std::vector<double> out;
            for (std::size_t k = kAround; k + kAround < kPoints; ++k) {
                double mean = 0.0;
                for (std::size_t j = k - kAround; j <= k + kAround; ++j)
                    mean += line[j] / (2 * kAround + 1);
                out.push_back(line[k] - mean);
            }
            double square = 0.0;
            for (const double v : out)
                square += v * v / static_cast<double>(out.size());
            if (square < 1.0)
                continue;  // as flat as a lake bed
            for (std::size_t shift = 1; shift <= kShifts; ++shift) {
                const std::size_t pairs = out.size() - shift;
                for (std::size_t k = 0; k < pairs; ++k)
                    alike[shift] += out[k] * out[k + shift] / (square * static_cast<double>(pairs));
            }
            ++lines;
        }
    }
    REQUIRE(lines > 300);
    const auto lowest = std::min_element(alike.begin() + 1, alike.end());
    const double turned = *lowest / static_cast<double>(lines);
    const double back = *std::max_element(lowest, alike.end()) / static_cast<double>(lines);
    CAPTURE(lines, turned, back);
    REQUIRE(turned > -0.45);
    REQUIRE(back < 0.05);
}
