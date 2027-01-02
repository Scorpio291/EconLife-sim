#include "worldgen/terrain.h"

#include <h3api.h>

#include <algorithm>
#include <cmath>

#include "grid.h"
#include "growth.h"
#include "random.h"
#include "streams.h"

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
// Valleys begin to show when they are this many pixels wide.
constexpr double kFade = 1.25;

// Rivers too small to follow from cell to cell are left to the small valleys.
constexpr double kSmallestRiverM3s = 2.0;
constexpr int kRiverPieces = 5;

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
    double runoff = 0.0, warmth = 0.0, summer = 0.0, rain = 0.0, lake = 0.0, lake_level = 0.0;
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
    const auto carries = [&](uint32_t c) {
        return static_cast<double>(p.discharge_m3s[c]) > kSmallestRiverM3s &&
               p.downstream[c] != kNowhere;
    };
    bool any = false;
    for (const uint32_t c : around_[cell])
        any = any || (c != kNoCell && carries(c));
    if (any) {
        Vec3 bends;
        double wave = 0.8 * spacing_km_, swing = 0.10 * spacing_km_;
        for (uint64_t o = 0; o < 7 && wave > 4.0 * spacing_km; ++o) {
            const Vec3 q = point * (radius / wave);
            bends = bends + Vec3{octave_noise(seed, Stage::river_course, 3 * o, q),
                                 octave_noise(seed, Stage::river_course, 3 * o + 1, q),
                                 octave_noise(seed, Stage::river_course, 3 * o + 2, q)} *
                                (swing / radius);
            wave *= 0.5;
            // On flat land rivers wind; between mountains they have to go straight.
            swing *= o == 1 ? 0.5 + 0.35 * 150.0 / (rough + 50.0) : 0.5;
        }
        const Vec3 here = point + bends;
        double nearest = 1.0e9;
        const auto follow = [&](uint32_t c, uint32_t from) {
            const uint32_t to = p.downstream[c];
            const Vec3 middle = vec(center_[c]);
            const bool mouth = p.surface[to] == static_cast<uint8_t>(Surface::ocean);
            const auto level = [&](uint32_t i) {
                return std::max(0.0, static_cast<double>(p.water_level_m[i]));
            };
            const Vec3 a = from == kNoCell ? middle : (vec(center_[from]) + middle) * 0.5;
            const Vec3 b = mouth ? vec(center_[to]) : (vec(center_[to]) + middle) * 0.5;
            const double level_a = from == kNoCell ? level(c) : 0.5 * (level(from) + level(c));
            const double level_b = mouth ? 0.0 : 0.5 * (level(to) + level(c));
            const double flow_b = static_cast<double>(p.discharge_m3s[c]);
            const double flow_a =
                from == kNoCell ? kSmallestRiverM3s : static_cast<double>(p.discharge_m3s[from]);
            const auto along = [](const auto& from_a, const auto& over, const auto& to_b,
                                  double t) {
                return from_a * ((1.0 - t) * (1.0 - t)) + over * (2.0 * t * (1.0 - t)) +
                       to_b * (t * t);
            };
            Vec3 start = a;
            double best_square = 1.0e9, best_t = 0.0;
            for (int k = 1; k <= kRiverPieces; ++k) {
                const Vec3 end = along(a, middle, b, static_cast<double>(k) / kRiverPieces);
                const Vec3 line = end - start;
                const double part = std::clamp(
                    dot(here - start, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
                // Seen from above: up and down do not count.
                const Vec3 straight = here - (start + line * part);
                const Vec3 gap = straight - point * dot(straight, point);
                if (dot(gap, gap) < best_square) {
                    best_square = dot(gap, gap);
                    best_t = (k - 1 + part) / kRiverPieces;
                }
                start = end;
            }
            const double distance = radius * std::sqrt(best_square);
            const double flow = flow_a + (flow_b - flow_a) * best_t;
            const double width = river_width_km(flow);
            // Bigger rivers have wider floors; steep land leaves them no room.
            const double floor_km =
                std::min(0.12 * spacing_km_, width * 4.0 * 150.0 / (rough + 50.0));
            const double sides_km =
                std::min(0.27 * spacing_km_, 1.0 + 0.9 * std::pow(flow, 0.25)) + floor_km;
            const double inside = 1.0 - smooth((distance - floor_km) / sides_km);
            if (inside > 0.0) {
                valley = std::max(valley, inside);
                const double w = inside * inside;
                bed_weight += w;
                river_level += w * along(level_a, level(c), level_b, best_t);
            }
            if (distance - 0.5 * width < nearest) {
                nearest = distance - 0.5 * width;
                out.river_distance_km = distance;
                out.river_width_km = width;
                out.river_discharge_m3s = flow;
                out.river_low_flow = static_cast<double>(p.low_flow_m3s[c]) / flow_b;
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
            bool spring = true;
            for (const uint32_t from : around_[c]) {
                if (from != kNoCell && from != c && p.downstream[from] == c && carries(from)) {
                    follow(c, from);
                    spring = false;
                }
            }
            if (spring)
                follow(c, kNoCell);
        }
        if (bed_weight > 0.0)
            river_level /= bed_weight;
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
    // A river ends where the sea floor begins to fall away.
    if (open > 0.0)
        valley *= std::clamp(1.0 + height / 60.0, 0.0, 1.0);
    if (valley > 0.0)
        height += (river_level + 1.0 - height) * valley;
    slope = slope * (1.0 - valley);

    shaped.streams.relief_m = kRidgeToValley * kPart * rough;
    shaped.streams.above_m = height - lowest;
    if (bed_weight > 0.0)
        shaped.streams.above_m = std::min(shaped.streams.above_m, height - river_level);
    // Small valleys, the widest first: each cuts the ground that the next ones see.
    const Streams::Ground ground = [this](const Vec3& at, std::size_t level, uint32_t near) {
        return shape(at, streams_->levels()[level].apart_km, near, level).streams;
    };
    for (std::size_t l = 0; l < stream_levels; ++l) {
        const StreamLevel& level = streams_->levels()[l];
        // The points of the next level need every level above them whole.
        const bool for_points = stream_levels < streams_->levels().size();
        const double shown =
            for_points ? 1.0 : std::clamp(level.apart_km / (kFade * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        Vec3 here = point;
        double wave = 0.8 * level.apart_km, swing = kStreamBends * level.apart_km;
        // Streams wind at every size; ravines run straighter down their slopes.
        const uint64_t sizes = l < 4 ? 5 - l : 1;
        for (uint64_t o = 0; o < sizes && (o == 0 || wave > 4.0 * spacing_km); ++o) {
            const Vec3 q = point * (radius / wave);
            const uint64_t field = 3 * (8 * l + o);
            here = here + Vec3{octave_noise(seed, Stage::stream_bends, field, q),
                               octave_noise(seed, Stage::stream_bends, field + 1, q),
                               octave_noise(seed, Stage::stream_bends, field + 2, q)} *
                              (swing / radius);
            wave *= 0.5;
            swing *= 0.5;
        }
        double inside = 0.0, sum = 0.0, bed = 0.0, nearest = 1.0e9;
        Vec3 beside;
        for (const Stretch& s : streams_->near(point, l, cell, ground)) {
            const Vec3 line = s.to - s.from;
            const double part =
                std::clamp(dot(here - s.from, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            const Vec3 straight = here - (s.from + line * part);
            const Vec3 gap = straight - point * dot(straight, point);
            const double distance = radius * length(gap);
            if (distance < nearest) {
                nearest = distance;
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
            const double in = 1.0 - distance / level.reach_km;
            if (in <= 0.0)
                continue;
            inside = std::max(inside, in);
            sum += in * in;
            bed += in * in * (s.from_m + (s.to_m - s.from_m) * part);
        }
        shaped.streams.stream_km = nearest;
        shaped.streams.by_stream = nearest < 1.0e9;
        shaped.streams.stream = point - beside;
        if (inside <= 0.0)
            continue;
        const double lower = bed / sum - height;
        if (lower >= 0.0) {
            shaped.streams.above_m = std::min(shaped.streams.above_m, 0.0);
            continue;
        }
        const double cut = shown * inside * std::sqrt(inside);
        height += cut * lower;
        shaped.streams.above_m =
            std::min(shaped.streams.above_m + cut * lower, (cut - 1.0) * lower);
        const double steeper = -1.5 * shown * std::sqrt(inside) * lower * radius / level.reach_km;
        slope = slope * (1.0 - cut) + normalized(beside) * steeper;
    }

    out.elevation_m = height;
    out.slope = length(slope - point * dot(slope, point)) / (radius * 1000.0);
    const double sink = 1.0 - open;
    // Only ground beside the ocean can be under it. Farther in, low ground stays
    // dry; the limit sinks gradually so that it draws no line of its own.
    if (open > 0.0 && height < -4000.0 * sink * sink) {
        out.water = Water::sea;
        out.water_level_m = 0.0;
    } else if (lake > 0.0) {
        const double shore = 1.0 - lake / weight;
        const double level = lake_level / lake;
        if (height < level - 1500.0 * shore * shore) {
            out.water = Water::lake;
            out.water_level_m = level;
        }
    }
    if (out.water == Water::none && out.river_discharge_m3s > 0.0) {
        const double half = 0.5 * out.river_width_km;
        const double inside = 1.0 - out.river_distance_km / half;
        if (inside > 0.0) {
            out.water = Water::river;
            out.water_level_m = std::min(height, river_level);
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
