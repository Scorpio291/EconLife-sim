#include "worldgen/terrain.h"

#include <h3api.h>

#include <algorithm>
#include <cmath>

#include "grid.h"
#include "growth.h"
#include "ice.h"
#include "random.h"
#include "stages.h"
#include "streams.h"
#include "worldgen/geology.h"

namespace worldgen {

namespace {

// The noise swings by about this much, root mean square, over half a wave.
constexpr double kNoiseSwing = 0.38;
// From ridge to valley, hills are this many times their root mean square.
constexpr double kRidgeToValley = 2.8;
// Even plains roll by some tens of metres from one cell to the next.
constexpr double kPlainsRoughnessM = 35.0;
constexpr int kMostOctaves = 16;

// Shapes smaller than this are stones and hummocks, which soften every slope
// but do not make it steeper.
constexpr double kSlopeOverKm = 0.1;
// Small streams wind by this share of the distance between them.
constexpr double kStreamBends = 0.14;
// The share of all height differences that lies in one octave, when each is lower than the
// one above as `hill_height` says.
const double kPart = std::sqrt(1.0 - std::pow(2.0, -2.0 * kWideHills));
// How much the small valleys lower the land on average, next to its roughness: measured
// on cells of every kind, 0.6 to 0.7 throughout.
constexpr double kValleysTake = 0.65;
// Valleys begin to show when they are this many pixels wide.
constexpr double kFade = 1.25;

// Flat layers of rock: hard ones stand as cliffs, soft ones as slopes. Single layers are
// some tens of metres to two hundred thick, as in the walls of the Grand Canyon, where
// cliffs are about six times as steep as the slopes between them.
constexpr double kThinLayerM = 30.0, kThickLayerM = 200.0;
constexpr double kCliffSteeper = 6.0;
constexpr uint64_t kLayers = 24;  // alternately soft and hard; the pile repeats below itself
// Layers bend gently up and down over long distances.
constexpr double kLayersBendM = 500.0, kLayersBendKm = 1200.0;
// Soil and plants hide the steps where rain keeps them growing. At this much rain a year
// they hide half: dry woodland begins there.
constexpr double kSoilRainMm = 700.0;
// Above the water the steps take this much height to appear: rubble lies at the foot.
constexpr double kRubbleM = 120.0;
constexpr double kStepsOverKm = 1.0;  // the sides of valleys wider than this have steps

constexpr int kRiverPieces = 5;
constexpr double kDropOffM = 60.0;  // a river's floor ends over this much depth of still water

// The rim of a gorge lies at most this share of a cell away, since a river runs up to half
// a cell from the centre and only the cells around a point are asked.
constexpr double kWidestGorge = 0.27;
constexpr double kUnevenTrough = 0.6;
constexpr double kWornSidesM = 300.0;
constexpr double kFloodFallsM = 400.0;
constexpr double kFloodShowsM = 10.0;  // water shallower than this fills up less beside it
constexpr double kGorgeBankKm = 0.02;
// The land of a delta shows where this much of the cells around a point is built, and the
// banks of its channels stand this high over the water.
constexpr double kDeltaShows = 0.25;
constexpr double kDeltaBankM = 0.7;
constexpr double kDeltaBeachKm = 0.6;

Vec3 vec(const std::array<float, 3>& a) {
    return {static_cast<double>(a[0]), static_cast<double>(a[1]), static_cast<double>(a[2])};
}
std::array<float, 3> packed(const Vec3& a) {
    return {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)};
}
double smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

}  // namespace

// Where a smooth slope's height ends up once hard layers have steepened and soft ones
// have worn back, and how much steeper the slope is there.
struct Stepped {
    double height_m, steeper;
};
Stepped step_slope(const std::vector<double>& layers, double height_m) {
    double pile = 0.0;
    for (const double m : layers)
        pile += m;
    double base = pile * std::floor(height_m / pile);
    // A soft layer and the hard one above it keep their height together.
    for (std::size_t k = 0; k + 1 < layers.size(); k += 2) {
        const double soft = layers[k], hard = layers[k + 1];
        const double at = height_m - base;
        if (at > soft + hard) {
            base += soft + hard;
            continue;
        }
        const double gentle = (soft + hard / kCliffSteeper) / (soft + hard);
        const double turn = soft / gentle;  // where the slope meets the cliff
        if (at < turn)
            return {base + at * gentle, gentle};
        return {base + soft + (at - turn) * gentle * kCliffSteeper, gentle * kCliffSteeper};
    }
    return {height_m, 1.0};
}

struct Terrain::Built {
    double share = 0.0, height_m = 0.0;  // of the land, 0 to 1
    double shore_km = 0.0;               // about how far inland
    // The nearest channel, if its bank is near: how far its middle is.
    double distance_km = 1.0e9, width_km = 0.0, flow_m3s = 0.0, level_m = 0.0;
    uint32_t cell = 0;  // of its river
};

struct Terrain::Shaped {
    GroundPoint ground;
    StreamGround streams;
};

// Leopold and Maddock's relations (1953) with common coefficients.
double river_width_km(double discharge_m3s) {
    return 0.005 * std::sqrt(discharge_m3s);
}
double river_depth_m(double discharge_m3s) {
    return 0.3 * std::pow(discharge_m3s, 0.4);
}

