// Which rivers build deltas, and out of what: mud, sand, waves and the depth of the sea.

#include <algorithm>
#include <cmath>
#include <numeric>
#include <queue>

#include "deltas.h"
#include "ice.h"
#include "random.h"
#include "stages.h"
#include "worldgen/geology.h"
#include "worldgen/terrain.h"

namespace worldgen {

namespace {

constexpr double kSecondsPerYear = 3.156e7;

// What a river brings, from flow, area, height and warmth of its land: fitted to 488 rivers
// by Syvitski and Milliman (2007), in millions of tonnes a year, km3 a year, km2, km and C.
constexpr double kLoad = 0.0006, kLoadByFlow = 0.31, kLoadByArea = 0.5, kLoadLeastC = 2.0;
constexpr double kIceGrinds = 9.0;    // times as much more under ice
constexpr double kLakesKeep = 0.9;    // of what comes into them
constexpr double kLeastLoadMt = 1.0;  // rivers with less are left without a delta

// The sea came to rest some 7,000 years ago, and deltas all over Earth began to grow
// (Stanley and Warne 1994).
constexpr double kYears = 7000.0;
constexpr double kStays = 0.5;        // of the load, near the mouth; the finest mud drifts off
constexpr double kMudTonnesM3 = 1.3;  // as it lies, with the water in it
constexpr double kSandTonnesM3 = 1.6;

// Waves grow with the wind and the water it blows over (Shore Protection Manual, 1984), and
// carry this many kg of sand a second away from a mouth, in both directions together, for
// their height in m and period in s (Nienhuis and others 2015).
constexpr double kWavesCarry = 90.0, kWavesByHeight = 2.4, kWavesByPeriod = 0.2;
constexpr int kBearings = 16;
constexpr int kLooks = 32;  // along a river's way through a cell
constexpr int kCloser = 4;  // times as many near the water
// A river's way is looked at from where it is this far above the water, or this many cells up.
constexpr double kWellAboveM = 30.0;
constexpr std::size_t kMostCells = 40;
constexpr double kSameLevelM = 2.0;
constexpr double kDeepM = 20.0;       // no bay behind a bar is as deep as this
constexpr double kHillsHideM = 60.0;  // bends of the map can move a place by so much in height
constexpr double kFarthestKm = 2000.0;

// How easily rock falls to mud, in the same work of Syvitski and Milliman.
double softness(Rock rock) {
    switch (rock) {
        case Rock::shield:
            return 0.5;
        case Rock::folded:
            return 0.75;
        case Rock::sandstone:
            return 2.0;
        case Rock::limestone:
        case Rock::volcanic:
        case Rock::sea_floor:
            break;
    }
    return 1.0;
}

// Mud and sand that leave every cell, in millions of tonnes a year.
std::vector<double> loads(const WorldAtlas& atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    std::vector<double> area(n, 0.0), warmth(n, 0.0), soft(n, 0.0), ice(n, 0.0), top(n, 0.0);
    std::vector<double> kept(n, 0.0);  // area whose mud stays in lakes
    std::vector<double> out(n, 0.0);
    std::vector<uint32_t> order = from_the_mouths_up(p);
    std::reverse(order.begin(), order.end());
    for (const uint32_t i : order) {
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            continue;
        const double here = p.area_km2[i];
        const auto height = static_cast<double>(p.elevation_m[i]);
        area[i] += here;
        warmth[i] += here * static_cast<double>(p.temperature_c[i]);
        soft[i] += here * softness(static_cast<Rock>(p.rock[i]));
        ice[i] += p.climate_zone[i] == static_cast<uint8_t>(ClimateZone::ice) ? here : 0.0;
        top[i] = std::max(top[i], height);
        const auto level = static_cast<double>(p.water_level_m[i]);
        const double bed =
            level - static_cast<double>(std::max(p.gorge_depth_m[i], p.trough_bed_m[i]));
        const bool lake =
            level > height || static_cast<double>(p.trough_water_m[i]) > std::max(0.0, bed + 10.0);
        if (lake)
            kept[i] += kLakesKeep * (area[i] - kept[i]);
        const double flow = static_cast<double>(p.discharge_m3s[i]) * kSecondsPerYear / 1.0e9;
        out[i] = kLoad * (soft[i] / area[i]) * (1.0 + kIceGrinds * ice[i] / area[i]) *
                 (1.0 - kept[i] / area[i]) * std::pow(flow, kLoadByFlow) *
                 std::pow(area[i], kLoadByArea) * top[i] / 1000.0 *
                 std::max(kLoadLeastC, warmth[i] / area[i]);
        const uint32_t to = p.downstream[i];
        if (to == kNowhere || p.surface[to] == static_cast<uint8_t>(Surface::ocean))
            continue;
        area[to] += area[i];
        warmth[to] += warmth[i];
        soft[to] += soft[i];
        ice[to] += ice[i];
        kept[to] += kept[i];
        top[to] = std::max(top[to], top[i]);
    }
    return out;
}

struct Flat {  // the plane on which a delta lies
    Vec3 origin, ahead, left;
    double radius_km;

