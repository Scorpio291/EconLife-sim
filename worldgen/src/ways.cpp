// Lays roads and railways over the real ground: round hills, through passes and
// across rivers at a good place.

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

#include "curve.h"
#include "random.h"
#include "vec3.h"
#include "worldgen/network.h"

namespace worldgen {

namespace {

// A slope of this much doubles the cost of a stretch, and twice it makes it five
// times as dear. Trains can climb far less than carts and cars.
constexpr double kRoadSlope = 0.05;
constexpr double kRailSlope = 0.012;
constexpr double kRoadTurnKm = 0.5;  // more road that people accept to avoid a sharp turn
constexpr double kRailTurnKm = 12.0;
constexpr double kBridgeKm = 1.0;      // a small bridge costs as much as this much road
constexpr double kBridgePerKm = 40.0;  // and a wide river this many times its width more
constexpr double kOpenWater = 25.0;    // times as dear as level ground
// Bogs, thickets, other people's land: patches that old roads go round, of this size
// and half of it. Surveyors cut straight through most of them.
constexpr double kPatchKm = 7.0;
constexpr double kPatches = 1.6;
constexpr double kLeastPatches = 0.15;  // part left where everything is surveyed
constexpr double kLaneStepKm = 0.3;
constexpr int kFinePerRough = 4;

Vec3 vec(const Ways::Point& p) {
    return {p[0], p[1], p[2]};
}
Ways::Point point(const Vec3& v) {
    return {v.x, v.y, v.z};
}

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr int kMostMove = 2;
constexpr int kMoves = 2 * kMostMove + 1;

struct Corridor {
    double reach_km = 0.0;  // to each side
    int offsets = 1;        // to each side of the middle
    double slope = kRoadSlope;
    double turn_km = kRoadTurnKm;  // extra for turning by one radian at once
    const Magic* magic = nullptr;
    double wander = 0.0;  // how much dearer bad going makes a stretch
};

// The cheapest way along `middle`, which may move aside by up to `reach_km`. Solved
// exactly over a mesh of points, so the same ends always give the same way.
std::vector<Vec3> cheapest(const Terrain& terrain, const std::vector<Vec3>& middle,
                           const Corridor& c) {
    const double radius = terrain.atlas().spec.planet.radius_km;
    const int wide = 2 * c.offsets + 1;
    const std::size_t stations = middle.size();
    struct Node {
        Vec3 at;
        double height_m = 0.0;
        double going = 1.0;
        double water = 0.0;  // extra cost of standing here, km
        bool open = false;
        // The cheapest way here for each sideways move that it ends with.
        std::array<double, kMoves> cost;
        std::array<int, kMoves> before{};  // the move before that one
        std::array<int, kMoves> from{};    // and the offset it came from
    };
    std::vector<Node> nodes(stations * static_cast<std::size_t>(wide));
    const auto node = [&](std::size_t s, int o) -> Node& {
        return nodes[s * static_cast<std::size_t>(wide) + static_cast<std::size_t>(o + c.offsets)];
    };
    const double step_km =
        radius * length(middle.back() - middle.front()) / static_cast<double>(stations - 1);
    uint32_t near = terrain.nearest_cell(middle[0].x, middle[0].y, middle[0].z);
    for (std::size_t s = 0; s < stations; ++s) {
        const Vec3 along =
            middle[std::min(s + 1, stations - 1)] - middle[s > 0 ? s - 1 : std::size_t{0}];
        const Vec3 side = normalized(cross(middle[s], along));
        const bool end = s == 0 || s + 1 == stations;
        for (int o = -c.offsets; o <= c.offsets; ++o) {
            if (end && o != 0)
                continue;
            Node& n = node(s, o);
            n.at = normalized(middle[s] + side * (c.reach_km * o / c.offsets / radius));
            const GroundPoint g = terrain.at_direction(n.at.x, n.at.y, n.at.z, 0.5 * step_km, near);
            near = g.cell;
            const double rough = fractal_noise(terrain.atlas().spec.seed, Stage::ways,
                                               n.at * (radius / kPatchKm), 3, 0.7);
            n.going = 1.0 + c.wander * std::clamp(0.5 + 1.2 * rough, 0.0, 1.0);
            if (c.magic != nullptr)
                n.going *= c.magic->at(n.at.x, n.at.y, n.at.z, g.cell).travel_effort;
            n.height_m = g.water == Water::none ? g.elevation_m : g.water_level_m;
            n.open = g.water == Water::sea || g.water == Water::lake;
            if (g.water == Water::river)
                n.water = kBridgeKm + kBridgePerKm * g.river_width_km;
        }
    }
    // Turning costs by the square of the angle, so curves are wide and few.
    const double aside = c.reach_km / c.offsets / step_km;
    const double turn_km = c.turn_km * aside * aside;
    for (Node& n : nodes)
        n.cost.fill(kInfinity);
    node(0, 0).cost.fill(0.0);
    for (std::size_t s = 1; s < stations; ++s) {
        // All ways meet at the ends, so there any sideways move is allowed.
        const bool meeting = s == 1 || s + 1 == stations;
        for (int o = -c.offsets; o <= c.offsets; ++o) {
            if (s + 1 == stations && o != 0)
                continue;
            Node& to = node(s, o);
            for (int f = -c.offsets; f <= c.offsets; ++f) {
                const int move = o - f;
                if ((!meeting && std::abs(move) > kMostMove) || (s == 1 && f != 0))
                    continue;
                const Node& from = node(s - 1, f);
                const double km = std::max(1.0e-6, radius * length(to.at - from.at));
                const double steep =
                    std::abs(to.height_m - from.height_m) / (1000.0 * km) / c.slope;
                const double water = to.open || from.open ? kOpenWater : 0.0;
                const double here =
                    to.water + km * (0.5 * (from.going + to.going) + steep * steep + water);
                const int kept = std::clamp(move, -kMostMove, kMostMove) + kMostMove;
                for (int m = 0; m < kMoves; ++m) {
                    const double turn = meeting ? 0.0 : move - (m - kMostMove);
                    const auto last = static_cast<std::size_t>(m);
                    const double cost = from.cost[last] + here + turn_km * turn * turn;
                    const auto k = static_cast<std::size_t>(kept);
                    if (cost < to.cost[k]) {
                        to.cost[k] = cost;
                        to.before[k] = m;
                        to.from[k] = f;
                    }
                }
            }
        }
    }
    std::vector<Vec3> out(stations);
    int o = 0;
    const Node& goal = node(stations - 1, 0);
    auto move = static_cast<std::size_t>(std::min_element(goal.cost.begin(), goal.cost.end()) -
                                         goal.cost.begin());
    for (std::size_t s = stations; s-- > 0;) {
        const Node& n = node(s, o);
        out[s] = n.at;
        o = n.from[move];
        move = static_cast<std::size_t>(n.before[move]);
    }
    return out;
}

// Evens out small kinks; the ends stay.
void even_out(std::vector<Vec3>& line, int rounds) {
    for (; rounds > 0; --rounds) {
        const std::vector<Vec3> was = line;
        for (std::size_t k = 1; k + 1 < line.size(); ++k)
            line[k] = normalized(was[k - 1] + was[k] * 2.0 + was[k + 1]);
    }
}

std::vector<Vec3> straight(const Vec3& a, const Vec3& b, int pieces) {
    std::vector<Vec3> out;
    for (int k = 0; k <= pieces; ++k)
        out.push_back(normalized(a + (b - a) * (static_cast<double>(k) / pieces)));
    return out;
}

Ways::Line packed(const std::vector<Vec3>& line) {
    Ways::Line out;
    out.reserve(line.size());
    for (const Vec3& v : line)
        out.push_back(point(v));
    return out;
}

Vec3 site(const Place& p) {
    const double lat = p.latitude_deg * kPi / 180.0, lng = p.longitude_deg * kPi / 180.0;
    return {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
}

}  // namespace

Ways::Ways(Places& places, Network network) : places_(&places), network_(std::move(network)) {
    at_cell_.resize(places.terrain().atlas().cell_count());
    for (uint32_t k = 0; k < network_.legs.size(); ++k) {
        at_cell_[network_.legs[k].a].push_back(k);
        at_cell_[network_.legs[k].b].push_back(k);
    }
}

double Ways::wander() const {
    return kPatches * std::max(kLeastPatches, 1.0 - places_->habitation().period.street_order);
}

const Ways::Line& Ways::road(uint32_t leg, bool fine) {
    return line(leg, Build::road, fine);
}
const Ways::Line& Ways::railway(uint32_t leg, bool fine) {
    return line(leg, Build::railway, fine);
}

const Ways::Line& Ways::line(uint32_t leg, Build build, bool fine) {
    const uint64_t key =
        uint64_t{leg} * 4 + static_cast<uint64_t>(build) * 2 + static_cast<uint64_t>(fine);
    const auto known = lines_.find(key);
    if (known != lines_.end())
        return known->second;
    const Terrain& terrain = places_->terrain();
    const double radius = terrain.atlas().spec.planet.radius_km;
    Corridor c;
    c.magic = places_->habitation().magic.get();
    c.slope = build == Build::railway ? kRailSlope : kRoadSlope;
    c.wander = build == Build::railway ? kPatches * kLeastPatches : wander();
    c.turn_km = build == Build::railway ? kRailTurnKm : kRoadTurnKm;
    std::vector<Vec3> way;
    if (fine) {
        // Starts from the rough way and looks closer on both sides of it.
        for (const Point& p : line(leg, build, false))
            way.push_back(vec(p));
        const double step = radius * length(way[1] - way[0]);
        c.reach_km = 0.7 * step;
        c.offsets = 4;
        way = cheapest(terrain, smoothed(way, kFinePerRough), c);
        even_out(way, build == Build::railway ? 8 : 2);
    } else {
        const Vec3 a = site(places_->city(network_.legs[leg].a));
        const Vec3 b = site(places_->city(network_.legs[leg].b));
        const double km = radius * length(b - a);
        c.reach_km = 0.3 * km;
        c.offsets = 8;
        way = cheapest(terrain, straight(a, b, std::clamp(static_cast<int>(km / 2.0), 8, 48)), c);
    }
    return lines_.emplace(key, packed(way)).first->second;
}

const std::vector<Ways::Line>& Ways::lanes(uint32_t cell) {
    const auto known = lanes_.find(cell);
    if (known != lanes_.end())
        return known->second;
    const Terrain& terrain = places_->terrain();
    const double radius = terrain.atlas().spec.planet.radius_km;
    // Each place, the largest first, is tied to the nearest way that is there.
    std::vector<Vec3> reached;
    for (const uint32_t leg : at_cell_[cell]) {
        for (const Point& p : road(leg, true))
            reached.push_back(vec(p));
    }
    std::vector<Line> out;
    for (const Place& place : places_->in_cell(cell)) {
        const Vec3 at = site(place);
        if (reached.empty()) {
            reached.push_back(at);
            continue;
        }
        const Vec3* nearest = &reached.front();
        double best = std::numeric_limits<double>::infinity();
        for (const Vec3& r : reached) {
            const Vec3 gap = r - at;
            if (dot(gap, gap) < best) {
                best = dot(gap, gap);
                nearest = &r;
            }
        }
        const double km = radius * std::sqrt(best);
        if (km < 0.02)
            continue;
        Corridor c;
        c.reach_km = 0.2 * km;
        c.offsets = 3;
        c.magic = places_->habitation().magic.get();
        c.wander = wander();
        const std::vector<Vec3> way = cheapest(
            terrain, straight(*nearest, at, std::clamp(static_cast<int>(km / kLaneStepKm), 3, 40)),
            c);
        reached.insert(reached.end(), way.begin() + 1, way.end());
        out.push_back(packed(way));
    }
    return lanes_.emplace(cell, std::move(out)).first->second;
}

}  // namespace worldgen
