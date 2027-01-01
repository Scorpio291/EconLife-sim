#pragma once

// The planet as H3 cells with their neighbours.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "vec3.h"

namespace worldgen {

inline constexpr uint32_t kNoCell = 0xFFFFFFFFu;

struct Grid {
    double radius_km = 0.0;
    std::vector<uint64_t> cell;  // sorted
    std::vector<double> latitude_deg;
    std::vector<double> longitude_deg;
    std::vector<Vec3> center;  // on the unit sphere
    std::vector<double> area_km2;
    // Neighbours of i are neighbor[first_neighbor[i] .. first_neighbor[i + 1]).
    std::vector<uint32_t> first_neighbor;
    std::vector<uint32_t> neighbor;

    // Distance between the centres of neighbouring cells, on average.
    double spacing_km = 0.0;

    std::size_t size() const { return cell.size(); }
    double distance_km(uint32_t a, uint32_t b) const {
        return radius_km * angle_between(center[a], center[b]);
    }
};

Grid build_grid(int resolution, double radius_km);

uint32_t find_cell(const std::vector<uint64_t>& sorted_cells, uint64_t cell);
uint64_t cell_at(double latitude_deg, double longitude_deg, int resolution);

// Averages values over a distance.
std::vector<double> spread(const Grid& grid, std::vector<double> value, double km);

// The nearest of many source cells, for every cell.
struct NearestSource {
    std::vector<double> distance;  // km along the surface; infinity where none reaches
    std::vector<uint32_t> source;  // kNoCell where none reaches
};
// Reach spreads from cell to cell where `allowed(from, to)`. The distance is then
// measured straight to the source, because a path over hexagons is up to 15% too
// long in some directions and would draw their grain into the result.
NearestSource nearest_source(const Grid& grid, const std::vector<uint32_t>& sources,
                             const std::function<bool(uint32_t, uint32_t)>& allowed);

}  // namespace worldgen
