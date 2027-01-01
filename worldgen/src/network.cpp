// Which towns are joined, and which of those links get a main road, a motorway or
// a railway.

#include "worldgen/network.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <tuple>
#include <utility>

#include "grid.h"

namespace worldgen {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kSteepPerUnit = 30.0;  // a 1 in 30 slope doubles the effort
// Going along a road that is there already is easier than off it, so new links join
// old ones instead of running beside them.
constexpr double kOnRoad = 0.6;
// Nobody builds a new link to save less than this part of the way.
constexpr double kDetour = 1.3;
constexpr double kFewest = 20.0;      // people in a town worth a road
constexpr double kEmptiest = 20.0;    // towns on the widest level
constexpr double kColdest = -9.0;     // ground under ice
constexpr double kHaulsAtMost = 2.0;  // land hauls; farther apart, people go by sea

// A walk over the cells from one or more starts.
struct Walk {
    std::vector<double> cost;
    std::vector<uint32_t> from, start;
};

struct Link {
    std::vector<uint32_t> edges;  // in the numbering of Builder::leg
    double score = 0.0;
};

class Builder {
   public:
    Builder(const WorldAtlas& atlas, const Habitation& people)
        : grid_(build_grid(atlas.spec.base_resolution, atlas.spec.planet.radius_km)),
          people_(&people) {
        const PhysicalLayer& p = atlas.physical;
        const auto n = static_cast<uint32_t>(grid_.size());
        const auto passable = [&](uint32_t i) {
            return p.surface[i] != static_cast<uint8_t>(Surface::ocean) &&
                   p.water_level_m[i] <= p.elevation_m[i] &&
                   static_cast<double>(p.temperature_c[i]) > kColdest;
        };
        leg_.assign(grid_.neighbor.size(), 0);
        effort_.assign(1, kInfinity);
        ends_.assign(1, {0, 0});
        for (uint32_t i = 0; i < n; ++i) {
            for (uint32_t e = grid_.first_neighbor[i]; e < grid_.first_neighbor[i + 1]; ++e) {
                const uint32_t to = grid_.neighbor[e];
                if (to < i || !passable(i) || !passable(to))
                    continue;
                const double km = grid_.distance_km(i, to);
                const double rise = std::abs(static_cast<double>(p.elevation_m[i]) -
                                             static_cast<double>(p.elevation_m[to]));
                const auto leg = static_cast<uint32_t>(effort_.size());
                leg_[e] = leg;
                for (uint32_t back = grid_.first_neighbor[to]; back < grid_.first_neighbor[to + 1];
                     ++back) {
                    if (grid_.neighbor[back] == i)
                        leg_[back] = leg;
                }
                const double odd = people.magic ? 0.5 * (people.magic->over(i).travel_effort +
                                                         people.magic->over(to).travel_effort)
                                                : 1.0;
                effort_.push_back(odd * km * (1.0 + kSteepPerUnit * rise / (1000.0 * km)));
                ends_.emplace_back(i, to);
            }
        }
        built_.assign(effort_.size(), 0);
        travel_.assign(effort_.size(), 0.0);
        reset(walk_);
        reset(local_);
    }

    Network build() {
        std::vector<uint32_t> towns;
        for (uint32_t i = 0; i < people_->city_people.size(); ++i) {
            if (size(i) >= kFewest)
                towns.push_back(i);
        }
        std::sort(towns.begin(), towns.end(), [&](uint32_t a, uint32_t b) {
            return size(a) != size(b) ? size(a) > size(b) : a < b;
        });
        // The largest towns are joined first. Each level has four times as many, which
        // is half as far apart, as the markets are.
        std::vector<std::size_t> levels = {towns.size()};
        while (static_cast<double>(levels.back()) / 4.0 >= kEmptiest)
            levels.push_back(levels.back() / 4);
        for (std::size_t k = levels.size(); k-- > 0;)
            join({towns.begin(), towns.begin() + static_cast<std::ptrdiff_t>(levels[k])});
        return finish();
    }

   private:
    double size(uint32_t i) const { return static_cast<double>(people_->city_people[i]); }
    double cost(uint32_t leg) const { return effort_[leg] * (built_[leg] != 0 ? kOnRoad : 1.0); }
    void reset(Walk& walk) const {
        walk.cost.assign(grid_.size(), kInfinity);
        walk.from.assign(grid_.size(), kNoCell);
        walk.start.assign(grid_.size(), kNoCell);
    }

    // Spreads from `starts` up to `limit`, over roads alone if asked, until `goal`.
    // Returns the cells it touched.
    std::vector<uint32_t> spread(Walk& walk, const std::vector<uint32_t>& starts, double limit,
                                 bool roads_only, uint32_t goal) {
        using Entry = std::pair<double, uint32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        std::vector<uint32_t> touched;
        for (const uint32_t s : starts) {
            walk.cost[s] = 0.0;
            walk.start[s] = s;
            touched.push_back(s);
            queue.emplace(0.0, s);
        }
        while (!queue.empty()) {
            const auto [done, at] = queue.top();
            queue.pop();
            if (done > walk.cost[at])
                continue;
            if (at == goal)
                break;
            for (uint32_t e = grid_.first_neighbor[at]; e < grid_.first_neighbor[at + 1]; ++e) {
                if (leg_[e] == 0 || (roads_only && built_[leg_[e]] == 0))
                    continue;
                const uint32_t to = grid_.neighbor[e];
                const double there = done + cost(leg_[e]);
                if (there >= walk.cost[to] || there > limit)
                    continue;
                if (walk.cost[to] == kInfinity)
                    touched.push_back(to);
                walk.cost[to] = there;
                walk.from[to] = at;
                walk.start[to] = walk.start[at];
                queue.emplace(there, to);
            }
        }
        return touched;
    }