Terrain::Terrain(const WorldAtlas& atlas) : atlas_(&atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    const double radius = atlas.spec.planet.radius_km;
    lapse_c_per_m_ = kLapseKPerKm / 1000.0 * atlas.spec.planet.surface_gravity_ms2 / 9.81;
    center_.assign(n, {0.0, 0.0, 0.0});
    around_.assign(n, {});
    slope_.assign(n, {0.0, 0.0, 0.0});
    reach_.resize(n);
    roughness_m_.resize(n);
    can_flood_.assign(n, 0);
    layered_.assign(n, 0.0F);
    keeps_up_.assign(n, 0.0F);
    for (uint64_t k = 0; k < kLayers; ++k)
        layers_m_.push_back(kThinLayerM * std::pow(kThickLayerM / kThinLayerM,
                                                   random_unit(atlas.spec.seed, Stage::strata, k)));
    // What a cell adds to its river, over its area.
    std::vector<double> adds(p.discharge_m3s.begin(), p.discharge_m3s.end());
    for (std::size_t i = 0; i < n; ++i)
        if (p.downstream[i] != kNowhere)
            adds[p.downstream[i]] -= static_cast<double>(p.discharge_m3s[i]);
    runoff_m3s_km2_.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        runoff_m3s_km2_[i] = static_cast<float>(std::max(0.0, adds[i]) / p.area_km2[i]);
    for (std::size_t i = 0; i < n; ++i) {
        const double lat = static_cast<double>(p.latitude_deg[i]) * kPi / 180.0;
        const double lng = static_cast<double>(p.longitude_deg[i]) * kPi / 180.0;
        center_[i] =
            packed({std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)});
        // Neighbouring hexagons of area A have centres sqrt(2 A / sqrt 3) apart.
        const double spacing = std::sqrt(2.0 * p.area_km2[i] / std::sqrt(3.0));
        spacing_km_ += spacing / static_cast<double>(n);
        // Short of the second ring, so cells outside the ring never matter.
        reach_[i] = static_cast<float>(1.15 * spacing / radius);

        around_[i].fill(kNoCell);
        around_[i][0] = static_cast<uint32_t>(i);
        H3Index disk[7] = {};
        if (gridDisk(p.cell[i], 1, disk) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::size_t next = 1;
        for (const H3Index c : disk) {
            if (c != 0 && c != p.cell[i])
                around_[i][next++] = find_cell(p.cell, c);
        }
        // The river went down by the depth of its gorge in the time of its cutting, and a
        // stream cuts as slope times the root of its flow. Dry land has none that keep up.
        const double down_a_year = static_cast<double>(p.gorge_depth_m[i]) /
                                   (static_cast<double>(kGorgeSteps) * kGorgeStepMyr * 1.0e6);
        const double flow_m2 = static_cast<double>(runoff_m3s_km2_[i]) * 3.156e7;
        if (down_a_year > 0.0)
            keeps_up_[i] = static_cast<float>(
                1000.0 * down_a_year /
                (kCutPerYear * strength_of(static_cast<Rock>(p.rock[i])).cut * std::sqrt(flow_m2) +
                 down_a_year));
        // Layers lie flat where no mountain belt has folded them; lava flows do too.
        const auto rock = static_cast<Rock>(p.rock[i]);
        const bool layers =
            rock == Rock::sandstone || rock == Rock::limestone || rock == Rock::volcanic;
        const bool folded = (p.setting[i] & (kMountainBelt | kOldBelt)) != 0;
        const double rain = static_cast<double>(p.precipitation_mm[i]) / kSoilRainMm;
        layered_[i] = layers && !folded ? static_cast<float>(1.0 / (1.0 + rain * rain)) : 0.0F;
    }
    streams_ = std::make_shared<const Streams>(atlas.spec.seed, radius, spacing_km_,
                                               getResolution(p.cell.front()));
    for (std::size_t i = 0; i < n; ++i) {
        // The slope through the neighbours. They stand evenly around the cell, so
        // the least-squares plane is a plain sum.
        const Vec3 here = vec(center_[i]);
        Vec3 sum;
        double square = 0.0, height_square = 0.0;
        int count = 0;
        for (std::size_t k = 1; k < 7; ++k) {
            const uint32_t c = around_[i][k];
            if (c == kNoCell)
                continue;
            const Vec3 step = vec(center_[c]) - here;
            const double rise =
                static_cast<double>(p.elevation_m[c]) - static_cast<double>(p.elevation_m[i]);
            sum = sum + step * rise;
            square += dot(step, step);
            height_square += rise * rise;
            ++count;
            if (p.surface[c] == static_cast<uint8_t>(Surface::ocean))
                can_flood_[i] = 1;
        }
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            can_flood_[i] = 1;
        if (p.surface[i] == static_cast<uint8_t>(Surface::basin))
            can_flood_[i] = 0;
        sum = sum * (2.0 / square);
        slope_[i] = packed(sum);
        roughness_m_[i] =
            static_cast<float>(std::hypot(kPlainsRoughnessM, std::sqrt(height_square / count)));
    }
    const DeltaLayer& d = atlas.deltas;
    std::vector<std::vector<uint32_t>> reached(d.size() > 0 ? n : 0);
    first_channel_.assign(d.height_m.size() + 1, 0);
    std::vector<std::pair<uint32_t, uint32_t>> beside;  // a point and a channel near it
    for (std::size_t k = 0; k < d.size(); ++k) {
        const double lat = d.latitude_deg[k] * kPi / 180.0, lng = d.longitude_deg[k] * kPi / 180.0;
        const double to = d.seaward_deg[k] * kPi / 180.0;
        const Vec3 origin{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng),
                         std::cos(lat)};
        const Vec3 ahead =
            north * std::cos(to) + Vec3{-std::sin(lng), std::cos(lng), 0.0} * std::sin(to);
        const Vec3 left = cross(origin, ahead);
        flats_.push_back({{origin.x, origin.y, origin.z},
                          {ahead.x, ahead.y, ahead.z},
                          {left.x, left.y, left.z}});
        // All cells that it may reach, from its own outwards.
        const double grain = static_cast<double>(d.spacing_km[k]);
        const double reach =
            grain *
                (2.0 +
                 std::hypot(std::max(std::abs(d.left[k]), std::abs(d.left[k] + d.wide[k])),
                            std::max(std::abs(d.bottom[k]), std::abs(d.bottom[k] + d.tall[k])))) +
            1.2 * spacing_km_;
        std::vector<uint32_t> row{d.cell[k]};
        reached[d.cell[k]].push_back(static_cast<uint32_t>(k));
        for (std::size_t i = 0; i < row.size(); ++i) {
            for (const uint32_t c : around_[row[i]]) {
                if (c == kNoCell || (!reached[c].empty() && reached[c].back() == k) ||
                    radius * length(vec(center_[c]) - origin) > reach)
                    continue;
                reached[c].push_back(static_cast<uint32_t>(k));
                row.push_back(c);
            }
        }
        const uint32_t last =
            k + 1 < d.size() ? d.first_channel[k + 1] : static_cast<uint32_t>(d.flow_m3s.size());
        for (uint32_t c = d.first_channel[k]; c < last; ++c) {
            const auto range = [&](float a, float b, int from, int count) {
                const double low = static_cast<double>(std::min(a, b)) / grain - from;
                const double high = static_cast<double>(std::max(a, b)) / grain - from;
                return std::pair(std::max(0, static_cast<int>(std::floor(low)) - 1),
                                 std::min(count - 1, static_cast<int>(std::ceil(high)) + 1));
            };
            const auto [x0, x1] = range(d.from_x_km[c], d.to_x_km[c], d.left[k], d.wide[k]);
            const auto [y0, y1] = range(d.from_y_km[c], d.to_y_km[c], d.bottom[k], d.tall[k]);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    beside.emplace_back(
                        d.first_ground[k] + static_cast<uint32_t>(y * d.wide[k] + x), c);
        }
    }
    std::sort(beside.begin(), beside.end());
    for (const auto& [point, c] : beside) {
        ++first_channel_[point + 1];
        channel_.push_back(c);
    }
    for (std::size_t i = 1; i < first_channel_.size(); ++i)
        first_channel_[i] += first_channel_[i - 1];
    first_delta_.assign(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!reached.empty())
            delta_.insert(delta_.end(), reached[i].begin(), reached[i].end());
        first_delta_[i + 1] = static_cast<uint32_t>(delta_.size());
    }
    // No stream cuts below the place where its water ends: the sea, or the bottom of a
    // basin without a way out.
    lowest_m_.assign(n, 0.0F);
    std::vector<uint8_t> known(n, 0);
    std::vector<uint32_t> way;
    for (std::size_t i = 0; i < n; ++i) {
        auto c = static_cast<uint32_t>(i);
        way.clear();
        while (known[c] == 0 && p.downstream[c] != kNowhere) {
            way.push_back(c);
            c = p.downstream[c];
        }
        if (known[c] == 0) {
            known[c] = 1;
            lowest_m_[c] =
                can_flood_[c] != 0 ? 0.0F : std::max(p.elevation_m[c], p.water_level_m[c]);
        }
        for (const uint32_t up : way) {
            known[up] = 1;
            lowest_m_[up] = lowest_m_[c];
        }
    }
}

