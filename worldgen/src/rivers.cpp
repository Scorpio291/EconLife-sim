// Rivers: where rain runs, the valleys it cuts and the lakes it leaves.

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <tuple>

#include "stages.h"

namespace worldgen {

namespace {

constexpr double kM3sPerMmKm2 = 1000.0 / 3.156e7;  // 1 mm a year on 1 km2

// Rivers cut in proportion to slope and to the square root of their flow (the
// stream-power law). With a flow of 1 m a year from the area above, a common
// rate for hard rock is 2e-6 of slope times the root of that area, a year.
constexpr double kCutPerYear = 2.0e-6;
// Uplift and rebound keep replacing most of what is cut away. This is how long
// rivers have cut deeper than that, all told.
constexpr double kNetYears = 0.45e6;
constexpr int kSteps = 5;
constexpr double kHollowFillM = 700.0;  // mud and gravel laid down in hollows

// Yearly evaporation where there is always water, by temperature: Turc (1954).
double thirst_mm(double temperature_c) {
    const double t = std::max(0.0, temperature_c);
    return 300.0 + 25.0 * t + 0.05 * t * t * t;
}
// Rain left to run off after evaporation, by the same author's formula.
double runoff_mm(double rain_mm, double temperature_c) {
    const double dry = rain_mm / thirst_mm(temperature_c);
    return dry <= 0.316 ? 0.0 : std::max(0.0, rain_mm * (1.0 - 1.0 / std::sqrt(0.9 + dry * dry)));
}

struct Drainage {
    std::vector<uint32_t> order;  // from the outlets up
    std::vector<uint32_t> down;   // kNoCell at outlets
    std::vector<double> filled;   // the ground with every hollow full to the brim
};

// Works inland from the outlets, always across the lowest rim (Barnes and others
// 2014). Every cell learns where its water leaves, hollows included.
Drainage drain(const Grid& grid, const std::vector<double>& height,
               const std::vector<uint8_t>& outlet) {
    const std::size_t n = grid.size();
    Drainage d;
    d.order.reserve(n);
    d.down.assign(n, kNoCell);
    d.filled = height;
    std::vector<uint8_t> seen(n, 0);
    using Entry = std::tuple<double, double, uint32_t>;
    std::vector<Entry> heap;
    const auto later = std::greater<>{};
    for (uint32_t i = 0; i < n; ++i) {
        if (outlet[i] != 0) {
            heap.emplace_back(height[i], height[i], i);
            seen[i] = 1;
        }
    }
    std::make_heap(heap.begin(), heap.end(), later);
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), later);
        const auto [level, own, a] = heap.back();
        heap.pop_back();
        d.order.push_back(a);
        for (uint32_t e = grid.first_neighbor[a]; e < grid.first_neighbor[a + 1]; ++e) {
            const uint32_t b = grid.neighbor[e];
            if (seen[b] != 0)
                continue;
            seen[b] = 1;
            d.down[b] = a;
            d.filled[b] = std::max(level, height[b]);
            heap.emplace_back(d.filled[b], height[b], b);
            std::push_heap(heap.begin(), heap.end(), later);
        }
    }
    // Out of a hollow water takes the only way; elsewhere, the steepest.
    for (uint32_t i = 0; i < n; ++i) {
        if (d.down[i] == kNoCell || d.filled[i] > height[i])
            continue;
        double steepest = 0.0;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const uint32_t b = grid.neighbor[e];
            const double fall = (d.filled[i] - d.filled[b]) / grid.distance_km(i, b);
            if (fall > steepest) {
                steepest = fall;
                d.down[i] = b;
            }
        }
    }
    // Steepest ways can lead to a cell found later, so sort again by the level.
    // Cells of equal level keep their order: the way out was found first.
    std::stable_sort(d.order.begin(), d.order.end(),
                     [&](uint32_t a, uint32_t b) { return d.filled[a] < d.filled[b]; });
    return d;
}

}  // namespace

