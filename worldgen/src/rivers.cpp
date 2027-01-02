// Rivers: where rain runs, the valleys it cuts and the lakes it leaves.

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <tuple>

#include "random.h"
#include "stages.h"
#include "store.h"

namespace worldgen {

namespace {

constexpr double kSecondsPerYear = 3.156e7;
constexpr double kM3sPerMmKm2 = 1000.0 / kSecondsPerYear;  // 1 mm a year on 1 km2

// Uplift and rebound keep replacing most of what is cut away. This is how long
// rivers have cut deeper than that, all told.
constexpr double kNetYears = 0.45e6;
constexpr int kSteps = 5;
// How fast rock wears differs by far more than three times either way between kinds (Stock
// and Montgomery 1999); this is for the mix that one river crosses in a cell.
constexpr double kUnevenRock = 1.1;
constexpr double kRollingM = 70.0;        // even plains roll by some tens of metres
constexpr double kHollowFillM = 700.0;    // mud and gravel laid down in hollows
constexpr double kMuddyRunoffMm = 150.0;  // a year: country wetter than this fills them so

// A river is about this many metres wide for each square root of its flow in m3/s
// (Leopold and Maddock 1953 and later surveys).
constexpr double kWidthM = 5.0;
// In dry country the water table lies below the river, whose bed lets through
// about this much: a bed of silt, not of clean sand.
constexpr double kBedLeaksMmDay = 100.0;

// Half of what runs off goes through the ground first and takes three months
// (Beck and others 2013 find 0.3 to 0.8 of rivers' flow to come that way).
constexpr double kThroughGround = 0.5;
constexpr double kGroundDays = 3.0 * kDaysPerMonth;
constexpr double kRiverKmPerDay = 0.8 * 86.4;  // 0.8 m/s
constexpr double kLakeSwingM = 1.0;  // a lake this much above its rim empties at the flow it had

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

// The year's water at every cell.
struct Supply {
    std::vector<double> runoff;  // m3/s that the cell adds
    std::vector<double> dries;   // mm a year lost from open water beyond the rain on it
    std::vector<double> leaks;   // mm a year through a river's bed
};

Supply supply_of(const Grid& grid, const Climate& climate, const std::vector<uint8_t>& ocean) {
    const std::size_t n = grid.size();
    Supply s{std::vector<double>(n, 0.0), std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
    for (std::size_t i = 0; i < n; ++i) {
        if (ocean[i] != 0)
            continue;
        double runoff = 0.0, rain = 0.0, thirst = 0.0;
        for (std::size_t m = 0; m < climate.rain.size(); ++m) {
            runoff += static_cast<double>(climate.runoff[m][i]) * kDaysPerMonth;
            rain += static_cast<double>(climate.rain[m][i]) * kDaysPerMonth;
            thirst += static_cast<double>(climate.thirst[m][i]) * kDaysPerMonth;
        }
        s.runoff[i] = runoff * grid.area_km2[i] * kM3sPerMmKm2;
        s.dries[i] = thirst - rain;
        // None where rain is at least half of what could evaporate, all where none falls.
        s.leaks[i] =
            kBedLeaksMmDay * 365.25 * std::clamp(1.0 - 2.0 * rain / (thirst + 1.0), 0.0, 1.0);
    }
    return s;
}

// What is left of a river after it has crossed from one cell to the next.
double after_crossing(double flow_m3s, double km, double lost_mm) {
    const double km2 = kWidthM / 1000.0 * std::sqrt(flow_m3s) * km;
    return std::max(0.0, flow_m3s - std::max(0.0, lost_mm) * km2 * kM3sPerMmKm2);
}

// Where water runs over the ground as it lies, and the lakes it fills.
struct Waters {
    Drainage d;
    std::vector<uint8_t> outlet;   // the sea and the lowest points of closed basins
    std::vector<uint8_t> closed;   // the latter
    std::vector<double> level;     // of standing water, or the ground
    std::vector<double> flow;      // m3/s out of each cell
    std::vector<double> upstream;  // m3/s of runoff had nothing been lost, for each km2 above
};

// Sorts the cells of lake k in the order in which water rising from its lowest cell
// reaches them, and finds the level at which it does.
void fill_order(const Grid& grid, const std::vector<double>& top,
                const std::vector<uint32_t>& lake_of, uint32_t k, std::vector<uint32_t>& lake,
                std::vector<double>& spill) {
    const uint32_t lowest = *std::min_element(
        lake.begin(), lake.end(), [&](uint32_t a, uint32_t b) { return top[a] < top[b]; });
    std::vector<std::pair<double, uint32_t>> heap{{top[lowest], lowest}};
    for (const uint32_t i : lake)
        spill[i] = std::numeric_limits<double>::infinity();
    spill[lowest] = top[lowest];
    lake.clear();
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), std::greater<>{});
        const uint32_t a = heap.back().second;
        heap.pop_back();
        lake.push_back(a);
        for (uint32_t e = grid.first_neighbor[a]; e < grid.first_neighbor[a + 1]; ++e) {
            const uint32_t b = grid.neighbor[e];
            if (lake_of[b] != k || spill[b] < std::numeric_limits<double>::infinity())
                continue;
            spill[b] = std::max(spill[a], top[b]);
            heap.emplace_back(spill[b], b);
            std::push_heap(heap.begin(), heap.end(), std::greater<>{});
        }
    }
}