GroundPoint Terrain::at(double latitude_deg, double longitude_deg, double spacing_km,
                        uint32_t near_cell) const {
    const double lat = latitude_deg * kPi / 180.0, lng = longitude_deg * kPi / 180.0;
    return at_direction(std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat),
                        spacing_km, near_cell);
}

uint32_t Terrain::nearest_cell(double x, double y, double z, uint32_t near_cell) const {
    const Vec3 point{x, y, z};
    // Walk to the nearest centre, always to the closest neighbour.
    uint32_t cell = near_cell;
    double best = dot(point, vec(center_[cell]));
    for (bool moved = true; moved;) {
        moved = false;
        for (const uint32_t c : around_[cell]) {
            if (c != kNoCell && dot(point, vec(center_[c])) > best) {
                best = dot(point, vec(center_[c]));
                cell = c;
                moved = true;
                break;
            }
        }
    }
    return cell;
}

double Terrain::blend(double x, double y, double z, uint32_t cell,
                      const std::vector<float>& per_cell) const {
    double weight = 0.0, sum = 0.0;
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = Vec3{x, y, z} - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        weight += t * t;
        sum += t * t * static_cast<double>(per_cell[c]);
    }
    return weight > 0.0 ? sum / weight : static_cast<double>(per_cell[cell]);
}

GroundPoint Terrain::at_direction(double x, double y, double z, double spacing_km,
                                  uint32_t near_cell) const {
    return shape({x, y, z}, spacing_km, near_cell, streams_->levels().size()).ground;
}

GroundPoint Terrain::without_streams(const Vec3& point, double spacing_km,
                                     uint32_t near_cell) const {
    return shape(point, spacing_km, near_cell, 0).ground;
}

Vec3 Terrain::bends(const Vec3& point, double rough, double spacing_km) const {
    const double radius = atlas_->spec.planet.radius_km;
    const uint64_t seed = atlas_->spec.seed;
    Vec3 out;
    double wave = 0.8 * spacing_km_, swing = 0.10 * spacing_km_;
    for (uint64_t o = 0; o < 7 && wave > 4.0 * spacing_km; ++o) {
        const Vec3 q = point * (radius / wave);
        out = out + Vec3{octave_noise(seed, Stage::river_course, 3 * o, q),
                         octave_noise(seed, Stage::river_course, 3 * o + 1, q),
                         octave_noise(seed, Stage::river_course, 3 * o + 2, q)} *
                        (swing / radius);
        wave *= 0.5;
        // On flat land rivers wind; between mountains they have to go straight.
        swing *= o == 1 ? 0.5 + 0.35 * 150.0 / (rough + 50.0) : 0.5;
    }
    return out - point * dot(out, point);  // along the ground
}

Vec3 Terrain::river_course(uint32_t cell, uint32_t from, double along) const {
    const PhysicalLayer& p = atlas_->physical;
    const Vec3 middle = vec(center_[cell]);
    const uint32_t to = p.downstream[cell];
    const bool mouth = p.surface[to] == static_cast<uint8_t>(Surface::ocean);
    const Vec3 a = from == kNowhere ? middle : (vec(center_[from]) + middle) * 0.5;
    const Vec3 b = mouth ? vec(center_[to]) : (vec(center_[to]) + middle) * 0.5;
    const double left = 1.0 - along;
    return a * (left * left) + middle * (2.0 * along * left) + b * (along * along);
}

Vec3 Terrain::on_course_map(const Vec3& point, double spacing_km, uint32_t near_cell) const {
    // Weighted as in shape(), or the bends would not be the same.
    double weight = 0.0, rough = 0.0;
    for (const uint32_t c : around_[nearest_cell(point.x, point.y, point.z, near_cell)]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = std::max(0.0, 1.0 - dot(step, step) / (reach * reach));
        weight += t * t * t;
        rough += t * t * t * static_cast<double>(roughness_m_[c]);
    }
    return point + bends(point, rough / weight, spacing_km);
}

Vec3 Terrain::off_course_map(const Vec3& place, double spacing_km, uint32_t near_cell) const {
    // The map can fold over itself in a sharp bend, where stepwise solutions go astray. So
    // this looks at a square of points, and then at ever smaller ones around the best.
    const double radius = atlas_->spec.planet.radius_km;
    const Vec3 up = normalized(place);
    const Vec3 side =
        normalized(cross(up, std::abs(up.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}));
    const Vec3 other = cross(up, side);
    Vec3 best = up;
    for (double wide = 0.25 * spacing_km_ / radius;; wide *= 0.4) {
        constexpr int kHalf = 3;
        const Vec3 middle = best;
        double least = 1.0e9;
        for (int b = -kHalf; b <= kHalf; ++b) {
            for (int a = -kHalf; a <= kHalf; ++a) {
                const Vec3 point =
                    normalized(middle + side * (wide * a / kHalf) + other * (wide * b / kHalf));
                const Vec3 straight = on_course_map(point, spacing_km, near_cell) - place;
                const double far = length(straight - up * dot(straight, up));
                if (far < least) {
                    least = far;
                    best = point;
                }
            }
        }
        if (wide * radius < 0.1 * spacing_km)
            return best;
    }
}