    Vec3 place(double x_km, double y_km) const {
        const double x = x_km / radius_km, y = y_km / radius_km;
        return origin * std::sqrt(1.0 - x * x - y * y) + ahead * x + left * y;
    }
};

// Whether a cell lies under a lake of its own, and not only under an arm of one.
bool in_lake(const PhysicalLayer& p, uint32_t cell) {
    return p.surface[cell] != static_cast<uint8_t>(Surface::ocean) &&
           p.water_level_m[cell] > p.elevation_m[cell];
}

// Sand that waves can carry along the shore, in millions of tonnes a year: for winds from
// all sides alike, over as much open water as lies there.
double waves_mt(const Terrain& terrain, uint32_t cell, double wind_ms) {
    const PhysicalLayer& p = terrain.atlas().physical;
    const double g = terrain.atlas().spec.planet.surface_gravity_ms2;
    const double radius = terrain.atlas().spec.planet.radius_km;
    const double step = terrain.cell_spacing_km();
    const double lat = static_cast<double>(p.latitude_deg[cell]) * kPi / 180.0;
    const double lng = static_cast<double>(p.longitude_deg[cell]) * kPi / 180.0;
    const Vec3 middle{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng), std::cos(lat)};
    const Vec3 east{-std::sin(lng), std::cos(lng), 0.0};
    double sum = 0.0;
    for (int k = 0; k < kBearings; ++k) {
        const double angle = 2.0 * kPi * k / kBearings;
        double open_km = 0.0;
        uint32_t near = cell;
        while (open_km < kFarthestKm) {
            const double far = open_km + step;
            const Vec3 at =
                middle * std::cos(far / radius) +
                (north * std::cos(angle) + east * std::sin(angle)) * std::sin(far / radius);
            near = terrain.nearest_cell(at.x, at.y, at.z, near);
            if (p.surface[near] != static_cast<uint8_t>(Surface::ocean) && !in_lake(p, near))
                break;
            open_km = far;
        }
        if (open_km <= 0.0)
            continue;
        const double reach = g * open_km * 1000.0 / (wind_ms * wind_ms);
        const double high =
            0.283 * std::tanh(0.0125 * std::pow(reach, 0.42)) * wind_ms * wind_ms / g;
        const double period = 7.54 * std::tanh(0.077 * std::pow(reach, 0.25)) * wind_ms / g;
        sum += kWavesCarry * std::pow(high, kWavesByHeight) * std::pow(period, kWavesByPeriod);
    }
    return sum / kBearings * kSecondsPerYear / 1.0e9;
}

// When the sea lay some 120 m lower, rivers crossed its floor by the lowest way. They cut through
// the hills that stand out of it near the coast, and the sea has come up into those valleys.
void drown_valleys(const Terrain& terrain, const std::vector<uint32_t>& mouths, PhysicalLayer& p) {
    const std::size_t n = p.surface.size();
    const double step_km = terrain.cell_spacing_km() / kLooks;
    const auto sea = [&](uint32_t i) {
        return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
    };
    const auto direction = [&](uint32_t i) {
        const double lat = static_cast<double>(p.latitude_deg[i]) * kPi / 180.0;
        const double lng = static_cast<double>(p.longitude_deg[i]) * kPi / 180.0;
        return Vec3{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    };
    // Open sea: water here and half way to every cell around.
    const auto open = [&](uint32_t i) {
        const Vec3 middle = direction(i);
        for (const uint32_t b : terrain.around(i)) {
            if (b == kNowhere)
                continue;
            const Vec3 at = normalized(middle + direction(b));
            if (!sea(b) || terrain.without_streams(b == i ? middle : at, step_km, i, false).water !=
                               Water::sea)
                return false;
        }
        return true;
    };
    // From the open sea inwards, always on over the lowest ground.
    using Next = std::pair<float, uint32_t>;
    std::priority_queue<Next, std::vector<Next>, std::greater<>> row;
    std::vector<uint32_t> out(n, kNowhere);
    for (uint32_t i = 0; i < n; ++i) {
        if (sea(i) && open(i)) {
            out[i] = i;
            row.emplace(p.elevation_m[i], i);
        }
    }
    while (!row.empty()) {
        const auto [height, i] = row.top();
        row.pop();
        for (const uint32_t b : terrain.around(i)) {
            if (b == kNowhere || !sea(b) || out[b] != kNowhere)
                continue;
            out[b] = i;
            row.emplace(std::max(height, p.elevation_m[b]), b);
        }
    }
    for (const uint32_t mouth : mouths) {
        uint32_t i = p.downstream[mouth];
        while (sea(i) && out[i] != kNowhere && out[i] != i) {
            p.drowned_to[i] = out[i];
            p.drowned_m3s[i] += p.discharge_m3s[mouth];
            i = out[i];
        }
    }
}

}  // namespace

void build_deltas(const Climate& climate, WorldAtlas& atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    DeltaLayer& out = atlas.deltas;
    out = {};
    const std::vector<double> load = loads(atlas);
    const auto sea = [&](uint32_t i) {
        return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
    };
    const auto carries = [&](uint32_t i) {
        return p.downstream[i] != kNowhere &&
               static_cast<double>(p.discharge_m3s[i]) > kSmallestRiverM3s;
    };
    std::vector<uint32_t> mouths;                // the last cells of rivers, before still water
    std::vector<uint32_t> largest(n, kNowhere);  // the river that runs on through a cell
    for (uint32_t i = 0; i < n; ++i) {
        if (!carries(i))
            continue;
        const uint32_t to = p.downstream[i];
        if (sea(to) || (in_lake(p, to) && !in_lake(p, i)))
            mouths.push_back(i);
        if (!sea(to) &&
            (largest[to] == kNowhere || p.discharge_m3s[i] > p.discharge_m3s[largest[to]]))
            largest[to] = i;
    }
    // The largest first: where two meet, the lesser river runs out over the other's land.
    std::stable_sort(mouths.begin(), mouths.end(),
                     [&](uint32_t a, uint32_t b) { return load[a] > load[b]; });

    atlas.physical.river_ends.assign(n, 1.0F);
    atlas.physical.river_meets_m.assign(n, 0.0F);
    atlas.physical.through_lake.assign(n, 0);
    atlas.physical.side_ends.assign(n, 1.0F);
    atlas.physical.side_meets_m.assign(n, 0.0F);
    atlas.physical.drowned_to.assign(n, kNowhere);
    atlas.physical.drowned_m3s.assign(n, 0.0F);
    Terrain terrain(atlas);
    drown_valleys(terrain, mouths, atlas.physical);
    terrain.rivers_changed();
    struct Done {
        Flat flat;
        double level_m;  // of its water
        double spacing_km, reach_km;
        int left, bottom, wide, tall;
        std::size_t first;
        std::vector<DeltaChannel> channels;
    };
    std::vector<Done> done;
    // The height that an earlier delta gives to a place, or 0, and which it is.
    std::size_t whose = 0, crossed = 0;
    const auto built_m = [&](const Vec3& at) {
        for (std::size_t k = 0; k < done.size(); ++k) {
            const Done& d = done[k];
            const Vec3 off = at - d.flat.origin;
            const double x = dot(off, d.flat.ahead) * d.flat.radius_km;
            const double y = dot(off, d.flat.left) * d.flat.radius_km;
            if (std::abs(x) > d.reach_km || std::abs(y) > d.reach_km ||
                dot(at, d.flat.origin) < 0.0)
                continue;
            const int a = static_cast<int>(std::lround(x / d.spacing_km)) - d.left;
            const int b = static_cast<int>(std::lround(y / d.spacing_km)) - d.bottom;
            if (a < 0 || b < 0 || a >= d.wide || b >= d.tall)
                continue;
            const auto height = static_cast<double>(
                out.height_m[d.first + static_cast<std::size_t>(b * d.wide + a)]);
            if (height > 0.0) {
                whose = k;
                return d.level_m + height;
            }
        }
        return 0.0;
    };
    // Whether the way from a to b crosses a channel of an earlier delta.
    const auto crosses = [&](const Vec3& a, const Vec3& b) {
        for (std::size_t n_done = 0; n_done < done.size(); ++n_done) {
            const Done& d = done[n_done];
            const auto across = [&](const Vec3& at) {
                const Vec3 off = at - d.flat.origin;
                return std::array<double, 2>{dot(off, d.flat.ahead) * d.flat.radius_km,
                                             dot(off, d.flat.left) * d.flat.radius_km};
            };
            const std::array<double, 2> from = across(a), to = across(b);
            if (std::hypot(from[0], from[1]) > 2.0 * d.reach_km || dot(a, d.flat.origin) < 0.0)
                continue;
            for (const DeltaChannel& c : d.channels) {
                // On which side of a line from p to q a place lies.
                const auto side = [](double px, double py, double qx, double qy, double x,
                                     double y) {
                    return (qx - px) * (y - py) - (qy - py) * (x - px) > 0.0;
                };
                const auto of_way = [&](std::size_t k) {
                    return side(from[0], from[1], to[0], to[1], c.x_km[k], c.y_km[k]);
                };
                const auto of_channel = [&](const std::array<double, 2>& at) {
                    return side(c.x_km[0], c.y_km[0], c.x_km[1], c.y_km[1], at[0], at[1]);
                };
                if (of_way(0) != of_way(1) && of_channel(from) != of_channel(to)) {
                    crossed = n_done;
                    return true;
                }
            }
        }
        return false;
    };
    // A piece of a river's way: through a cell of its own, or as the lesser one through the next.
    struct Piece {
        uint32_t cell;
        bool side;
    };
    const auto place = [&](const Piece& piece, double t) {
        return normalized(piece.side ? terrain.side_course(piece.cell, t)
                                     : terrain.river_course(piece.cell, largest[piece.cell], t));
    };
    // What a river comes to on its way down: still water, or the land of an earlier delta.
    enum class Meets : uint8_t { nothing, water, delta };
    struct End {
        Meets meets = Meets::nothing;
        std::size_t piece = 0;
        double along = 0.0, level_m = 0.0;
        Vec3 at, before;
    };
    const double step_km = terrain.cell_spacing_km() / kLooks;
    const auto looked = [&](const Vec3& point, double spacing_km, uint32_t near) {
        return terrain.without_streams(point, spacing_km, near, false);
    };
    const auto still = [](const GroundPoint& g) {
        return g.water == Water::sea || g.water == Water::lake;
    };
    // Whether the sea reaches a place, or whether that is a hollow of its own.
    const auto reached = [&](const Vec3& start, uint32_t near) {
        const Vec3 up = normalized(start);
        const Vec3 east =
            normalized(cross(std::abs(up.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}, up));
        const Flat around{up, east, cross(up, east), atlas.spec.planet.radius_km};
        constexpr int kHalf = 32, kWide = 2 * kHalf + 1;
        std::vector<uint8_t> seen(static_cast<std::size_t>(kWide * kWide), 0);
        std::vector<std::pair<int, int>> row{{0, 0}};
        for (std::size_t k = 0; k < row.size(); ++k) {
            const auto [a, b] = row[k];
            if (std::max(std::abs(a), std::abs(b)) == kHalf)
                return true;
            const Vec3 here = around.place(a * step_km, b * step_km);
            const GroundPoint g = looked(here, step_km, near);
            if (k > 0 && g.water != Water::sea)
                continue;
            if (sea(g.cell) && g.elevation_m < -kDeepM)
                return true;
            for (const auto& [x, y] : {std::pair(1, 0), {-1, 0}, {0, 1}, {0, -1}}) {
                auto& known =
                    seen[static_cast<std::size_t>((b + y + kHalf) * kWide + a + x + kHalf)];
                if (known == 0)
                    row.emplace_back(a + x, b + y);
                known = 1;
            }
        }
        return false;
    };
    const auto low = [&](const Vec3& at, uint32_t near) {
        return looked(at, step_km, near).elevation_m <
               std::max(0.0, static_cast<double>(p.water_level_m[near])) + kHillsHideM;
    };
    const auto follow = [&](const std::vector<Piece>& way, bool to_sea, double level_m) {
        End end;
        Vec3 before = place(way[0], 0.0), prior = before;
        // Near the water the shore can lie between two looks, so there are more of them there.
        const auto looks = [&](std::size_t k, int from, int to, int of) {
            const uint32_t near = way[k].side ? p.downstream[way[k].cell] : way[k].cell;
            for (int i = from; i <= to; ++i) {
                const double t = static_cast<double>(i) / of;
                const Vec3 at = place(way[k], t);
                end.piece = k;
                end.along = t;
                end.at = at;
                end.before = prior;
                if (crosses(before, at) || built_m(at) > 0.0) {
                    end.meets = Meets::delta;
                    return true;
                }
                // (The way back from the map is long, and rivers on high ground need none.)
                if (low(at, near)) {
                    const Vec3 real = terrain.off_course_map(at, step_km);
                    const GroundPoint g = looked(real, step_km, near);
                    if (to_sea ? g.water == Water::sea && reached(real, g.cell)
                               : g.water == Water::lake &&
                                     std::abs(g.water_level_m - level_m) < kSameLevelM) {
                        end.meets = Meets::water;
                        end.level_m = level_m;
                        return true;
                    }
                }
                prior = before;
                before = at;
            }
            return false;
        };
        for (std::size_t k = 0; k < way.size(); ++k) {
            const uint32_t near = way[k].side ? p.downstream[way[k].cell] : way[k].cell;
            bool was = low(place(way[k], 0.0), near);
            if (k == 0 && looks(k, 0, 0, kLooks))
                return end;
            for (int i = 0; i < kLooks; ++i) {
                const bool is = low(place(way[k], (i + 1.0) / kLooks), near);
                const int of = was || is ? kCloser : 1;
                if (looks(k, i * of + 1, (i + 1) * of, kLooks * of))
                    return end;
                was = is;
            }
        }
        return end;
    };
    // A river that comes to the land of an earlier delta runs over it to the nearest channel.
    // Where a channel lies in older land, it ends in that. Gives the level where they meet.
    const auto join = [&](const End& end, double flow_m3s) {
        const double height = built_m(end.at);
        if (height <= 0.0)
            whose = crossed;
        Done& d = done[whose];
        const Vec3 off = end.at - d.flat.origin;
        const double x = dot(off, d.flat.ahead) * d.flat.radius_km;
        const double y = dot(off, d.flat.left) * d.flat.radius_km;
        double least = 1.0e9;
        DeltaChannel way;
        way.flow_m3s = flow_m3s;
        for (const DeltaChannel& c : d.channels) {
            const double far = std::hypot(c.x_km[1] - x, c.y_km[1] - y);
            if (c.flow_m3s >= way.flow_m3s && far < least) {
                least = far;
                way.x_km[1] = c.x_km[1];
                way.y_km[1] = c.y_km[1];
                way.level_m[1] = c.level_m[1];
            }
        }
        if (least > 1.0e8)
            return d.level_m;
        way.x_km[0] = x;
        way.y_km[0] = y;
        way.level_m[0] = std::max(way.level_m[1], height - d.level_m - 0.5);
        pour(d.channels, way.x_km[1], way.y_km[1], flow_m3s);
        d.channels.push_back(way);
        return d.level_m + way.level_m[0];
    };
    std::vector<uint8_t> listed(n, 0);
    for (const uint32_t i : mouths)
        listed[i] = 1;
    for (std::size_t next = 0; next < mouths.size(); ++next) {
        const uint32_t mouth = mouths[next];
        const uint32_t to = p.downstream[mouth];
        // Its way from the last place that lies well above the water.
        // (A lesser river can come to where a larger one has ended, in the sea or in a lake.)
        const double level = sea(to)                   ? 0.0
                             : in_lake(p, to)          ? static_cast<double>(p.water_level_m[to])
                             : p.through_lake[to] != 0 ? static_cast<double>(p.river_meets_m[to])
                                                       : 0.0;
        const bool to_sea = sea(to) || (!in_lake(p, to) && p.through_lake[to] == 0);
        std::vector<Piece> way{{mouth, false}};
        while (largest[way.back().cell] != kNowhere && way.size() < kMostCells &&
               static_cast<double>(p.water_level_m[way.back().cell]) < level + kWellAboveM)
            way.push_back({largest[way.back().cell], false});
        std::reverse(way.begin(), way.end());
        // And down through the water, until nothing more can be land.
        for (uint32_t c = mouth;
             !sea(p.downstream[c]) && p.downstream[p.downstream[c]] != kNowhere;) {
            const uint32_t on = p.downstream[c];
            if (on != to && !in_lake(p, on))
                break;
            way.push_back({largest[on] == c ? on : c, largest[on] != c});
            if (largest[on] != c || !carries(on))
                break;
            c = on;
        }
        End end = follow(way, to_sea, level);
        // The valley that leads on from the last place is full of the sea.
        if (end.meets == Meets::nothing) {
            if (!sea(to) || p.drowned_to[to] == kNowhere)
                continue;
            end.meets = Meets::water;
        }
        // From here on it is no river of its own.
        const auto stop = [&](double meets_m, std::size_t piece, double along) {
            for (std::size_t k = piece; k < way.size(); ++k) {
                const uint32_t c = way[k].cell;
                const auto t = static_cast<float>(k == piece ? along : 0.0);
                PhysicalLayer& q = atlas.physical;
                if (way[k].side) {
                    q.side_ends[c] = t;
                    q.side_meets_m[c] = static_cast<float>(meets_m);
                    continue;
                }
                if (q.river_ends[c] < 1.0F)
                    continue;
                q.river_ends[c] = t;
                q.river_meets_m[c] = static_cast<float>(meets_m);
                q.through_lake[c] = to_sea ? 0 : 1;
                // Those that joined it there go on by themselves.
                for (const uint32_t from : terrain.around(c)) {
                    if (from != kNowhere && from != c && carries(from) && p.downstream[from] == c &&
                        largest[c] != from && listed[from] == 0 && !in_lake(p, from)) {
                        listed[from] = 1;
                        mouths.push_back(from);
                    }
                }
            }
            terrain.rivers_changed();
        };
        const auto flow = static_cast<double>(p.discharge_m3s[mouth]);
        if (end.meets == Meets::delta) {
            stop(join(end, flow), end.piece, end.along);
            continue;
        }
        // Where the water reaches up to its spring there is no river to build anything.
        if (end.piece == 0 && end.along <= 0.0) {
            stop(end.level_m, 0, 0.0);
            continue;
        }
        const uint32_t cell =
            way[end.piece].side ? p.downstream[way[end.piece].cell] : way[end.piece].cell;
        const uint32_t outside = sea(to) || in_lake(p, to) ? to : cell;
        const double waves = waves_mt(terrain, outside,
                                      std::max(1.0, static_cast<double>(climate.wind_ms[outside])));
        const double stays = kStays * load[mouth] / kMudTonnesM3 / 1000.0;  // km3 a year
        if (load[mouth] < kLeastLoadMt || waves_take_all(stays, waves / kSandTonnesM3 / 1000.0)) {
            stop(end.level_m, end.piece, end.along);
            continue;
        }
        const Vec3 at = end.at, before = end.before;
        const double rough_km = std::max(2.0, 0.05 * terrain.cell_spacing_km());

        Flat flat;
        flat.radius_km = atlas.spec.planet.radius_km;
        flat.origin = at;
        flat.ahead = at - before;
        flat.ahead = normalized(flat.ahead - at * dot(flat.ahead, at));
        flat.left = cross(at, flat.ahead);

        DeltaInput in;
        in.flow_m3s = flow;
        in.load_km3_a_year = stays;
        in.years = to_sea ? kYears : kSinceIceYears;
        in.seed = random_u64(atlas.spec.seed, Stage::deltas, p.cell[cell]);
        in.waves_km3_a_year = waves / kSandTonnesM3 / 1000.0;
        in.river_km.emplace_back(0.0, 0.0);
        std::vector<std::pair<std::size_t, double>> places{{end.piece, end.along}};
        for (std::size_t k = end.piece + 1; k-- > 0 && in.river_km.size() < 60;) {
            for (int i = 9; i >= 0; --i) {
                if (k == end.piece && 0.1 * i > end.along)
                    continue;
                const Vec3 off = place(way[k], 0.1 * i) - at;
                places.emplace_back(k, 0.1 * i);
                in.river_km.emplace_back(flat.radius_km * dot(off, flat.ahead),
                                         flat.radius_km * dot(off, flat.left));
            }
        }
        // Other waters behind the shore are not its own.
        const auto height = [&](const GroundPoint& g) {
            const double over = g.elevation_m - end.level_m;
            return still(g) && std::abs(g.water_level_m - end.level_m) < kSameLevelM
                       ? std::min(-0.1, over)
                       : std::max(0.0, over);
        };
        // The mouth in the landscape, which lies a little beside its place on the rivers' map.
        Flat real = flat;
        real.origin = terrain.off_course_map(at, rough_km);
        real.ahead = normalized(flat.ahead - real.origin * dot(flat.ahead, real.origin));
        real.left = cross(real.origin, real.ahead);
        in.ground_m = [&](double x_km, double y_km) {
            return height(looked(real.place(x_km, y_km), 2.0 * rough_km, cell));
        };
        in.square_m = [&](int side, int mouth_x, int mouth_y, double apart_km) {
            // Points of the landscape are looked up and then put where they lie on the map.
            const auto count = static_cast<std::size_t>(side * side);
            std::vector<double> sum(count, 0.0), times(count, 0.0);
            // The bends move a place by some tenth of a cell of the atlas at most.
            const int beyond = std::min(
                side / 6, 1 + static_cast<int>(0.15 * terrain.cell_spacing_km() / apart_km));
            uint32_t near = cell;
            for (int b = -beyond; b < side + beyond; ++b) {
                for (int a = -beyond; a < side + beyond; ++a) {
                    const Vec3 point =
                        real.place((a - mouth_x) * apart_km, (b - mouth_y) * apart_km);
                    const Vec3 off = terrain.on_course_map(point, apart_km) - flat.origin;
                    const double x = dot(off, flat.ahead) * flat.radius_km / apart_km;
                    const double y = dot(off, flat.left) * flat.radius_km / apart_km;
                    const int i = static_cast<int>(std::lround(x)) + mouth_x;
                    const int j = static_cast<int>(std::lround(y)) + mouth_y;
                    if (i < 0 || j < 0 || i >= side || j >= side)
                        continue;
                    const GroundPoint g = looked(point, apart_km, near);
                    near = g.cell;
                    sum[static_cast<std::size_t>(j * side + i)] += height(g);
                    times[static_cast<std::size_t>(j * side + i)] += 1.0;
                }
            }
            // Places that no point came to get the mean of those around them.
            for (bool gaps = true; gaps;) {
                gaps = false;
                const std::vector<double> sums = sum, had = times;
                for (int j = 0; j < side; ++j) {
                    for (int i = 0; i < side; ++i) {
                        const auto k = static_cast<std::size_t>(j * side + i);
                        if (had[k] > 0.0)
                            continue;
                        gaps = true;
                        for (int y = std::max(0, j - 1); y <= std::min(side - 1, j + 1); ++y) {
                            for (int x = std::max(0, i - 1); x <= std::min(side - 1, i + 1); ++x) {
                                const auto from = static_cast<std::size_t>(y * side + x);
                                if (had[from] > 0.0) {
                                    sum[k] += sums[from] / had[from];
                                    times[k] += 1.0;
                                }
                            }
                        }
                    }
                }
            }
            for (int j = 0; j < side; ++j) {
                for (int i = 0; i < side; ++i) {
                    const auto k = static_cast<std::size_t>(j * side + i);
                    const double built =
                        built_m(flat.place((i - mouth_x) * apart_km, (j - mouth_y) * apart_km));
                    sum[k] = built != 0.0 ? std::max(0.0, built - end.level_m) : sum[k] / times[k];
                }
            }
            return sum;
        };
        const DeltaShape shape = grow_delta(in);
        if (shape.height_m.empty() || shape.channels.empty()) {
            stop(end.level_m, end.piece, end.along);
            continue;
        }
        stop(end.level_m + shape.channels[0].level_m[0], places[shape.begins].first,
             places[shape.begins].second);

        const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)), lng = std::atan2(at.y, at.x);
        const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng),
                         std::cos(lat)};
        const Vec3 east{-std::sin(lng), std::cos(lng), 0.0};
        out.cell.push_back(cell);
        out.latitude_deg.push_back(lat * 180.0 / kPi);
        out.longitude_deg.push_back(lng * 180.0 / kPi);
        out.seaward_deg.push_back(std::atan2(dot(flat.ahead, east), dot(flat.ahead, north)) *
                                  180.0 / kPi);
        out.water_level_m.push_back(static_cast<float>(end.level_m));
        out.load_mt_a_year.push_back(static_cast<float>(load[mouth]));
        out.waves_mt_a_year.push_back(static_cast<float>(waves));
        out.spacing_km.push_back(static_cast<float>(shape.spacing_km));
        out.left.push_back(static_cast<int16_t>(shape.left));
        out.bottom.push_back(static_cast<int16_t>(shape.bottom));
        out.wide.push_back(static_cast<int16_t>(shape.wide));
        out.tall.push_back(static_cast<int16_t>(shape.tall));
        out.first_ground.push_back(static_cast<uint32_t>(out.height_m.size()));
        const double reach = (1 + std::max({std::abs(shape.left), std::abs(shape.bottom),
                                            std::abs(shape.left + shape.wide),
                                            std::abs(shape.bottom + shape.tall)})) *
                             shape.spacing_km;
        done.push_back({flat, end.level_m, shape.spacing_km, reach, shape.left, shape.bottom,
                        shape.wide, shape.tall, out.height_m.size(), shape.channels});
        out.height_m.insert(out.height_m.end(), shape.height_m.begin(), shape.height_m.end());
    }
    for (const Done& d : done) {
        out.first_channel.push_back(static_cast<uint32_t>(out.flow_m3s.size()));
        for (const DeltaChannel& c : d.channels) {
            out.from_x_km.push_back(static_cast<float>(c.x_km[0]));
            out.from_y_km.push_back(static_cast<float>(c.y_km[0]));
            out.to_x_km.push_back(static_cast<float>(c.x_km[1]));
            out.to_y_km.push_back(static_cast<float>(c.y_km[1]));
            out.from_level_m.push_back(static_cast<float>(c.level_m[0]));
            out.to_level_m.push_back(static_cast<float>(c.level_m[1]));
            out.flow_m3s.push_back(static_cast<float>(c.flow_m3s));
        }
    }
}

}  // namespace worldgen