    uint32_t leg_between(uint32_t a, uint32_t b) const {
        for (uint32_t e = grid_.first_neighbor[a]; e < grid_.first_neighbor[a + 1]; ++e) {
            if (grid_.neighbor[e] == b)
                return leg_[e];
        }
        return 0;
    }
    void trace(const Walk& walk, uint32_t at, std::vector<uint32_t>& out) const {
        for (; walk.from[at] != kNoCell; at = walk.from[at])
            out.push_back(leg_between(at, walk.from[at]));
    }

    // Joins every town to those around it, the most travelled links first.
    void join(const std::vector<uint32_t>& towns) {
        const double limit = kHaulsAtMost * people_->period.land_haul_km;
        reset(walk_);
        spread(walk_, towns, 0.5 * limit, false, kNoCell);
        struct Pair {
            double cost = kInfinity;
            uint32_t leg = 0;
        };
        std::map<std::pair<uint32_t, uint32_t>, Pair> pairs;
        for (uint32_t leg = 1; leg < effort_.size(); ++leg) {
            const auto [a, b] = ends_[leg];
            uint32_t i = walk_.start[a], j = walk_.start[b];
            if (i == j || i == kNoCell || j == kNoCell)
                continue;
            if (i > j)
                std::swap(i, j);
            Pair& best = pairs[{i, j}];
            const double whole = walk_.cost[a] + cost(leg) + walk_.cost[b];
            if (whole < best.cost)
                best = {whole, leg};
        }
        struct Wish {
            double travel, cost;
            uint32_t from, to, leg;
        };
        std::vector<Wish> wishes;
        for (const auto& [ends, pair] : pairs) {
            // Trips between two towns grow with both and fall with the square of the
            // effort, as counted for most kinds of travel.
            const double apart = pair.cost;
            wishes.push_back({size(ends.first) * size(ends.second) / (apart * apart), pair.cost,
                              ends.first, ends.second, pair.leg});
        }
        std::stable_sort(wishes.begin(), wishes.end(),
                         [](const Wish& a, const Wish& b) { return a.travel > b.travel; });
        for (const Wish& w : wishes) {
            const std::vector<uint32_t> touched =
                spread(local_, {w.from}, kDetour * w.cost, true, w.to);
            Link link;
            if (local_.cost[w.to] < kInfinity) {
                trace(local_, w.to, link.edges);
            } else {
                trace(walk_, ends_[w.leg].first, link.edges);
                trace(walk_, ends_[w.leg].second, link.edges);
                link.edges.push_back(w.leg);
            }
            for (const uint32_t i : touched) {
                local_.cost[i] = kInfinity;
                local_.from[i] = local_.start[i] = kNoCell;
            }
            for (const uint32_t e : link.edges) {
                built_[e] = 1;
                travel_[e] += w.travel;
            }
            links_.push_back(std::move(link));
        }
    }

    Network finish() {
        // The busiest links are improved first, whole from town to town, until the
        // period has built as much as it can.
        for (Link& link : links_) {
            for (const uint32_t e : link.edges)
                link.score += travel_[e] / static_cast<double>(link.edges.size());
        }
        std::stable_sort(links_.begin(), links_.end(),
                         [](const Link& a, const Link& b) { return a.score > b.score; });
        const auto improve = [&](double km_per_million) {
            std::vector<uint8_t> chosen(built_.size(), 0);
            const double most = km_per_million * people_->population / 1.0e6;
            double km = 0.0;
            for (const Link& link : links_) {
                double more = 0.0;
                for (const uint32_t e : link.edges)
                    more += chosen[e] == 0 ? length(e) : 0.0;
                if (km + more > most)
                    break;
                km += more;
                for (const uint32_t e : link.edges)
                    chosen[e] = 1;
            }
            return std::make_pair(chosen, km);
        };
        Network out;
        const auto [main_road, main_km] = improve(people_->period.main_road_km);
        const auto [motorway, motorway_km] = improve(people_->period.motorway_km);
        const auto [railway, railway_km] = improve(people_->period.railway_km);
        out.main_road_km = main_km;
        out.motorway_km = motorway_km;
        out.railway_km = railway_km;
        for (uint32_t e = 1; e < built_.size(); ++e) {
            if (built_[e] == 0)
                continue;
            Leg leg;
            std::tie(leg.a, leg.b) = ends_[e];
            leg.road = motorway[e] != 0    ? Road::motorway
                       : main_road[e] != 0 ? Road::main_road
                                           : Road::lane;
            leg.railway = railway[e] != 0;
            leg.travel = travel_[e];
            out.legs.push_back(leg);
        }
        std::sort(out.legs.begin(), out.legs.end(),
                  [](const Leg& a, const Leg& b) { return a.a != b.a ? a.a < b.a : a.b < b.b; });
        return out;
    }
    double length(uint32_t leg) const {
        return grid_.distance_km(ends_[leg].first, ends_[leg].second);
    }

    Grid grid_;
    const Habitation* people_;
    std::vector<uint32_t> leg_;  // for every entry of Grid::neighbor; 0 where none can pass
    std::vector<double> effort_;
    std::vector<std::pair<uint32_t, uint32_t>> ends_;
    std::vector<uint8_t> built_;
    std::vector<double> travel_;
    std::vector<Link> links_;
    Walk walk_, local_;
};

}  // namespace

Network connect(const WorldAtlas& atlas, const Habitation& people) {
    return Builder(atlas, people).build();
}

}  // namespace worldgen