Terrain::Built Terrain::built(const Vec3& place, uint32_t cell) const {
    const DeltaLayer& d = atlas_->deltas;
    const double radius = atlas_->spec.planet.radius_km;
    Built out;
    for (uint32_t k = first_delta_[cell]; k < first_delta_[cell + 1]; ++k) {
        const uint32_t i = delta_[k];
        const auto across = [&](const std::array<double, 3>& axis) {
            return radius * ((place.x - flats_[i].origin[0]) * axis[0] +
                             (place.y - flats_[i].origin[1]) * axis[1] +
                             (place.z - flats_[i].origin[2]) * axis[2]);
        };
        const double x = across(flats_[i].ahead), y = across(flats_[i].left);
        const auto grain = static_cast<double>(d.spacing_km[i]);
        const double u = x / grain - d.left[i], v = y / grain - d.bottom[i];
        if (u < -1.5 || v < -1.5 || u > d.wide[i] + 0.5 || v > d.tall[i] + 0.5)
            continue;
        const int a = static_cast<int>(std::lround(u)), b = static_cast<int>(std::lround(v));
        // Smooth weights over three cells by three.
        const auto weights = [](double t) {
            return std::array<double, 3>{0.5 * (0.5 - t) * (0.5 - t), 0.75 - t * t,
                                         0.5 * (0.5 + t) * (0.5 + t)};
        };
        const std::array<double, 3> wx = weights(u - a), wy = weights(v - b);
        double share = 0.0, height = 0.0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (a + dx < 0 || b + dy < 0 || a + dx >= d.wide[i] || b + dy >= d.tall[i])
                    continue;
                const double h = static_cast<double>(
                    d.height_m[d.first_ground[i] +
                               static_cast<std::size_t>((b + dy) * d.wide[i] + a + dx)]);
                if (h > 0.0) {
                    const double w =
                        wx[static_cast<std::size_t>(dx + 1)] * wy[static_cast<std::size_t>(dy + 1)];
                    share += w;
                    height += w * h;
                }
            }
        }
        if (share > out.share) {
            out.share = share;
            out.height_m = height / share;
            out.shore_km = (share - kDeltaShows) * grain;
        }
        if (a < 0 || b < 0 || a >= d.wide[i] || b >= d.tall[i])
            continue;
        const std::size_t point = d.first_ground[i] + static_cast<std::size_t>(b * d.wide[i] + a);
        for (uint32_t e = first_channel_[point]; e < first_channel_[point + 1]; ++e) {
            const uint32_t c = channel_[e];
            const auto x0 = static_cast<double>(d.from_x_km[c]),
                       y0 = static_cast<double>(d.from_y_km[c]);
            const double dx = static_cast<double>(d.to_x_km[c]) - x0;
            const double dy = static_cast<double>(d.to_y_km[c]) - y0;
            const double t = std::clamp(
                ((x - x0) * dx + (y - y0) * dy) / std::max(1.0e-12, dx * dx + dy * dy), 0.0, 1.0);
            const double far = std::hypot(x - x0 - t * dx, y - y0 - t * dy);
            const auto flow = static_cast<double>(d.flow_m3s[c]);
            const double width = river_width_km(flow);
            if (far - 0.5 * width < out.distance_km - 0.5 * out.width_km) {
                out.distance_km = far;
                out.width_km = width;
                out.flow_m3s = flow;
                out.level_m = static_cast<double>(d.from_level_m[c]) * (1.0 - t) +
                              static_cast<double>(d.to_level_m[c]) * t;
                out.cell = d.cell[i];
            }
        }
    }
    return out;
}