Waters settle(const Grid& grid, const std::vector<double>& height,
              const std::vector<uint8_t>& ocean, const Supply& supply) {
    const std::size_t n = grid.size();
    Waters w;
    w.outlet = ocean;
    w.closed.assign(n, 0);
    std::vector<double> top = height;  // of the ground, or of a lake without an outlet
    std::vector<double> spill(n, 0.0);
    std::vector<uint8_t> wet(n, 0);
    const auto gather = [&] {
        w.flow.assign(n, 0.0);
        for (std::size_t k = n; k-- > 0;) {
            const uint32_t i = w.d.order[k];
            if (ocean[i] != 0)
                continue;
            w.flow[i] = std::max(
                0.0, w.flow[i] + (wet[i] != 0 ? -supply.dries[i] * grid.area_km2[i] * kM3sPerMmKm2
                                              : supply.runoff[i]));
            const uint32_t to = w.d.down[i];
            if (to != kNoCell && w.outlet[i] == 0)
                w.flow[to] += after_crossing(w.flow[i], grid.distance_km(i, to),
                                             supply.dries[i] + supply.leaks[i]);
        }
    };
    // Hollows hold lakes. Where a lake would lose more to the air than flows in, it
    // never fills to the brim: it has no outlet and ends as a salt lake. That can
    // starve the next lake downstream, so look again until nothing changes. Every look
    // but the last closes at least one lake for good.
    for (bool again = true; again;) {
        again = false;
        w.d = drain(grid, top, w.outlet);
        w.level = top;
        std::fill(wet.begin(), wet.end(), uint8_t{0});
        gather();
        std::vector<uint32_t> lake_of(n, kNoCell);
        std::vector<std::vector<uint32_t>> lakes;
        for (const uint32_t i : w.d.order) {
            if (w.outlet[i] != 0 || w.d.filled[i] <= top[i])
                continue;
            const uint32_t down = w.d.down[i];
            if (lake_of[down] == kNoCell || w.d.filled[down] < w.d.filled[i]) {
                lake_of[i] = static_cast<uint32_t>(lakes.size());
                lakes.emplace_back();
            } else {
                lake_of[i] = lake_of[down];
            }
            lakes[lake_of[i]].push_back(i);
        }
        for (uint32_t k = 0; k < lakes.size(); ++k) {
            std::vector<uint32_t>& lake = lakes[k];
            const double inflow = w.flow[lake.front()];
            const double brim = w.d.filled[lake.front()];
            fill_order(grid, top, lake_of, k, lake, spill);
            double lost = 0.0;
            std::size_t reach = 0;
            while (reach < lake.size()) {
                const uint32_t i = lake[reach];
                // Its own runoff no longer runs off once it is under water.
                lost += std::max(0.0, supply.dries[i]) * grid.area_km2[i] * kM3sPerMmKm2 +
                        supply.runoff[i];
                if (lost > inflow)
                    break;
                ++reach;
            }
            const bool full = reach == lake.size();
            const double level = full ? brim : spill[lake[reach]];
            for (std::size_t c = 0; c < lake.size(); ++c) {
                const uint32_t i = lake[c];
                if (c < reach)
                    w.level[i] = level;
                wet[i] = c < reach ? 1 : 0;
                if (!full && c < reach)
                    top[i] = level;
            }
            if (!full) {
                w.outlet[lake.front()] = 1;
                w.closed[lake.front()] = 1;
                again = true;
            }
        }
    }
    std::vector<double> area(n, 0.0);
    w.upstream.assign(n, 0.0);
    for (std::size_t k = n; k-- > 0;) {
        const uint32_t i = w.d.order[k];
        if (ocean[i] != 0)
            continue;
        area[i] += grid.area_km2[i];
        w.upstream[i] += supply.runoff[i];
        const uint32_t to = w.d.down[i];
        if (to != kNoCell && w.outlet[i] == 0) {
            area[to] += area[i];
            w.upstream[to] += w.upstream[i];
        }
    }
    for (std::size_t i = 0; i < n; ++i)
        w.upstream[i] = area[i] > 0.0 ? w.upstream[i] / area[i] : 0.0;
    return w;
}