void build_rivers(const WorldSpec&, const Grid& grid, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    std::vector<double> height(n), runoff(n);
    std::vector<uint8_t> ocean(n);
    for (std::size_t i = 0; i < n; ++i) {
        height[i] = static_cast<double>(layer.elevation_m[i]);
        ocean[i] = layer.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
        runoff[i] = ocean[i] != 0 ? 0.0
                                  : grid.area_km2[i] *
                                        runoff_mm(static_cast<double>(layer.precipitation_mm[i]),
                                                  static_cast<double>(layer.temperature_c[i]));
    }

    // Cutting. Solved downstream first with the new height below, which stays
    // stable for any step (Braun and Willett 2013).
    std::vector<double> flow(n);  // mm a year times km2
    for (int step = 0; step < kSteps; ++step) {
        const Drainage d = drain(grid, height, ocean);
        flow = runoff;
        for (std::size_t k = n; k-- > 0;) {
            const uint32_t i = d.order[k];
            if (d.down[i] != kNoCell)
                flow[d.down[i]] += flow[i];
        }
        for (const uint32_t i : d.order) {
            if (ocean[i] != 0)
                continue;
            // The sea is as low as a river can cut.
            const double below = std::max(0.0, height[d.down[i]]);
            if (d.filled[i] > height[i])
                height[i] = std::min(d.filled[i], height[i] + kHollowFillM / kSteps);
            if (height[i] <= below)
                continue;
            const double area_m2 = flow[i] / 1000.0 * 1.0e6;
            const double cut = kCutPerYear * std::sqrt(area_m2) * (kNetYears / kSteps) /
                               (grid.distance_km(i, d.down[i]) * 1000.0);
            height[i] = (height[i] + cut * below) / (1.0 + cut);
        }
    }

    // Hollows hold lakes. Where the lake would lose more to the air than flows
    // in, it never fills to the brim: it has no outlet and ends as a salt lake.
    std::vector<uint8_t> outlet = ocean;
    std::vector<double> water(n);
    std::vector<uint8_t> closed(n, 0);
    Drainage d = drain(grid, height, outlet);
    const auto accumulate = [&] {
        flow = runoff;
        for (std::size_t k = n; k-- > 0;) {
            const uint32_t i = d.order[k];
            if (d.down[i] != kNoCell && outlet[i] == 0)
                flow[d.down[i]] += flow[i];
        }
    };
    accumulate();
    std::vector<uint32_t> lake_of(n, kNoCell);
    std::vector<std::vector<uint32_t>> lakes;
    for (const uint32_t i : d.order) {
        if (outlet[i] != 0 || d.filled[i] <= height[i])
            continue;
        const uint32_t down = d.down[i];
        if (lake_of[down] == kNoCell || d.filled[down] < d.filled[i]) {
            lake_of[i] = static_cast<uint32_t>(lakes.size());
            lakes.emplace_back();
        } else {
            lake_of[i] = lake_of[down];
        }
        lakes[lake_of[i]].push_back(i);
    }
    water = height;
    bool any_closed = false;
    for (std::vector<uint32_t>& lake : lakes) {
        const double inflow = flow[lake.front()];
        const double brim = d.filled[lake.front()];
        std::sort(lake.begin(), lake.end(), [&](uint32_t a, uint32_t b) {
            return height[a] != height[b] ? height[a] < height[b] : a < b;
        });
        double lost = 0.0;
        std::size_t wet = 0;
        while (wet < lake.size()) {
            const uint32_t i = lake[wet];
            const double net = thirst_mm(static_cast<double>(layer.temperature_c[i])) -
                               static_cast<double>(layer.precipitation_mm[i]);
            lost += std::max(0.0, net) * grid.area_km2[i];
            if (lost > inflow)
                break;
            ++wet;
        }
        const bool full = wet == lake.size();
        const double level = full ? brim : height[lake[std::min(wet, lake.size() - 1)]];
        for (std::size_t k = 0; k < wet; ++k)
            water[lake[k]] = level;
        if (!full) {
            outlet[lake.front()] = 1;
            closed[lake.front()] = 1;
            any_closed = true;
        }
    }
    if (any_closed) {
        d = drain(grid, height, outlet);
        accumulate();
        // Small hollows around the salt lakes are silted up.
        for (std::size_t i = 0; i < n; ++i) {
            if (d.filled[i] > height[i] && water[i] <= height[i])
                water[i] = height[i] = d.filled[i];
        }
    }

    PlanetSummary& s = atlas.summary;
    s.max_elevation_m = -std::numeric_limits<double>::infinity();
    double land_height = 0.0, land_area = 0.0;
    layer.water_level_m.resize(n);
    layer.discharge_m3s.resize(n);
    layer.downstream.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        layer.elevation_m[i] = static_cast<float>(height[i]);
        s.max_elevation_m = std::max(s.max_elevation_m, height[i]);
        if (ocean[i] != 0) {
            layer.water_level_m[i] = 0.0f;
            layer.downstream[i] = kNowhere;
            layer.discharge_m3s[i] = 0.0f;
            continue;
        }
        land_height += height[i] * grid.area_km2[i];
        land_area += grid.area_km2[i];
        layer.water_level_m[i] = static_cast<float>(water[i]);
        layer.downstream[i] = outlet[i] != 0 ? kNowhere : d.down[i];
        const double m3s = closed[i] != 0 ? 0.0 : flow[i] * kM3sPerMmKm2;
        layer.discharge_m3s[i] = static_cast<float>(m3s);
        s.largest_river_m3s = std::max(s.largest_river_m3s, m3s);
        if (water[i] > height[i])
            s.lake_area_km2 += grid.area_km2[i];
    }
    s.mean_land_elevation_m = land_area > 0.0 ? land_height / land_area : 0.0;
}

}  // namespace worldgen
