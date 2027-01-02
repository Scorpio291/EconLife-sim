// Which rivers build deltas, and out of what: mud, sand, waves and the depth of the sea.

#include <algorithm>
#include <cmath>
#include <numeric>

#include "deltas.h"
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
            if (p.surface[near] != static_cast<uint8_t>(Surface::ocean))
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

}  // namespace

void build_deltas(const Climate& climate, WorldAtlas& atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    DeltaLayer& out = atlas.deltas;
    out = {};
    const std::vector<double> load = loads(atlas);
    std::vector<uint32_t> mouths;
    std::vector<uint32_t> largest(n, kNowhere);  // the river that runs on through a cell
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t to = p.downstream[i];
        if (to == kNowhere || p.discharge_m3s[i] <= static_cast<float>(kSmallestRiverM3s))
            continue;
        if (p.surface[to] == static_cast<uint8_t>(Surface::ocean)) {
            mouths.push_back(i);
        } else if (largest[to] == kNowhere || p.discharge_m3s[i] > p.discharge_m3s[largest[to]]) {
            largest[to] = i;
        }
    }
    // The largest first: where two meet, the lesser river runs out over the other's land.
    std::stable_sort(mouths.begin(), mouths.end(),
                     [&](uint32_t a, uint32_t b) { return load[a] > load[b]; });

    std::vector<float>& ends = atlas.physical.river_ends;
    ends.assign(n, 1.0F);
    const Terrain terrain(atlas);
    struct Done {
        Flat flat;
        double spacing_km, reach_km;
        int left, bottom, wide, tall;
        std::size_t first;
        std::vector<DeltaChannel> channels;
    };
    std::vector<Done> done;
    // The height that an earlier delta gives to a place, or 0, and which it is.
    std::size_t whose = 0;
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
                return height;
            }
        }
        return 0.0;
    };
    // Whether the way from a to b crosses a channel of an earlier delta.
    const auto crosses = [&](const Vec3& a, const Vec3& b) {
        for (const Done& d : done) {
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
                if (of_way(0) != of_way(1) && of_channel(from) != of_channel(to))
                    return true;
            }
        }
        return false;
    };
    // A river that comes to the land of an earlier delta runs over it to the nearest channel.
    // Where a channel lies in older land, it ends in that.
    // False if there is no such land on its way.
    const auto join = [&](uint32_t cell) {
        constexpr int kLooks = 64;
        Vec3 before = normalized(terrain.river_course(cell, largest[cell], 0.0));
        for (int k = 0; k <= kLooks; ++k) {
            const double t = static_cast<double>(k) / kLooks;
            const Vec3 at = normalized(terrain.river_course(cell, largest[cell], t));
            if (crosses(before, at)) {
                ends[cell] = static_cast<float>(t);
                return true;
            }
            before = at;
            if (built_m(at) <= 0.0)
                continue;
            Done& d = done[whose];
            const Vec3 off = at - d.flat.origin;
            const double x = dot(off, d.flat.ahead) * d.flat.radius_km;
            const double y = dot(off, d.flat.left) * d.flat.radius_km;
            double least = 1.0e9;
            DeltaChannel way;
            way.flow_m3s = static_cast<double>(p.discharge_m3s[cell]);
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
                return true;
            way.x_km[0] = x;
            way.y_km[0] = y;
            way.level_m[0] = std::max(way.level_m[1], built_m(at) - 0.5);
            ends[cell] = static_cast<float>(t);
            d.channels.push_back(way);
            return true;
        }
        return false;
    };

    const auto looked = [&](const Vec3& point, double spacing_km, uint32_t near) {
        return terrain.without_streams(point, spacing_km, near);
    };
    for (const uint32_t mouth : mouths) {
        if (join(mouth) || load[mouth] < kLeastLoadMt)
            continue;
        const uint32_t outside = p.downstream[mouth];
        const double waves = waves_mt(terrain, outside,
                                      std::max(1.0, static_cast<double>(climate.wind_ms[outside])));
        const double stays = kStays * load[mouth] / kMudTonnesM3 / 1000.0;  // km3 a year
        if (waves_take_all(stays, waves / kSandTonnesM3 / 1000.0))
            continue;
        // Down the river to the last place where it still runs over land. Arms of the sea can
        // reach far up its valley.
        const double rough_km = std::max(2.0, 0.05 * terrain.cell_spacing_km());
        uint32_t cell = mouth;
        double along = -1.0;
        Vec3 at, before;
        for (; along < 0.0;) {
            constexpr int kLooks = 32;
            for (int k = kLooks; k >= 0; --k) {
                const double t = static_cast<double>(k) / kLooks;
                const Vec3 here = terrain.river_course(cell, largest[cell], t);
                const Water water =
                    looked(terrain.off_course_map(here, rough_km), rough_km, cell).water;
                if (water != Water::sea) {
                    along = t;
                    at = normalized(here);
                    before = normalized(terrain.river_course(cell, largest[cell], t - 0.1));
                    break;
                }
            }
            if (along < 0.0 && largest[cell] == kNowhere)
                break;
            if (along < 0.0)
                cell = largest[cell];
        }
        if (along < 0.0)
            continue;

        Flat flat;
        flat.radius_km = atlas.spec.planet.radius_km;
        flat.origin = at;
        flat.ahead = at - before;
        flat.ahead = normalized(flat.ahead - at * dot(flat.ahead, at));
        flat.left = cross(at, flat.ahead);

        DeltaInput in;
        in.flow_m3s = static_cast<double>(p.discharge_m3s[mouth]);
        in.load_km3_a_year = stays;
        in.years = kYears;
        in.seed = random_u64(atlas.spec.seed, Stage::deltas, p.cell[cell]);
        in.waves_km3_a_year = waves / kSandTonnesM3 / 1000.0;
        in.river_km.emplace_back(0.0, 0.0);
        for (uint32_t c = cell; c != kNowhere && in.river_km.size() < 40; c = largest[c]) {
            for (int k = 9; k >= 0; --k) {
                const double t = 0.1 * k;
                if (c == cell && t > along)
                    continue;
                const Vec3 off = terrain.river_course(c, largest[c], t) - at;
                in.river_km.emplace_back(flat.radius_km * dot(off, flat.ahead),
                                         flat.radius_km * dot(off, flat.left));
            }
        }
        // Lakes and hollows behind the shore are not the sea's.
        const auto height = [&](const GroundPoint& g) {
            return g.water == Water::sea ? std::min(-0.1, g.elevation_m)
                                         : std::max(0.0, g.elevation_m);
        };
        // The mouth in the landscape, which lies a little beside its place on the rivers' map.
        Flat real = flat;
        real.origin = terrain.off_course_map(at, rough_km);
        real.ahead = normalized(flat.ahead - real.origin * dot(flat.ahead, real.origin));
        real.left = cross(real.origin, real.ahead);
        in.ground_m = [&](double x_km, double y_km) {
            return height(looked(real.place(x_km, y_km), 2.0 * rough_km, cell));
        };
        in.square_m = [&](int side, int mouth_x, int mouth_y, double step_km) {
            // Points of the landscape are looked up and then put where they lie on the map.
            const auto count = static_cast<std::size_t>(side * side);
            std::vector<double> sum(count, 0.0), times(count, 0.0);
            // The bends move a place by some tenth of a cell of the atlas at most.
            const int beyond = std::min(
                side / 6, 1 + static_cast<int>(0.15 * terrain.cell_spacing_km() / step_km));
            uint32_t near = cell;
            for (int b = -beyond; b < side + beyond; ++b) {
                for (int a = -beyond; a < side + beyond; ++a) {
                    const Vec3 point = real.place((a - mouth_x) * step_km, (b - mouth_y) * step_km);
                    const Vec3 off = terrain.on_course_map(point, step_km) - flat.origin;
                    const double x = dot(off, flat.ahead) * flat.radius_km / step_km;
                    const double y = dot(off, flat.left) * flat.radius_km / step_km;
                    const int i = static_cast<int>(std::lround(x)) + mouth_x;
                    const int j = static_cast<int>(std::lround(y)) + mouth_y;
                    if (i < 0 || j < 0 || i >= side || j >= side)
                        continue;
                    const GroundPoint g = looked(point, step_km, near);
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
                        built_m(flat.place((i - mouth_x) * step_km, (j - mouth_y) * step_km));
                    sum[k] = built > 0.0 ? built : sum[k] / times[k];
                }
            }
            return sum;
        };
        const DeltaShape shape = grow_delta(in);
        if (shape.height_m.empty() || shape.channels.empty())
            continue;

        const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)), lng = std::atan2(at.y, at.x);
        const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng),
                         std::cos(lat)};
        const Vec3 east{-std::sin(lng), std::cos(lng), 0.0};
        out.cell.push_back(cell);
        ends[cell] = static_cast<float>(along);
        out.latitude_deg.push_back(lat * 180.0 / kPi);
        out.longitude_deg.push_back(lng * 180.0 / kPi);
        out.seaward_deg.push_back(std::atan2(dot(flat.ahead, east), dot(flat.ahead, north)) *
                                  180.0 / kPi);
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
        done.push_back({flat, shape.spacing_km, reach, shape.left, shape.bottom, shape.wide,
                        shape.tall, out.height_m.size(), shape.channels});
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
