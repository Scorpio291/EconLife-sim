// Rivers: where rain runs, the valleys it cuts and the lakes it leaves.

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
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

constexpr int kSaltLakeRounds = 5;  // in which salt lakes rise and fall with their rivers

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
            if (d.filled[b] >= d.filled[i])
                continue;
            // Down the ground itself: water runs into a hollow, and leaves it at its rim.
            const double fall = (height[i] - height[b]) / grid.distance_km(i, b);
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
    // Hollows hold lakes. Where a lake would lose more to the air than flows in, it
    // never fills to the brim: it has no outlet and ends as a salt lake. That can
    // starve the next lake downstream, so look again until nothing changes. By then the ways of
    // the water have changed, and a lake that closed early may get another river or have lost
    // its own. Those rise or fall to fit the water that does come, and one that now runs over
    // is no longer closed. Two lakes could pass a river to and fro for ever, so after a few
    // rounds only those that run over change, each once.
    struct Closed {
        std::vector<uint32_t> cells;  // of its whole hollow, in the order in which they flood
        std::vector<double> floods;   // at which level each does
        std::size_t under;            // how many are under water
    };
    std::map<uint32_t, Closed> salt;  // by its lowest cell
    // A hollow beside a river, which runs over its rim and not through it, is kept full by the
    // river, which pays for what the air takes. By the lowest cell, with the cell on the rim.
    std::map<uint32_t, uint32_t> beside;
    // How many cells a lake covers when the air takes all that comes.
    const auto covers = [&](const std::vector<uint32_t>& cells, double comes) {
        double lost = 0.0;
        for (std::size_t c = 0; c < cells.size(); ++c) {
            // Its own runoff no longer runs off once it is under water.
            const uint32_t i = cells[c];
            lost +=
                std::max(0.0, supply.dries[i]) * grid.area_km2[i] * kM3sPerMmKm2 + supply.runoff[i];
            if (lost > comes)
                return c;
        }
        return cells.size();
    };
    int rounds = 0;
    const auto measure_again = [&] {
        std::vector<uint32_t> in(n, kNoCell);
        std::map<uint32_t, double> inflow;
        for (const auto& [low, lake] : salt) {
            in[low] = low;
            inflow[low] += supply.runoff[low];
            for (std::size_t c = 1; c < lake.under; ++c) {
                in[lake.cells[c]] = low;
                inflow[low] += supply.runoff[lake.cells[c]];
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t to = w.d.down[i];
            if (to != kNoCell && w.outlet[i] == 0 && in[to] != kNoCell && in[i] != in[to])
                inflow[in[to]] += after_crossing(w.flow[i], grid.distance_km(i, to),
                                                 supply.dries[i] + supply.leaks[i]);
        }
        const bool settling = ++rounds <= kSaltLakeRounds;
        bool changed = false;
        if (settling)
            changed = std::erase_if(beside, [&](const auto& b) {
                          return b.second != kNoCell && w.flow[b.second] <= 0.0;
                      }) > 0;
        for (const auto& [low, comes] : inflow) {
            const auto known = salt.find(low);
            if (known == salt.end())
                continue;  // drowned by a lake below
            Closed& lake = known->second;
            const std::size_t reach = covers(lake.cells, comes);
            if (reach == lake.under || (!settling && reach < lake.cells.size()))
                continue;
            changed = true;
            for (std::size_t c = 0; c < lake.under; ++c)
                top[lake.cells[c]] = height[lake.cells[c]];
            lake.under = reach;
            for (std::size_t c = 0; c < reach; ++c) {
                const uint32_t i = lake.cells[c];
                if (reach < lake.cells.size())
                    top[i] = lake.floods[reach];
                if (i != low && salt.erase(i) != 0)
                    w.outlet[i] = w.closed[i] = 0;
            }
            if (reach == lake.cells.size()) {
                w.outlet[low] = w.closed[low] = 0;
                salt.erase(known);
                beside.emplace(low, kNoCell);
            }
        }
        return changed;
    };
    for (bool again = true; again;) {
        again = false;
        w.d = drain(grid, top, w.outlet);
        w.level = top;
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
        // Fills lake k, and returns what runs out of it.
        const auto fill = [&](uint32_t k, double comes) {
            std::vector<uint32_t>& lake = lakes[k];
            const double brim = w.d.filled[lake.front()];
            const uint32_t rim = w.d.down[lake.front()];
            fill_order(grid, top, lake_of, k, lake, spill);
            const uint32_t low = lake.front();
            std::size_t reach = covers(lake, comes);
            if (const auto by = beside.find(low); by != beside.end()) {
                by->second = rim;
                reach = lake.size();
            }
            const bool full = reach == lake.size();
            const double level = full ? brim : spill[lake[reach]];
            for (std::size_t c = 0; c < reach; ++c) {
                w.level[lake[c]] = level;
                if (!full)
                    top[lake[c]] = level;
            }
            if (full) {
                for (const uint32_t i : lake)
                    comes -= std::max(0.0, supply.dries[i]) * grid.area_km2[i] * kM3sPerMmKm2 +
                             supply.runoff[i];
                return comes;
            }
            w.outlet[low] = w.closed[low] = 1;
            again = true;
            std::vector<double> floods(lake.size());
            for (std::size_t c = 0; c < lake.size(); ++c)
                floods[c] = spill[lake[c]];
            salt[low] = {lake, std::move(floods), reach};
            return 0.0;
        };
        // Down every river, lake by lake, as a lake passes on only what it does not lose itself.
        w.flow.assign(n, 0.0);
        std::vector<double> inflow(lakes.size(), 0.0);  // at the shores, and its own runoff
        std::vector<std::size_t> left(lakes.size());
        for (std::size_t k = 0; k < lakes.size(); ++k)
            left[k] = lakes[k].size();
        for (std::size_t o = n; o-- > 0;) {
            const uint32_t i = w.d.order[o];
            if (ocean[i] != 0)
                continue;
            w.flow[i] += supply.runoff[i];
            const uint32_t k = lake_of[i], to = w.d.down[i];
            if (k != kNoCell) {
                inflow[k] += supply.runoff[i];
                if (--left[k] == 0)  // the last of its cells is its way out
                    w.flow[i] = fill(k, inflow[k]);
            }
            if (to == kNoCell || w.outlet[i] != 0)
                continue;
            const double arrives = w.flow[i] < 0.0
                                       ? w.flow[i]  // drawn from the river on the rim
                                       : after_crossing(w.flow[i], grid.distance_km(i, to),
                                                        supply.dries[i] + supply.leaks[i]);
            w.flow[to] += arrives;
            if (lake_of[to] != kNoCell && lake_of[to] != k)
                inflow[lake_of[to]] += arrives;
        }
        if (!again)
            again = measure_again();
    }
    for (double& flow : w.flow)
        flow = std::max(0.0, flow);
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
