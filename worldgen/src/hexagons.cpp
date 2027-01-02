#include "worldgen/hexagons.h"

#include <h3api.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "vec3.h"
#include "worldgen/geology.h"

namespace worldgen {

namespace {

constexpr double kDegree = kPi / 180.0;
constexpr int kLooksFiner = 3;  // three splits make 343 places to look at

void must(H3Error error) {
    if (error != E_SUCCESS)
        throw WorldGenError("H3 could not work with this hexagon");
}
Vec3 direction(const LatLng& at) {
    return {std::cos(at.lat) * std::cos(at.lng), std::cos(at.lat) * std::sin(at.lng),
            std::sin(at.lat)};
}
double unit_radius_km() {  // of the sphere that H3 measures its areas on
    static const double radius = [] {
        double km2 = 0.0;
        must(getHexagonAreaAvgKm2(0, &km2));
        return std::sqrt(km2 * 122.0 / (4.0 * kPi));
    }();
    return radius;
}
// A side that looks straight from above is an arc of a great circle.
void add_piece(std::vector<double>& out, const Vec3& a, const Vec3& b) {
    constexpr double kLongest = 3.0 * kDegree;
    const int pieces = std::max(1, static_cast<int>(std::ceil(angle_between(a, b) / kLongest)));
    Vec3 from = a;
    for (int k = 1; k <= pieces; ++k) {
        const Vec3 to = normalized(a + (b - a) * (static_cast<double>(k) / pieces));
        out.insert(out.end(), {from.x, from.y, from.z, to.x, to.y, to.z});
        from = to;
    }
}

}  // namespace

uint64_t hexagon_at(double latitude_deg, double longitude_deg, int resolution) {
    const LatLng at{latitude_deg * kDegree, longitude_deg * kDegree};
    H3Index cell = 0;
    must(latLngToCell(&at, resolution, &cell));
    return cell;
}

std::string hexagon_name(uint64_t cell) {
    std::array<char, 17> text{};
    must(h3ToString(cell, text.data(), text.size()));
    return text.data();
}

uint64_t hexagon_from_name(const std::string& name) {
    H3Index cell = 0;
    if (stringToH3(name.c_str(), &cell) != E_SUCCESS || isValidCell(cell) == 0)
        throw WorldGenError("'" + name + "' is not the name of a hexagon");
    return cell;
}

HexagonLines hexagon_lines(double latitude_deg, double longitude_deg, double reach_deg,
                           int resolution) {
    const LatLng middle{latitude_deg * kDegree, longitude_deg * kDegree};
    const double reach = std::min(kPi, reach_deg * kDegree);
    double side_km = 0.0;
    must(getHexagonEdgeLengthAvgKm(resolution, &side_km));
    const double side = side_km / unit_radius_km();
    // A ring adds one and a half sides at least; the smallest hexagons are a quarter smaller
    // than the mean.
    constexpr double kSmallest = 0.75;
    const int rings = 1 + static_cast<int>(std::ceil(reach / (1.5 * kSmallest * side)));
    std::vector<H3Index> cells;
    int64_t all = 0, near = 0;
    must(getNumCells(resolution, &all));
    must(maxGridDiskSize(rings, &near));
    if (near < all) {
        cells.assign(static_cast<std::size_t>(near), 0);
        must(gridDisk(hexagon_at(latitude_deg, longitude_deg, resolution), rings, cells.data()));
    } else {
        cells.assign(static_cast<std::size_t>(all), 0);
        std::array<H3Index, 122> roots{};
        must(getRes0Cells(roots.data()));
        std::size_t to = 0;
        for (const H3Index root : roots) {
            int64_t count = 0;
            must(cellToChildrenSize(root, resolution, &count));
            must(cellToChildren(root, resolution, cells.data() + to));
            to += static_cast<std::size_t>(count);
        }
    }
    std::erase(cells, H3Index{0});
    std::erase_if(cells, [&](H3Index cell) {
        LatLng at{};
        must(cellToLatLng(cell, &at));
        return angle_between(direction(at), direction(middle)) > reach + 2.0 * side;
    });
    std::sort(cells.begin(), cells.end());
    HexagonLines out;
    for (const H3Index cell : cells) {
        std::array<H3Index, 6> sides{};
        must(originToDirectedEdges(cell, sides.data()));
        for (const H3Index way : sides) {
            if (way == 0)
                continue;
            H3Index other = 0;
            must(getDirectedEdgeDestination(way, &other));
            if (other < cell && std::binary_search(cells.begin(), cells.end(), other))
                continue;  // the other has given it
            H3Index own_set = 0, other_set = 0;
            if (resolution > 0) {
                must(cellToParent(cell, resolution - 1, &own_set));
                must(cellToParent(other, resolution - 1, &other_set));
            }
            CellBoundary line{};
            must(directedEdgeToBoundary(way, &line));
            for (int k = 0; k + 1 < line.numVerts; ++k)
                add_piece(out.ends, direction(line.verts[k]), direction(line.verts[k + 1]));
            out.between_sets.resize(out.ends.size() / 6, own_set != other_set ? 1 : 0);
        }
    }
    return out;
}

std::vector<double> hexagon_outline(uint64_t cell) {
    CellBoundary line{};
    must(cellToBoundary(cell, &line));
    std::vector<double> out;
    for (int k = 0; k < line.numVerts; ++k)
        add_piece(out, direction(line.verts[k]), direction(line.verts[(k + 1) % line.numVerts]));
    return out;
}

Hexagon look_at_hexagon(const Terrain& terrain, uint64_t cell) {
    if (isValidCell(cell) == 0)
        throw WorldGenError("this is not a hexagon");
    const WorldAtlas& atlas = terrain.atlas();
    const double radius = atlas.spec.planet.radius_km;
    Hexagon out;
    out.cell = cell;
    out.resolution = getResolution(cell);
    out.pentagon = isPentagon(cell) != 0;
    if (out.resolution > 0)
        must(cellToParent(cell, out.resolution - 1, &out.parent));
    LatLng middle{};
    must(cellToLatLng(cell, &middle));
    out.latitude_deg = middle.lat / kDegree;
    out.longitude_deg = middle.lng / kDegree;
    must(cellAreaRads2(cell, &out.area_km2));
    out.area_km2 *= radius * radius;

    const int finer = std::min(kFinestHexagons, out.resolution + kLooksFiner);
    int64_t count = 0;
    must(cellToChildrenSize(cell, finer, &count));
    std::vector<H3Index> places(static_cast<std::size_t>(count), 0);
    must(cellToChildren(cell, finer, places.data()));
    std::erase(places, H3Index{0});
    const double apart_km = std::sqrt(out.area_km2 / static_cast<double>(places.size()));
    std::array<int, kClimateZones> zones{};
    std::vector<int> rocks(rock_names().size(), 0);
    double ground = 0.0, bottom = 0.0;
    std::array<double, 2> on_land{1.0e9, -1.0e9}, under_water{1.0e9, -1.0e9};
    int dry = 0;
    uint32_t near = 0;
    for (const H3Index place : places) {
        LatLng at{};
        must(cellToLatLng(place, &at));
        const GroundPoint g = terrain.at(at.lat / kDegree, at.lng / kDegree, apart_km, near);
        near = g.cell;
        const bool land = g.water == Water::none || g.water == Water::river;
        (land ? ground : bottom) += g.elevation_m;
        std::array<double, 2>& range = land ? on_land : under_water;
        range = {std::min(range[0], g.elevation_m), std::max(range[1], g.elevation_m)};
        out.temperature_c += g.temperature_c / static_cast<double>(places.size());
        out.precipitation_mm += g.precipitation_mm / static_cast<double>(places.size());
        ++rocks[atlas.physical.rock[g.cell]];
        if (!land)
            continue;
        ++dry;
        ++zones[atlas.physical.climate_zone[g.cell]];
        // Within reach of this place, or wide enough to cover it.
        if (g.river_distance_km < std::max(0.6 * apart_km, 0.5 * g.river_width_km))
            out.river_m3s = std::max(out.river_m3s, g.river_discharge_m3s);
        if (g.stream_distance_km < std::max(0.6 * apart_km, 0.5 * g.stream_width_km))
            out.river_m3s = std::max(out.river_m3s, g.stream_discharge_m3s);
    }
    const int wet = static_cast<int>(places.size()) - dry;
    out.land = static_cast<double>(dry) / static_cast<double>(places.size());
    out.mean_m = dry > 0 ? ground / dry : bottom / wet;
    out.lowest_m = dry > 0 ? on_land[0] : under_water[0];
    out.highest_m = dry > 0 ? on_land[1] : under_water[1];
    zones[static_cast<std::size_t>(ClimateZone::sea)] = 0;  // of coasts
    if (*std::max_element(zones.begin(), zones.end()) > 0)
        out.climate =
            static_cast<ClimateZone>(std::max_element(zones.begin(), zones.end()) - zones.begin());
    out.rock = static_cast<Rock>(std::max_element(rocks.begin(), rocks.end()) - rocks.begin());

    // Places far apart can miss a river that the atlas knows.
    const PhysicalLayer& p = atlas.physical;
    if (out.resolution <= atlas.spec.base_resolution)
        for (std::size_t i = 0; i < p.cell.size(); ++i) {
            H3Index up = 0;
            must(cellToParent(p.cell[i], out.resolution, &up));
            if (up == cell)
                out.river_m3s = std::max(out.river_m3s, static_cast<double>(p.discharge_m3s[i]));
        }

    const DepositLayer& d = atlas.deposits;
    for (std::size_t k = 0; k < d.size(); ++k)
        if (hexagon_at(d.latitude_deg[k], d.longitude_deg[k], out.resolution) == cell)
            out.deposits.push_back(static_cast<uint32_t>(k));
    return out;
}

}  // namespace worldgen
