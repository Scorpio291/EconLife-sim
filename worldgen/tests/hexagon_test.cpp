#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <set>

#include "made.h"
#include "worldgen/hexagons.h"

using namespace worldgen;
using Catch::Approx;

namespace {
WorldAtlas planet() {
    WorldSpec spec;
    spec.seed = 2;
    return made(spec);
}
}  // namespace

TEST_CASE("Hexagon lines cover the whole planet, each side once", "[worldgen][hexagons]") {
    for (const int resolution : {0, 1, 2}) {
        const HexagonLines lines = hexagon_lines(0.0, 0.0, 180.0, resolution);
        REQUIRE(lines.ends.size() == 6 * lines.between_sets.size());
        // Three sides meet wherever sides end, so nothing is left out or given twice.
        std::map<std::array<long, 3>, int> meet;
        for (std::size_t k = 0; k < lines.ends.size(); k += 3) {
            const auto at = [&](std::size_t axis) {
                return std::lround(lines.ends[k + axis] * 1e7);
            };
            ++meet[{at(0), at(1), at(2)}];
        }
        long corners = 0;
        for (const auto& [place, count] : meet) {
            REQUIRE((count == 2 || count == 3));  // two where a side goes on in a second piece
            corners += count == 3 ? 1 : 0;
        }
        // Euler: a ball of n cells, three of which meet in each corner, has 2 n - 4 of those.
        const long cells = 2 + 120 * std::lround(std::pow(7.0, resolution));
        REQUIRE(corners == 2 * cells - 4);
    }
}

TEST_CASE("Lines between sets of hexagons close around each set", "[worldgen][hexagons]") {
    const HexagonLines lines = hexagon_lines(0.0, 0.0, 180.0, 2);
    std::map<std::array<long, 3>, int> meet;
    for (std::size_t k = 0; k < lines.between_sets.size(); ++k) {
        if (lines.between_sets[k] == 0)
            continue;
        for (const std::size_t end : {6 * k, 6 * k + 3})
            ++meet[{std::lround(lines.ends[end] * 1e7), std::lround(lines.ends[end + 1] * 1e7),
                    std::lround(lines.ends[end + 2] * 1e7)}];
    }
    for (const auto& [place, count] : meet)
        REQUIRE(count >= 2);  // no loose ends
}

TEST_CASE("A small view gets the lines around it and no more", "[worldgen][hexagons]") {
    // Some places on all kinds of edges of the grid, and both poles.
    for (const auto& [lat, lng] :
         {std::pair{52.0, 10.0}, {-89.9, 40.0}, {90.0, 0.0}, {0.01, 179.99}, {58.28, 10.536}}) {
        const HexagonLines lines = hexagon_lines(lat, lng, 0.05, 8);
        // 5.6 km to all sides hold some 130 of the mean 0.74 km2, with three sides each. The
        // two sides' length beyond make that 190, or 310 where they are smallest (0.44 km2),
        // and the outermost add a side or two of their own.
        REQUIRE(lines.between_sets.size() > 390);
        REQUIRE(lines.between_sets.size() < 1000);
        // Every hexagon within reach has all its sides.
        std::set<std::array<long, 3>> ends;
        for (std::size_t k = 0; k < lines.ends.size(); k += 3)
            ends.insert({std::lround(lines.ends[k] * 1e9), std::lround(lines.ends[k + 1] * 1e9),
                         std::lround(lines.ends[k + 2] * 1e9)});
        for (int k = 0; k < 40; ++k) {
            const double angle = 0.7 * k, away = 0.05 * k / 40.0;
            const double c = std::max(0.01, std::cos(lat * 3.14159265 / 180.0));
            const double la = std::clamp(lat + away * std::sin(angle), -90.0, 90.0);
            const double lo = lat > 89.99 || lat < -89.8 ? lng : lng + away * std::cos(angle) / c;
            const std::vector<double> outline = hexagon_outline(hexagon_at(la, lo, 8));
            for (std::size_t e = 0; e < outline.size(); e += 3) {
                bool found = false;
                for (long dx = -1; dx <= 1 && !found; ++dx)
                    for (long dy = -1; dy <= 1 && !found; ++dy)
                        for (long dz = -1; dz <= 1 && !found; ++dz)
                            found = ends.count({std::lround(outline[e] * 1e9) + dx,
                                                std::lround(outline[e + 1] * 1e9) + dy,
                                                std::lround(outline[e + 2] * 1e9) + dz}) > 0;
                REQUIRE(found);
            }
        }
    }
}

TEST_CASE("Hexagons know what is in them", "[worldgen][hexagons]") {
    const WorldAtlas atlas = planet();
    const Terrain terrain(atlas);
    // The grid's own size: what the atlas says of the cell.
    const PhysicalLayer& p = atlas.physical;
    const auto top = static_cast<std::size_t>(
        std::max_element(p.elevation_m.begin(), p.elevation_m.end()) - p.elevation_m.begin());
    const Hexagon high = look_at_hexagon(terrain, p.cell[top]);
    REQUIRE(high.land > 0.99);
    REQUIRE(high.lowest_m < high.mean_m);
    REQUIRE(high.mean_m < high.highest_m);
    REQUIRE(high.mean_m == Approx(p.elevation_m[top]).epsilon(0.3));
    REQUIRE(high.area_km2 == Approx(p.area_km2[top]).epsilon(0.001));
    REQUIRE(high.climate != ClimateZone::sea);
    const auto deep = static_cast<std::size_t>(
        std::min_element(p.elevation_m.begin(), p.elevation_m.end()) - p.elevation_m.begin());
    const Hexagon low = look_at_hexagon(terrain, p.cell[deep]);
    REQUIRE(low.land == 0.0);
    REQUIRE(low.highest_m < -2000.0);
    REQUIRE(low.climate == ClimateZone::sea);

    // The seven that it splits into are its own, and share its ground out among them.
    const Hexagon first = look_at_hexagon(
        terrain, hexagon_at(high.latitude_deg, high.longitude_deg, high.resolution + 1));
    REQUIRE(first.parent == high.cell);
    REQUIRE(first.area_km2 == Approx(high.area_km2 / 7.0).epsilon(0.1));

    // Deposits lie in one hexagon of every size.
    REQUIRE(atlas.deposits.size() > 0);
    for (const int resolution : {1, 3, 6, 9}) {
        const Hexagon with =
            look_at_hexagon(terrain, hexagon_at(atlas.deposits.latitude_deg[0],
                                                atlas.deposits.longitude_deg[0], resolution));
        REQUIRE(std::count(with.deposits.begin(), with.deposits.end(), 0u) == 1);
    }
    REQUIRE(hexagon_from_name(hexagon_name(high.cell)) == high.cell);
    REQUIRE_THROWS_AS(hexagon_from_name("not one"), WorldGenError);
}

TEST_CASE("The largest river of a planet is found in its hexagon", "[worldgen][hexagons]") {
    const WorldAtlas atlas = planet();
    const Terrain terrain(atlas);
    const PhysicalLayer& p = atlas.physical;
    const auto at = static_cast<std::size_t>(
        std::max_element(p.discharge_m3s.begin(), p.discharge_m3s.end()) - p.discharge_m3s.begin());
    const Hexagon hexagon = look_at_hexagon(terrain, p.cell[at]);
    REQUIRE(hexagon.river_m3s == Approx(p.discharge_m3s[at]));
    // Also in the one it was split from, where the places looked at are farther apart.
    REQUIRE(look_at_hexagon(terrain, hexagon.parent).river_m3s == Approx(p.discharge_m3s[at]));
}