Terrain::Shaped Terrain::shape(const Vec3& point, double spacing_km, uint32_t near_cell,
                               std::size_t stream_levels) const {
    Shaped shaped;
    GroundPoint& out = shaped.ground;
    const uint32_t cell = nearest_cell(point.x, point.y, point.z, near_cell);
    out.cell = cell;

    // Each cell carries its own height and slope; close to a centre that cell
    // counts most. The result has no steps, no kinks and no flat hexagons.
    const PhysicalLayer& p = atlas_->physical;
    double weight = 0.0, height = 0.0, rough = 0.0, open = 0.0, lowest = 0.0;
    double layered = 0.0, runoff = 0.0, warmth = 0.0, summer = 0.0, rain = 0.0, lake = 0.0,
           lake_level = 0.0;
    Vec3 slope;  // metres per planet radius
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        const double w = t * t * t;
        const auto ground = static_cast<double>(p.elevation_m[c]);
        weight += w;
        height += w * (ground + dot(vec(slope_[c]), step));
        slope = slope + vec(slope_[c]) * w;
        rough += w * static_cast<double>(roughness_m_[c]);
        open += w * can_flood_[c];
        layered += w * static_cast<double>(layered_[c]);
        lowest += w * static_cast<double>(lowest_m_[c]);
        // As it would be at sea level; the point's own height is added below.
        warmth +=
            w * (static_cast<double>(p.temperature_c[c]) + lapse_c_per_m_ * std::max(0.0, ground));
        summer += w * static_cast<double>(p.warmest_month_c[c] - p.temperature_c[c]);
        rain += w * static_cast<double>(p.precipitation_mm[c]);
        runoff += w * static_cast<double>(runoff_m3s_km2_[c]);
        if (can_flood_[c] == 0 && p.water_level_m[c] > p.elevation_m[c]) {
            lake += w;
            lake_level += w * static_cast<double>(p.water_level_m[c]);
        }
    }
    height /= weight;
    slope = slope * (1.0 / weight);
    rough /= weight;
    open /= weight;
    lowest /= weight;
    out.precipitation_mm = rain / weight;
    out.near_sea = open;
    const double radius = atlas_->spec.planet.radius_km;
    const uint64_t seed = atlas_->spec.seed;

    // The nearest rivers. Each runs from the middle of one cell border to the
    // next, bent towards the centres; the noise adds the smaller bends.
    double valley = 0.0, bed_weight = 0.0, river_level = 0.0;
    double gorge_cut = 0.0, late = 0.0, late_rise = 0.0, wall = 0.0;
    // Water that stands in a trough, how far up it reaches here, and how close by it is.
    struct Flood {
        double water, reaches, near;
    };
    std::vector<Flood> floods;
    double low_water = 0.0, trough_m = 1.0e9, trough_wide = 0.0;
    Vec3 gorge_slope, trough_slope;
    const auto carries = [&](uint32_t c) {
        return static_cast<double>(p.discharge_m3s[c]) > kSmallestRiverM3s &&
               p.downstream[c] != kNowhere;
    };
    bool any = false;
    for (const uint32_t c : around_[cell])
        any = any || (c != kNoCell && carries(c));
    const bool by_delta = first_delta_[cell] < first_delta_[cell + 1];
    Vec3 here;
    double nearest = 1.0e9;
    if (any || by_delta)
        here = point + bends(point, rough, spacing_km);
    if (any) {
        // Ice digs wider where the rock is weak.
        double wider = 0.0, patch = 0.5 * spacing_km_;
        for (uint64_t o = 0; o < 4 && patch > 4.0 * spacing_km; ++o) {
            wider += std::pow(0.7, static_cast<double>(o)) *
                     octave_noise(seed, Stage::weak_rock, 8 + o, point * (radius / patch));
            patch *= 0.5;
        }
        wider = std::exp(kUnevenTrough * wider);
        const auto between = [](const auto& from_a, const auto& over, const auto& to_b, double t) {
            return from_a * ((1.0 - t) * (1.0 - t)) + over * (2.0 * t * (1.0 - t)) + to_b * (t * t);
        };
        // A river's way through a cell, with what changes along it.
        struct Course {
            Vec3 a, over, b;
            std::array<double, 3> level, gorge, side, keeps_up, trough, bed;
            double ends;    // where a delta goes on from it, as a share of the way
            double beyond;  // the water where it ends
            double flow_a, flow_b;
        };
        const auto half = [](double x, double y) { return 0.5 * (x + y); };
        const auto level = [&](uint32_t i) {
            return std::max(0.0, static_cast<double>(p.water_level_m[i]));
        };
        const auto gorge_of = [&](uint32_t i) { return static_cast<double>(p.gorge_depth_m[i]); };
        const auto side_of = [&](uint32_t i) { return static_cast<double>(p.gorge_side_km[i]); };
        const auto trough_of = [&](uint32_t i) { return static_cast<double>(p.trough_depth_m[i]); };
        const auto bed_of = [&](uint32_t i) { return static_cast<double>(p.trough_bed_m[i]); };
        const auto keeps_up_of = [&](uint32_t i) { return static_cast<double>(keeps_up_[i]); };
        // The largest river that comes in, or the spring, runs on through the cell.
        const auto main_course = [&](uint32_t c, uint32_t from) {
            const uint32_t to = p.downstream[c];
            const bool mouth = p.surface[to] == static_cast<uint8_t>(Surface::ocean);
            const Vec3 middle = vec(center_[c]);
            const auto through = [&](const auto& of) {
                return std::array<double, 3>{from == kNoCell ? of(c) : half(of(from), of(c)), of(c),
                                             mouth ? 0.0 : half(of(to), of(c))};
            };
            return Course{
                from == kNoCell ? middle : (vec(center_[from]) + middle) * 0.5,
                middle,
                mouth ? vec(center_[to]) : (vec(center_[to]) + middle) * 0.5,
                through(level),
                through(gorge_of),
                through(side_of),
                through(keeps_up_of),
                through(trough_of),
                through(bed_of),
                static_cast<double>(p.river_ends[c]),
                mouth ? 0.0 : static_cast<double>(p.trough_water_m[c]),
                from == kNoCell ? kSmallestRiverM3s : static_cast<double>(p.discharge_m3s[from]),
                static_cast<double>(p.discharge_m3s[c])};
        };
        // A lesser one takes the short way to it and meets it a little downstream.
        const auto side_course = [&](uint32_t c, uint32_t from, const Course& main) {
            const Vec3 a = (vec(center_[from]) + vec(center_[c])) * 0.5;
            double least = 1.0e9, t = 0.0;
            for (int k = 1; k < kRiverPieces; ++k) {
                const double here_t = static_cast<double>(k) / kRiverPieces;
                const Vec3 gap = a - between(main.a, main.over, main.b, here_t);
                if (dot(gap, gap) < least) {
                    least = dot(gap, gap);
                    t = here_t + 0.5 / kRiverPieces;
                }
            }
            t = std::min(t, main.ends);
            const Vec3 b = between(main.a, main.over, main.b, t);
            const auto down_to = [&](const auto& of, const std::array<double, 3>& there) {
                const double first = half(of(from), of(c));
                const double last = between(there[0], there[1], there[2], t);
                return std::array<double, 3>{first, half(first, last), last};
            };
            // Less ice carves less, and a lesser trough ends high on the wall of the main one.
            const auto hangs = [&](const auto& of) {
                const double first = half(of(from), of(c)), last = std::min(first, of(from));
                return std::array<double, 3>{first, half(first, last), last};
            };
            const auto flow = static_cast<double>(p.discharge_m3s[from]);
            return Course{a,
                          (a + b) * 0.5,
                          b,
                          down_to(level, main.level),
                          down_to(gorge_of, main.gorge),
                          down_to(side_of, main.side),
                          down_to(keeps_up_of, main.keeps_up),
                          hangs(trough_of),
                          hangs(bed_of),
                          1.0,
                          std::max(main.beyond, highest_bed(main.level, main.gorge, main.bed, t)),
                          flow,
                          flow};
        };
        const auto follow = [&](uint32_t c, const Course& way) {
            const auto along = [&](const std::array<double, 3>& what, double t) {
                return between(what[0], what[1], what[2], t);
            };
            Vec3 start = way.a;
            double best_square = 1.0e9, best_t = 0.0;
            Vec3 outwards;
            for (int k = 1; k <= kRiverPieces; ++k) {
                const Vec3 end = between(way.a, way.over, way.b,
                                         way.ends * static_cast<double>(k) / kRiverPieces);
                const Vec3 line = end - start;
                const double part = std::clamp(
                    dot(here - start, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
                // Seen from above: up and down do not count.
                const Vec3 straight = here - (start + line * part);
                const Vec3 gap = straight - point * dot(straight, point);
                if (dot(gap, gap) < best_square) {
                    best_square = dot(gap, gap);
                    outwards = gap;
                    best_t = way.ends * (k - 1 + part) / kRiverPieces;
                }
                start = end;
            }
            const double distance = radius * std::sqrt(best_square);
            const double flow = way.flow_a + (way.flow_b - way.flow_a) * best_t;
            const double width = river_width_km(flow);
            // Bigger rivers have wider floors; steep land leaves them no room.
            const double floor_km =
                std::min(0.12 * spacing_km_, width * 4.0 * 150.0 / (rough + 50.0));
            const double deep = along(way.trough, best_t);
            const double half_km =
                std::min(kWidestGorge * spacing_km_, deep / (2000.0 * kTroughForm) * wider) + 1e-6;
            double sides_km = std::min(0.27 * spacing_km_, 1.0 + 0.9 * std::pow(flow, 0.25));
            // A large glacier has worn away the gentle sides that the river had made.
            const double gone = deep * deep / (deep * deep + kWornSidesM * kWornSidesM);
            sides_km += gone * (std::min(sides_km, 0.5 * half_km) - sides_km) + floor_km;
            const double inside = 1.0 - smooth((distance - floor_km) / sides_km);
            // Where ice has been, the bed can lie lower than farther down, under a lake or an
            // arm of the sea.
            const double depth = along(way.gorge, best_t);
            const double ground =
                along(way.level, best_t) - std::max(depth, along(way.bed, best_t));
            const bool ice = way.bed[0] + way.bed[1] + way.bed[2] > 0.0 || way.beyond > ground;
            const double water =
                ice ? std::max(way.beyond, highest_bed(way.level, way.gorge, way.bed, best_t))
                    : ground;
            const double out_km = std::max(0.0, distance - 0.5 * width - kGorgeBankKm);
            const double shown = 1.0 - smooth(2.0 * out_km / (kWidestGorge * spacing_km_) - 1.0);
            if (inside > 0.0) {
                valley = std::max(valley, inside);
                const double w = inside * inside;
                bed_weight += w;
                river_level += w * along(way.level, best_t);
                low_water += w * (along(way.level, best_t) * (1.0 - shown) + water * shown);
            }
            // The river cut down at a steady pace while the walls wore back at theirs, so
            // the walls rise evenly from its banks to the rim.
            const double side_km =
                std::min(kWidestGorge * spacing_km_, along(way.side, best_t)) + 1e-6;
            const double cut = depth * (1.0 - out_km / side_km);
            if (cut > gorge_cut) {
                gorge_cut = cut;
                gorge_slope =
                    out_km > 0.0 ? normalized(outwards) * (depth / side_km * radius) : Vec3{};
            }
            if (deep > 0.0) {
                // The trough: a parabola with a floor of rubble. Ice stood higher than the old
                // valley floor, so it has cut back the hills on either side as well.
                const double off = distance / half_km;
                const double rim = along(way.level, best_t);
                const double wall_m = rim - deep * (1.0 - off * off);
                const double floor_m = rim - along(way.bed, best_t);
                if (std::max(wall_m, floor_m) < trough_m) {
                    trough_m = std::max(wall_m, floor_m);
                    trough_slope = wall_m > floor_m ? normalized(outwards) *
                                                          (2.0 * deep * off / half_km * radius)
                                                    : Vec3{};
                    trough_wide = half_km;
                }
            }
            // Lower ground beside the trough is flooded too, less and less farther away.
            const double stands = water - ground - 1.0;  // less is a river
            if (stands > 0.0) {
                const double beyond_it = std::max(0.0, distance / half_km - 1.0);
                floods.push_back(
                    {water, water - kFloodFallsM * beyond_it * beyond_it,
                     std::min(1.0, stands / kFloodShowsM) * (1.0 - smooth(0.5 * beyond_it - 0.5))});
            }
            // Its streams follow it down. Each keeps up with the river where it runs steep
            // enough for its flow, so the less water it has, the higher it still is.
            if (shown * depth > late) {
                late = shown * depth;
                late_rise = along(way.keeps_up, best_t) * out_km;
                wall = depth / side_km;
            }
            if (distance - 0.5 * width < nearest) {
                nearest = distance - 0.5 * width;
                out.river_distance_km = distance;
                out.river_width_km = width;
                out.river_discharge_m3s = flow;
                out.river_low_flow = static_cast<double>(p.low_flow_m3s[c]) /
                                     static_cast<double>(p.discharge_m3s[c]);
            }
        };
        for (const uint32_t c : around_[cell]) {
            if (c == kNoCell || !carries(c))
                continue;
            // A river stays within about half a cell of the centre, and its valley
            // within 0.4 of that.
            const Vec3 off = here - vec(center_[c]);
            if (dot(off, off) * radius * radius > 1.3 * spacing_km_ * spacing_km_)
                continue;
            uint32_t largest = kNoCell;
            for (const uint32_t from : around_[c]) {
                if (from != kNoCell && from != c && p.downstream[from] == c && carries(from) &&
                    (largest == kNoCell || p.discharge_m3s[from] > p.discharge_m3s[largest]))
                    largest = from;
            }
            const Course main = main_course(c, largest);
            follow(c, main);
            for (const uint32_t from : around_[c]) {
                if (from != kNoCell && from != c && from != largest && p.downstream[from] == c &&
                    carries(from))
                    follow(c, side_course(c, from, main));
            }
        }
        if (bed_weight > 0.0) {
            river_level /= bed_weight;
            low_water /= bed_weight;
        }
    }

    // Hills start at waves as wide as a cell, which the atlas cannot hold.
    double wavelength = 2.0 * spacing_km_;
    const double highest = kPart * rough / kNoiseSwing / hill_height(2.0 * spacing_km_);
    // Bending the pattern makes ridges branch and curve like real ones.
    const Vec3 bent =
        warped(seed, point * (radius / (3.0 * spacing_km_)), 0.1) * (3.0 * spacing_km_ / radius);
    // In steep country the detail is ridges and valleys, in flat country swells.
    const double steep = rough / (rough + 250.0);
    double detail = 0.0;
    double carry = 1.0;
    for (int o = 0; o < kMostOctaves; ++o) {
        wavelength *= 0.5;
        const double amplitude = highest * hill_height(0.5 * wavelength);
        // Waves fade in between four and two sample steps, so nothing pops.
        const double shown = std::clamp(wavelength / (2.0 * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        const double scale = radius / wavelength;
        const NoiseSlope noise =
            octave_noise_slope(seed, Stage::terrain_detail, static_cast<uint64_t>(o), bent * scale);
        const double v = noise.value;
        const double size = std::sqrt(v * v + 0.0025);
        const double crest = 1.0 - std::min(1.0, 2.0 * size);
        // Crests are for whole mountains. Small ground is lumpy, not creased.
        const double sharp = steep * smooth(wavelength / 4.0);
        const double shape = (1.0 - sharp) * v + sharp * (crest * crest - 0.37);
        const double change = (1.0 - sharp) - sharp * 4.0 * crest * v / size;
        const double soft = std::pow(std::min(1.0, wavelength), 0.35);
        const double strength = shown * amplitude * carry * soft;
        detail += strength * shape;
        if (wavelength > kSlopeOverKm)
            slope = slope + noise.slope * (strength * change * scale);
        // Small hills stand on the ridges; valley floors fill up and stay smooth.
        carry = std::pow(carry, 0.7) * std::clamp(0.85 + 1.5 * shape, 0.25, 1.4);
    }

    // The sides of a river valley fall towards the river, which turns the streams
    // to it. Near the water the ground is the river's own flat floor.
    height += detail;
    // A cell's height is the mean of its land, valleys included, so between the small
    // valleys the land stands higher by what they take. Low land has less to lose.
    const double taken = kValleysTake * rough;
    if (height > lowest)
        height += taken * -std::expm1((lowest - height) / taken);
    // A river ends where the sea floor begins to fall away.
    if (open > 0.0)
        valley *= std::clamp(1.0 + height / kDropOffM, 0.0, 1.0);
    // The same in a lake: its water has no valley floor of its own.
    double waterline = 0.0;
    if (lake > 0.0) {
        const double shore = 1.0 - lake / weight;
        lake_level /= lake;
        waterline = lake_level - 1500.0 * shore * shore;
        valley *= std::clamp(1.0 + (height - waterline) / kDropOffM, 0.0, 1.0);
    }
    if (valley > 0.0)
        height += (river_level + 1.0 - height) * valley;
    slope = slope * (1.0 - valley);
    height -= gorge_cut;
    slope = slope + gorge_slope;
    // No ground beside the water lies below it, or the water would stand there as well: hollows
    // that the hills leave are full of what came down. By the open coast they are bays.
    const double unfilled = height;
    for (const Flood& f : floods) {
        if (unfilled < f.water + kDropOffM) {
            const double filled =
                f.water + kDropOffM * std::exp((unfilled - f.water) / kDropOffM - 1.0);
            height = std::max(height, unfilled + (filled - unfilled) * f.near * (1.0 - open));
        }
    }
    const bool dug = trough_m < height;
    if (dug) {
        height = trough_m;
        slope = trough_slope;
    }
    river_level = low_water;
    // A delta's plain lies over the old sea floor, flat but for its channels.
    double delta_level = 0.0, plain = 0.0, laid = 0.0;
    bool on_delta = false;
    if (by_delta) {
        const Built delta = built(here, cell);
        plain = smooth((delta.share - kDeltaShows) / kDeltaShows);
        const double off_km = delta.distance_km - 0.5 * delta.width_km;
        out.near_sea *= 1.0 - plain * smooth(delta.shore_km / kDeltaBeachKm);
        // Its channels have built banks for themselves, through old bays as well.
        const double bank = 1.0 - smooth(off_km / std::max(1e-6, delta.width_km));
        const double low =
            delta.height_m + bank * std::max(0.0, delta.level_m + kDeltaBankM - delta.height_m);
        laid = std::max(plain, bank);
        if (height < low) {
            height += (low - height) * laid;
            slope = slope * (1.0 - laid);
        }
        // Over older land the channel has cut down to its level, with gentle sides.
        if (delta.flow_m3s > 0.0)
            height = std::min(height, delta.level_m + kDeltaBankM +
                                          30.0 * std::max(0.0, off_km - delta.width_km));
        if (off_km < nearest) {
            nearest = off_km;
            on_delta = true;
            delta_level = delta.level_m;
            out.river_distance_km = delta.distance_km;
            out.river_width_km = delta.width_km;
            out.river_discharge_m3s = delta.flow_m3s;
            out.river_low_flow = static_cast<double>(p.low_flow_m3s[delta.cell]) /
                                 static_cast<double>(p.discharge_m3s[delta.cell]);
        }
    }

    shaped.streams.relief_m = kRidgeToValley * kPart * rough * (1.0 - laid);
    shaped.streams.late_m = std::max(0.0, late - gorge_cut) * (1.0 - laid);
    shaped.streams.late_rise_m = late_rise;
    if (dug) {
        shaped.streams.wall_m_km = length(trough_slope) / radius;
        shaped.streams.wall_km = trough_wide;
    } else if (gorge_cut > 0.0) {
        shaped.streams.wall_m_km = wall;
        shaped.streams.wall_km = late / wall;
    }
    shaped.streams.above_m = height - lowest;
    if (bed_weight > 0.0)
        shaped.streams.above_m = std::min(shaped.streams.above_m, height - river_level);
    if (laid > 0.0) {
        double& above = shaped.streams.above_m;
        above -= laid * std::max(0.0, above);
    }
    for (const Flood& f : floods) {
        double& above = shaped.streams.above_m;
        above += f.near * (std::min(above, std::max(0.0, height - f.water)) - above);
    }
    // Small valleys, the widest first: each cuts the ground that the next ones see.
    const Streams::Ground ground = [this](const Vec3& at, std::size_t level, uint32_t near) {
        return shape(at, streams_->levels()[level].apart_km, near, level).streams;
    };
    const double as_laid = height;
    bool steps_done = false;
    for (std::size_t l = 0; l < stream_levels; ++l) {
        const StreamLevel& level = streams_->levels()[l];
        // The points of the next level need every level above them whole.
        const bool for_points = stream_levels < streams_->levels().size();
        const double shown =
            for_points ? 1.0 : std::clamp(level.apart_km / (kFade * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        // Hard and soft layers make steps in the sides of the larger valleys, and the small
        // ones cut notches in those. The steps fade towards the water, so that it still
        // runs downhill.
        if (!steps_done && level.apart_km < kStepsOverKm) {
            steps_done = true;
            const double stepped =
                layered / weight * shown * smooth(shaped.streams.above_m / kRubbleM);
            if (stepped > 0.0) {
                const double bend = kLayersBendM * octave_noise(seed, Stage::strata, 0,
                                                                point * (radius / kLayersBendKm));
                const Stepped step = step_slope(layers_m_, height - bend);
                const double change = stepped * (step.height_m + bend - height);
                height += change;
                shaped.streams.above_m += change;
                slope = slope * (1.0 + stepped * (step.steeper - 1.0));
            }
        }
        Vec3 place = point;
        double wave = 0.8 * level.apart_km, swing = kStreamBends * level.apart_km;
        // Streams wind at every size; ravines run straighter down their slopes.
        const uint64_t sizes = l < 4 ? 5 - l : 1;
        for (uint64_t o = 0; o < sizes && (o == 0 || wave > 4.0 * spacing_km); ++o) {
            const Vec3 q = point * (radius / wave);
            const uint64_t field = 3 * (8 * l + o);
            place = place + Vec3{octave_noise(seed, Stage::stream_bends, field, q),
                                 octave_noise(seed, Stage::stream_bends, field + 1, q),
                                 octave_noise(seed, Stage::stream_bends, field + 2, q)} *
                                (swing / radius);
            wave *= 0.5;
            swing *= 0.5;
        }
        double inside = 0.0, sum = 0.0, bed = 0.0, closest_km = 1.0e9;
        double notch = 0.0, above_notch = 0.0, gorges = 0.0;
        Vec3 beside, notch_slope;
        for (const Stretch& s : streams_->near(point, l, cell, ground)) {
            const Vec3 line = s.to - s.from;
            const double part =
                std::clamp(dot(place - s.from, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            const Vec3 straight = place - (s.from + line * part);
            const Vec3 gap = straight - point * dot(straight, point);
            const double distance = radius * length(gap);
            if (distance < closest_km) {
                closest_km = distance;
                beside = gap;
            }
            const double flow = runoff / weight * (s.from_km2 + (s.to_km2 - s.from_km2) * part);
            const double width = river_width_km(flow);
            // Of streams that cover the point, the largest counts.
            const double off = std::max(distance - 0.5 * width, spacing_km);
            const double other =
                std::max(out.stream_distance_km - 0.5 * out.stream_width_km, spacing_km);
            if (flow > 0.0 && (out.stream_discharge_m3s <= 0.0 || off < other ||
                               (off == other && flow > out.stream_discharge_m3s))) {
                out.stream_distance_km = distance;
                out.stream_width_km = width;
                out.stream_discharge_m3s = flow;
            }
            // Its own gorge has walls as steep as the river's, or steeper where it is narrow.
            const double deep = s.from_late_m + (s.to_late_m - s.from_late_m) * part;
            if (deep > 0.0) {
                const double steep_m = std::max(wall, deep / level.reach_km);
                if (deep - steep_m * distance > notch) {
                    notch = deep - steep_m * distance;
                    above_notch = steep_m * distance;
                    notch_slope = normalized(gap) * (steep_m * radius);
                }
            }
            const double in = 1.0 - distance / level.reach_km;
            if (in <= 0.0)
                continue;
            inside = std::max(inside, in);
            sum += in * in;
            gorges += in * in * deep;
            bed += in * in * (s.from_m + (s.to_m - s.from_m) * part);
        }
        shaped.streams.stream_km = closest_km;
        shaped.streams.by_stream = closest_km < 1.0e9;
        shaped.streams.stream = point - beside;
        if (inside <= 0.0)
            continue;
        const double lower = bed / sum - height;
        const double cut = shown * inside * std::sqrt(inside);
        double above = shaped.streams.above_m;
        if (lower < 0.0) {
            height += cut * lower;
            above += cut * lower;
            const double steeper =
                -1.5 * shown * std::sqrt(inside) * lower * radius / level.reach_km;
            slope = slope * (1.0 - cut) + normalized(beside) * steeper;
        } else {
            // The ground falls faster than the stream's bed, which then lies on it. Away from
            // the stream the next water is farther down.
            above *= 1.0 - cut;
        }
        if (notch > 0.0) {
            height -= shown * notch;
            above = std::min(above - shown * notch, above_notch + (1.0 - shown) * notch);
            slope = slope + notch_slope * shown;
            shaped.streams.late_m -= shown * notch;
            const double steep_m = length(notch_slope) / radius;
            if (shown * steep_m > shaped.streams.wall_m_km) {
                shaped.streams.wall_m_km = shown * steep_m;
                shaped.streams.wall_km = (notch + above_notch) / steep_m;
            }
        }
        // Over the water of this stream, at the bottom of its gorge if it has one. Beside a
        // gorge the coarser water lies far below, and the nearer this stream is, the less
        // that counts; elsewhere the two are close and the closest_km in height holds.
        if (lower < 0.0) {
            const double over = height - (bed - shown * gorges) / sum;
            const double gorge = smooth(late / kRubbleM);
            above = (1.0 - gorge) * std::min(above, over) + gorge * (above + cut * (over - above));
        }
        // The mean of several beds can lie above the walls of the closest_km.
        if (notch > 0.0)
            above = std::max(above, std::min(shaped.streams.above_m - shown * notch, above_notch));
        shaped.streams.above_m = above;
    }

    // A plain at the level of the sea has nothing for them to cut into.
    height += laid * std::max(0.0, as_laid - height);
    out.elevation_m = height;
    out.slope = length(slope - point * dot(slope, point)) / (radius * 1000.0);
    const double sink = 1.0 - open;
    // Only ground beside the ocean can be under it. Farther in, low ground stays
    // dry; the limit sinks gradually so that it draws no line of its own.
    if (open > 0.0 && height < -4000.0 * sink * sink) {
        out.water = Water::sea;
        out.water_level_m = 0.0;
    } else if (lake > 0.0) {
        if (height < waterline) {
            out.water = Water::lake;
            out.water_level_m = lake_level;
        }
    }
    if (out.water == Water::none) {
        for (const Flood& f : floods) {
            if (height < f.reaches && (out.water == Water::none || f.water > out.water_level_m)) {
                out.water = f.water > 0.0 ? Water::lake : Water::sea;
                out.water_level_m = f.water;
            }
        }
    }
    if (out.water == Water::none && out.river_discharge_m3s > 0.0) {
        const double half = 0.5 * out.river_width_km;
        const double inside = 1.0 - out.river_distance_km / half;
        if (inside > 0.0) {
            out.water = Water::river;
            // (On the floor of a trough as on other valley floors: a metre below it.)
            out.water_level_m = std::min(height, on_delta ? delta_level
                                                 : dug    ? trough_m - 1.0
                                                          : river_level);
            out.elevation_m = out.water_level_m -
                              river_depth_m(out.river_discharge_m3s) * std::min(1.0, 2.0 * inside);
        }
    }
    out.temperature_c = warmth / weight - lapse_c_per_m_ * std::max(0.0, out.elevation_m);
    out.warmest_month_c = out.temperature_c + summer / weight;
    shaped.streams.height_m = out.elevation_m;
    shaped.streams.cell = cell;
    return shaped;
}

}  // namespace worldgen