std::vector<uint8_t> ocean_of(const PhysicalLayer& layer) {
    std::vector<uint8_t> ocean(layer.surface.size());
    for (std::size_t i = 0; i < ocean.size(); ++i)
        ocean[i] = layer.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
    return ocean;
}

}  // namespace

void cut_valleys(const Grid& grid, const Climate& climate, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    std::vector<double> height(layer.elevation_m.begin(), layer.elevation_m.end());
    const std::vector<uint8_t> ocean = ocean_of(layer);
    const Supply supply = supply_of(grid, climate, ocean);

    // Rock is uneven from place to place. Where it is weak rivers cut deeper and draw in
    // their neighbours, which would otherwise run side by side down an even slope.
    std::vector<double> weak(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double u = random_unit(atlas.spec.seed, Stage::weak_rock, grid.cell[i]);
        weak[i] = std::exp(kUnevenRock * (2.0 * u - 1.0));
        if (ocean[i] == 0)
            height[i] +=
                kRollingM * (random_unit(atlas.spec.seed, Stage::weak_rock, grid.cell[i], 1) - 0.5);
    }

    // Solved downstream first with the new height below, which stays stable for any
    // step (Braun and Willett 2013).
    for (int step = 0; step < kSteps; ++step) {
        const Waters w = settle(grid, height, ocean, supply);
        const Drainage brims = drain(grid, height, ocean);
        for (const uint32_t i : w.d.order) {
            if (ocean[i] != 0)
                continue;
            if (brims.filled[i] > height[i]) {
                // Rivers carry mud in proportion to their water; deserts stay hollow.
                const double wetness = std::min(1.0, w.upstream[i] / kM3sPerMmKm2 / kMuddyRunoffMm);
                height[i] = std::min(brims.filled[i], height[i] + kHollowFillM / kSteps * wetness);
            }
            if (w.outlet[i] != 0)
                continue;
            // The sea is as low as a river can cut.
            const double below = std::max(0.0, height[w.d.down[i]]);
            if (height[i] <= below)
                continue;
            const double area_m2 = w.flow[i] * kSecondsPerYear;  // at 1 m a year
            const double cut = kCutPerYear * weak[i] * std::sqrt(area_m2) * (kNetYears / kSteps) /
                               (grid.distance_km(i, w.d.down[i]) * 1000.0);
            height[i] = (height[i] + cut * below) / (1.0 + cut);
        }
    }
    for (std::size_t i = 0; i < n; ++i)
        layer.elevation_m[i] = static_cast<float>(height[i]);
}

