#include <h3api.h>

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
        REQUIRE(lines.ends.size() == 6 * lines.sizes.size());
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
    for (std::size_t k = 0; k < lines.sizes.size(); ++k) {
        if (lines.sizes[k] == 2)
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
        REQUIRE(lines.sizes.size() > 390);
        REQUIRE(lines.sizes.size() < 1000);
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

TEST_CASE("Lines of hexagons stay where they are at every split", "[worldgen][hexagons]") {
    using Piece = std::array<double, 6>;
    // All pieces that part hexagons of some size or larger ones, near the middle of the view.
    const auto pieces = [](const HexagonLines& lines, int size, double lat, double lng,
                           double reach_deg) {
        const double a = lat * 3.14159265358979 / 180.0, b = lng * 3.14159265358979 / 180.0;
        const std::array<double, 3> up{std::cos(a) * std::cos(b), std::cos(a) * std::sin(b),
                                       std::sin(a)};
        std::vector<Piece> out;
        for (std::size_t k = 0; k < lines.sizes.size(); ++k) {
            if (lines.sizes[k] > size)
                continue;
            Piece p{};
            double off = 0.0;
            for (std::size_t i = 0; i < 6; ++i)
                p[i] = lines.ends[6 * k + i];
            for (std::size_t i = 0; i < 3; ++i)
                off += (0.5 * (p[i] + p[i + 3]) - up[i]) * (0.5 * (p[i] + p[i + 3]) - up[i]);
            if (std::sqrt(off) < reach_deg * 3.14159265358979 / 180.0)
                out.push_back(p);
        }
        return out;
    };
    // Plain country, both poles, a pentagon, and two edges of the faces that the grid is
    // folded from, at all sizes that the viewer shows.
    const std::array<std::pair<double, double>, 6> places{
        {{52.0, 10.0}, {-90.0, 0.0}, {90.0, 0.0}, {0.01, 179.99}, {58.28, 10.536}, {39.1, 122.3}}};
    for (const auto& [lat, lng] : places) {
        for (int size = 1; size <= 11; ++size) {
            const double side = 11.5 / std::pow(7.0, 0.5 * size);  // degrees
            const double reach = std::min(60.0, 5.0 * side);
            const auto large =
                pieces(hexagon_lines(lat, lng, reach, size, 3), size, lat, lng, 0.6 * reach);
            REQUIRE(large.size() > 200);
            // The same lines, as the smaller ones have them: some worked out on the flat faces
            // and some by H3 itself, which knows nothing of the former.
            for (const int down : {1, 3}) {
                auto small = pieces(hexagon_lines(lat, lng, reach, size + down, 3 - down), size,
                                    lat, lng, 0.7 * reach);
                std::sort(small.begin(), small.end());
                const double close = 1.0e-4 * side * 3.14159265358979 / 180.0;
                std::size_t missing = 0;
                for (const Piece& p : large) {
                    const auto found = [&](const Piece& want) {
                        Piece low = want;
                        low[0] -= close;
                        for (auto it = std::lower_bound(small.begin(), small.end(), low);
                             it != small.end() && (*it)[0] <= want[0] + close; ++it) {
                            double far = 0.0;
                            for (std::size_t i = 0; i < 6; ++i)
                                far = std::max(far, std::abs((*it)[i] - want[i]));
                            if (far < close)
                                return true;
                        }
                        return false;
                    };
                    if (!found(p) && !found({p[3], p[4], p[5], p[0], p[1], p[2]}))
                        ++missing;
                }
                INFO(lat << " " << lng << " size " << size << " down " << down);
                CHECK(missing == 0);
            }
        }
    }
    // A place is in the same hexagon whether it is looked up at once or by way of smaller ones.
    for (int k = 0; k < 2000; ++k) {
        const double lat = 89.0 * std::sin(1.7 * k), lng = 180.0 * std::sin(2.3 * k + 1.0);
        uint64_t cell = hexagon_at(lat, lng, 9);
        for (int size = 8; size >= 0; --size) {
            H3Index up = 0;
            REQUIRE(cellToParent(cell, size, &up) == E_SUCCESS);
            REQUIRE(hexagon_at(lat, lng, size) == up);
            cell = up;
        }
    }
}

TEST_CASE("The outline of a hexagon closes", "[worldgen][hexagons]") {
    for (const auto& [lat, lng] : {std::pair{52.0, 10.0}, {58.28, 10.536}, {39.1, 122.3}}) {
        for (const int size : {0, 1, 4, 9}) {
            const std::vector<double> out = hexagon_outline(hexagon_at(lat, lng, size), 3);
            REQUIRE(out.size() >= 6 * 5 * 27);
            for (std::size_t k = 3; k < out.size() + 3; k += 6)
                for (std::size_t i = 0; i < 3; ++i)
                    REQUIRE(out[(k + i) % out.size()] ==
                            Approx(out[(k + 3 + i) % out.size()]).margin(1.0e-9));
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
    // In dry country a river is largest before it leaves the cell: the sun and its bed take more
    // than the land there adds. But no more runs in it than comes in and falls there.
    double comes_m3s = 0.0;
    for (std::size_t i = 0; i < p.cell.size(); ++i)
        if (p.downstream[i] == at)
            comes_m3s += static_cast<double>(p.discharge_m3s[i]);
    REQUIRE(hexagon.river_m3s >= 0.9999 * static_cast<double>(p.discharge_m3s[at]));
    REQUIRE(hexagon.river_m3s <=
            1.0001 * std::max(comes_m3s, static_cast<double>(p.discharge_m3s[at])));
    // Also in the one it was split from, where the places looked at are farther apart.
    REQUIRE(look_at_hexagon(terrain, hexagon.parent).river_m3s ==
            Approx(hexagon.river_m3s).epsilon(0.01));
}
