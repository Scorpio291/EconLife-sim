#include "grid.h"

#include <h3api.h>

#include <algorithm>
#include <limits>
#include <queue>
#include <string>
#include <tuple>

#include "worldgen/world_spec.h"

namespace worldgen {

namespace {
void require_h3(H3Error error, const char* what) {
    if (error != E_SUCCESS)
        throw WorldGenError(std::string("H3 failed: ") + what);
}
}  // namespace

uint32_t find_cell(const std::vector<uint64_t>& sorted_cells, uint64_t cell) {
    const auto it = std::lower_bound(sorted_cells.begin(), sorted_cells.end(), cell);
    if (it == sorted_cells.end() || *it != cell)
        return kNoCell;
    return static_cast<uint32_t>(it - sorted_cells.begin());
}

uint64_t cell_at(double latitude_deg, double longitude_deg, int resolution) {
    const LatLng point{degsToRads(latitude_deg), degsToRads(longitude_deg)};
    H3Index out = 0;
    require_h3(latLngToCell(&point, resolution, &out), "latLngToCell");
    return out;
}

Grid build_grid(int resolution, double radius_km) {
    Grid g;
    g.radius_km = radius_km;

    std::vector<H3Index> roots(static_cast<std::size_t>(res0CellCount()));
    require_h3(getRes0Cells(roots.data()), "getRes0Cells");
    for (const H3Index root : roots) {
        int64_t count = 0;
        require_h3(cellToChildrenSize(root, resolution, &count), "cellToChildrenSize");
        std::vector<H3Index> children(static_cast<std::size_t>(count));
        require_h3(cellToChildren(root, resolution, children.data()), "cellToChildren");
        for (const H3Index child : children) {
            if (child != 0)
                g.cell.push_back(child);
        }
    }
    std::sort(g.cell.begin(), g.cell.end());

    const std::size_t n = g.cell.size();
    g.latitude_deg.resize(n);
    g.longitude_deg.resize(n);
    g.center.resize(n);
    g.area_km2.resize(n);
    g.first_neighbor.reserve(n + 1);
    g.neighbor.reserve(n * 6);
    g.first_neighbor.push_back(0);
    for (std::size_t i = 0; i < n; ++i) {
        LatLng ll{};
        require_h3(cellToLatLng(g.cell[i], &ll), "cellToLatLng");
        g.latitude_deg[i] = radsToDegs(ll.lat);
        g.longitude_deg[i] = radsToDegs(ll.lng);
        const double c = std::cos(ll.lat);
        g.center[i] = {c * std::cos(ll.lng), c * std::sin(ll.lng), std::sin(ll.lat)};
        double area = 0.0;
        require_h3(cellAreaRads2(g.cell[i], &area), "cellAreaRads2");
        g.area_km2[i] = area * radius_km * radius_km;

        H3Index disk[7] = {};
        require_h3(gridDisk(g.cell[i], 1, disk), "gridDisk");
        std::vector<uint32_t> around;
        for (const H3Index other : disk) {
            if (other != 0 && other != g.cell[i])
                around.push_back(find_cell(g.cell, other));
        }
        std::sort(around.begin(), around.end());
        g.neighbor.insert(g.neighbor.end(), around.begin(), around.end());
        g.first_neighbor.push_back(static_cast<uint32_t>(g.neighbor.size()));
    }
    // Neighbouring hexagons of area A have centres sqrt(2 A / sqrt 3) apart.
    const double cell_area = 4.0 * kPi * radius_km * radius_km / static_cast<double>(n);
    g.spacing_km = std::sqrt(2.0 * cell_area / std::sqrt(3.0));
    return g;
}

// Averages values over a distance: each round with the neighbours spreads by 3/7
// of the spacing squared.
std::vector<double> spread(const Grid& grid, std::vector<double> value, double km) {
    const double rounds = km * km / (3.0 / 7.0 * grid.spacing_km * grid.spacing_km);
    std::vector<double> next(value.size());
    for (long k = std::lround(rounds); k > 0; --k) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            double sum = value[i];
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                sum += value[grid.neighbor[e]];
            next[i] = sum / (1 + grid.first_neighbor[i + 1] - grid.first_neighbor[i]);
        }
        value.swap(next);
    }
    return value;
}

NearestSource nearest_source(const Grid& grid, const std::vector<uint32_t>& sources,
                             const std::function<bool(uint32_t, uint32_t)>& allowed) {
    constexpr double kInfinity = std::numeric_limits<double>::infinity();
    NearestSource out;
    out.distance.assign(grid.size(), kInfinity);
    out.source.assign(grid.size(), kNoCell);

    // Ordered by distance, then source, then cell, so ties never depend on the
    // order in which the queue was filled. The key is the straight distance to
    // the source carried along, so a cell takes the nearest source its
    // neighbours know of.
    // The straight line through the planet sorts the same and is quick to find.
    const auto apart = [&grid](uint32_t a, uint32_t b) {
        const Vec3 line = grid.center[a] - grid.center[b];
        return dot(line, line);
    };
    std::vector<double> offered(grid.size(), kInfinity);
    using Entry = std::tuple<double, uint32_t, uint32_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    for (const uint32_t s : sources)
        queue.emplace(0.0, s, s);
    while (!queue.empty()) {
        const auto [line, source, cell] = queue.top();
        queue.pop();
        if (out.source[cell] != kNoCell)
            continue;
        out.distance[cell] = grid.distance_km(source, cell);
        out.source[cell] = source;
        for (uint32_t k = grid.first_neighbor[cell]; k < grid.first_neighbor[cell + 1]; ++k) {
            const uint32_t next = grid.neighbor[k];
            if (out.source[next] != kNoCell || !allowed(cell, next))
                continue;
            const double offer = apart(source, next);
            if (offer <= offered[next]) {  // on a tie the queue picks the lower source
                offered[next] = offer;
                queue.emplace(offer, source, next);
            }
        }
    }
    return out;
}

}  // namespace worldgen