void build_rivers(const Grid& grid, const Climate& climate, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    std::vector<double> height(layer.elevation_m.begin(), layer.elevation_m.end());
    const std::vector<uint8_t> ocean = ocean_of(layer);
    const Supply supply = supply_of(grid, climate, ocean);
    Waters w = settle(grid, height, ocean, supply);

    // The year, month by month, from the heights down.
    std::vector<double> lake_km2(n, 0.0);
    for (std::size_t k = n; k-- > 0;) {
        const uint32_t i = w.d.order[k];
        if (ocean[i] != 0 || w.level[i] <= height[i])
            continue;
        lake_km2[i] += grid.area_km2[i];
        const uint32_t to = w.d.down[i];
        if (to != kNoCell && w.outlet[i] == 0 && ocean[to] == 0 && w.level[to] == w.level[i])
            lake_km2[to] += lake_km2[i];
    }
    std::vector<Year> flow(n, Year{});
    for (std::size_t k = n; k-- > 0;) {
        const uint32_t i = w.d.order[k];
        if (ocean[i] != 0)
            continue;
        const double to_m3s = grid.area_km2[i] * kM3sPerMmKm2 * 365.25;
        const bool lake = w.level[i] > height[i];
        Year slow{};
        for (std::size_t m = 0; m < slow.size(); ++m) {
            const double runoff = static_cast<double>(climate.runoff[m][i]) * to_m3s;
            slow[m] = lake ? 0.0 : kThroughGround * runoff;
            flow[i][m] += lake ? (static_cast<double>(climate.rain[m][i]) -
                                  static_cast<double>(climate.thirst[m][i])) *
                                     to_m3s
                               : (1.0 - kThroughGround) * runoff;
        }
        pass_store(slow, kGroundDays / climate.month_days);
        double mean = 0.0;
        for (std::size_t m = 0; m < slow.size(); ++m) {
            flow[i][m] += slow[m];
            mean += flow[i][m] / kMonths;
        }
        const uint32_t to = w.d.down[i];
        const bool ends = to == kNoCell || w.outlet[i] != 0;
        const bool rim = lake && !ends && w.level[to] < w.level[i];
        // In the middle of a lake a month may take more than it gives. Where the lake
        // spills, its level makes up for that.
        if (lake && (rim || ends))
            pass_store(flow[i], rim && mean > 0.0 ? lake_km2[i] * 1.0e6 * kLakeSwingM /
                                                        (mean * 86400.0 * climate.month_days)
                                                  : 0.0);
        if (ends)
            continue;
        const double km = grid.distance_km(i, to);
        Year on = flow[i];
        if (!lake || rim) {
            for (std::size_t m = 0; m < on.size(); ++m) {
                const double dries = (static_cast<double>(climate.thirst[m][i]) -
                                      static_cast<double>(climate.rain[m][i])) *
                                     365.25;
                on[m] = after_crossing(on[m], km, dries + supply.leaks[i]);
            }
        }
        const double late = std::min(1.0, km / (kRiverKmPerDay * climate.month_days));
        for (std::size_t m = 0; m < on.size(); ++m)
            flow[to][m] += (1.0 - late) * on[m] + late * on[(m + kMonths - 1) % kMonths];
    }

    PlanetSummary& s = atlas.summary;
    s.lake_area_km2 = s.largest_river_m3s = 0.0;
    s.max_elevation_m = -std::numeric_limits<double>::infinity();
    double land_height = 0.0, land_area = 0.0, inland = 0.0;
    layer.water_level_m.resize(n);
    layer.discharge_m3s.resize(n);
    layer.low_flow_m3s.resize(n);
    layer.high_flow_m3s.resize(n);
    layer.downstream.resize(n);
    std::vector<uint8_t> to_sea(n, 0);
    for (const uint32_t i : w.d.order)
        to_sea[i] = ocean[i] != 0 || (w.outlet[i] == 0 && to_sea[w.d.down[i]] != 0) ? 1 : 0;
    for (uint32_t i = 0; i < n; ++i) {
        layer.elevation_m[i] = static_cast<float>(height[i]);
        s.max_elevation_m = std::max(s.max_elevation_m, height[i]);
        Year year = flow[i];
        if (ocean[i] != 0 || w.closed[i] != 0)
            year = {};
        double mean = 0.0;
        for (double& q : year) {
            mean += q / kMonths;
            q = std::max(0.0, q);
        }
        mean = std::max(0.0, mean);
        const auto [low, high] = std::minmax_element(year.begin(), year.end());
        layer.discharge_m3s[i] = static_cast<float>(mean);
        layer.low_flow_m3s[i] = static_cast<float>(*low);
        layer.high_flow_m3s[i] = static_cast<float>(*high);
        if (ocean[i] != 0) {
            layer.water_level_m[i] = 0.0f;
            layer.downstream[i] = kNowhere;
            continue;
        }
        land_height += height[i] * grid.area_km2[i];
        land_area += grid.area_km2[i];
        inland += to_sea[i] != 0 ? 0.0 : grid.area_km2[i];
        layer.water_level_m[i] = static_cast<float>(w.level[i]);
        layer.downstream[i] = w.outlet[i] != 0 ? kNowhere : w.d.down[i];
        s.largest_river_m3s = std::max(s.largest_river_m3s, mean);
        if (w.level[i] > height[i])
            s.lake_area_km2 += grid.area_km2[i];
    }
    s.mean_land_elevation_m = land_area > 0.0 ? land_height / land_area : 0.0;
    s.inland_drainage_fraction = land_area > 0.0 ? inland / land_area : 0.0;
}

}  // namespace worldgen
