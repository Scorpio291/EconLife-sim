#include "craters.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "random.h"
#include "stages.h"
#include "streams.h"
#include "worldgen/terrain.h"

namespace worldgen {

namespace {

// Collins, Melosh and Marcus 2005, "Earth Impact Effects Program". Units are SI unless named.
constexpr double kAirDensity = 1.0, kAirScaleM = 8000.0;
constexpr double kDrag = 2.0;
constexpr double kSpreads = 7.0;  // a broken body bursts at this many times its width
constexpr double kSeaDensity = 1030.0;
constexpr double kSeaDrag = 1.0;  // about that of a ball faster than sound
constexpr double kGroundDensity = 2500.0;
constexpr double kEarthGravity = 9.81;
constexpr double kEarthRadiusKm = 6371.0;
// Somewhere on Earth a body of this energy falls once in 109 E^0.78 years, E in megatonnes.
constexpr double kYears = 109.0, kYearsPower = 0.78;
constexpr double kMegatonneJ = 4.184e15;

// One in twenty is iron, as among the meteorites that are seen to fall.
constexpr double kIron = 0.05, kIronDensity = 7800.0, kStoneDensity = 3000.0;
// Their speed far from the planet, in m/s, which its pull adds to. Earth's mean is about 17 km/s
// in the air.
constexpr double kSlowest = 5000.0, kFastest = 20000.0;

// Walls of large craters have slid until they lie at about 20 degrees on average.
constexpr double kWallSlope = 0.36;
// The hill in the middle is about 0.22 of the crater wide at its foot (Pike 1985). Where it
// would stand too high it falls back into a ring, half as wide as the crater, from about this
// many times the width at which hills begin.
constexpr double kPeakWide = 0.22, kRingWide = 0.5, kRingsFrom = 8.0;

// Hergarten and Kenkmann 2019: land wears down by this share of its relief in a million years,
// the relief being that within squares of 10 km.
constexpr double kWearsTropics = 0.62, kWearsMild = 0.30, kWearsCold = 0.13;
constexpr double kSquareKm = 10.0;
// Mud on the floor of the deep sea and of the shallow seas on a continent's edge, m a Myr.
constexpr double kDeepMud = 3.0, kShelfMud = 20.0;
// Shallower than this, a crater no longer shows.
constexpr double kShowsM = 10.0;
// A scaleback for speed: smaller ones are left out, and weaker bodies burst in the air.
constexpr double kSmallestKm = 0.3, kSmallestMt = 0.5;
constexpr double kLargestMt = 1.0e10;  // more than any since the planets were made
constexpr double kOldestMyr = 4000.0;

// Rivers bring the sea some 19 billion tonnes of mud in 40,000 km3 of water a year; settled, a
// cubic metre of it weighs 1.6 tonnes. So much mud is in water, by volume.
constexpr double kMudInWater = 19.0e12 / 40.0e12 / 1600.0;

// Rivers that have cut this deep since drain a crater.
constexpr float kDrainsM = 50.0F;

double wears(ClimateZone zone) {
    switch (zone) {
        case ClimateZone::rainforest:
        case ClimateZone::monsoon_forest:
        case ClimateZone::savanna:
            return kWearsTropics;
        case ClimateZone::continental:
        case ClimateZone::subarctic:
        case ClimateZone::tundra:
        case ClimateZone::ice:
            return kWearsCold;
        default:
            return kWearsMild;
    }
}

// Of a crater's own relief, what lies within one of those squares.
double within_square(double across_km) {
    return std::min(1.0, kSquareKm / across_km);
}

}  // namespace

Arrival through_the_air(const Impactor& body, double gravity_ms2, double sea_m, double air_bar) {
    const double ground_air = kAirDensity * air_bar;
    const double scale = kAirScaleM * kEarthGravity / gravity_ms2;
    const double strength = std::pow(10.0, 2.107 + 0.0624 * std::sqrt(body.density));
    const double slows = 3.0 * kDrag * ground_air * scale / (4.0 * body.density * body.sine);
    Arrival out{body.speed_ms * std::exp(-slows / body.size_m), body.size_m};
    const double holds = 4.07 * kDrag * scale * strength /
                         (body.density * body.size_m * body.speed_ms * body.speed_ms * body.sine);
    const double breaks_m =
        holds < 1.0 ? -scale * (std::log(strength / (ground_air * body.speed_ms * body.speed_ms)) +
                                1.308 - 0.314 * holds - 1.303 * std::sqrt(1.0 - holds))
                    : 0.0;
    if (breaks_m > 0.0) {
        // Broken up, it is pressed flat and wide, which slows it all the more.
        const double air = ground_air * std::exp(-breaks_m / scale);
        const double spread = body.size_m * body.sine * std::sqrt(body.density / (kDrag * air));
        const double bursts_m =
            breaks_m -
            2.0 * scale *
                std::log(1.0 + spread / (2.0 * scale) * std::sqrt(kSpreads * kSpreads - 1.0));
        if (bursts_m > 0.0)
            return {};
        const auto wide = [&](double height) {
            const double w =
                2.0 * scale / spread * (std::exp((breaks_m - height) / (2.0 * scale)) - 1.0);
            return body.size_m * std::sqrt(1.0 + w * w);
        };
        constexpr int kParts = 32;
        double met = 0.0;
        for (int k = 0; k < kParts; ++k) {
            const double z = breaks_m * (k + 0.5) / kParts;
            met += breaks_m / kParts * ground_air * std::exp(-z / scale) * wide(z) * wide(z);
        }
        out.speed_ms =
            body.speed_ms * std::exp(-slows / body.size_m * air / ground_air) *
            std::exp(-0.75 * kDrag * met / (body.density * std::pow(body.size_m, 3.0) * body.sine));
    }
    out.speed_ms *=
        std::exp(-0.75 * kSeaDrag * kSeaDensity * sea_m / (body.density * body.size_m * body.sine));
    return out;
}

double complex_from_km(double gravity_ms2) {
    return 3.2 * kEarthGravity / gravity_ms2;
}

Hole hole_of(const Arrival& body, double density, double sine, double gravity_ms2) {
    Hole out;
    if (body.speed_ms <= 0.0)
        return out;
    const double first = 1.161e-3 * std::cbrt(density / kGroundDensity) *
                         std::pow(body.size_m, 0.78) * std::pow(body.speed_ms, 0.44) *
                         std::pow(gravity_ms2, -0.22) * std::cbrt(sine);
    const double slides = complex_from_km(gravity_ms2);
    double across = 1.25 * first;
    const bool simple = across < slides;
    if (!simple)
        across = std::max(slides, 1.17 * std::pow(first, 1.13) / std::pow(slides, 0.13));
    const double rim = 0.07 * std::pow(first, 4.0) / std::pow(across, 3.0);
    double depth = 0.0;
    if (simple) {
        // Broken rock slides back and fills the bottom.
        const double bowl = first / (2.0 * std::sqrt(2.0)) + rim;
        depth = bowl - 2.8 * 0.032 * across * bowl / (first / (2.0 * std::sqrt(2.0)));
    } else {
        // The Moon's are as deep as 1.044 D^0.301 (Pike 1977), Earth's as 0.294 D^0.301: what
        // pulls six times harder leaves them 3.6 times shallower.
        depth = 0.294 * std::pow(across, 0.301) * std::pow(kEarthGravity / gravity_ms2, 0.70);
    }
    out.across_km = across;
    out.depth_m = 1000.0 * depth;
    out.rim_m = 1000.0 * std::min(rim, depth);
    return out;
}

Lift lift_of(const Hole& hole, double off_km, double gravity_ms2, double hills) {
    const double radius = 0.5 * hole.across_km;
    const double x = off_km / radius;
    if (x >= 1.0) {
        const double h = hole.rim_m / (x * x * x);
        return {h, -3.0 * h / off_km};
    }
    const double slides = complex_from_km(gravity_ms2);
    Lift out;
    out.height_m = hole.rim_m - hole.depth_m;
    double floor = 0.0;
    if (hole.across_km >= slides)
        floor = std::max(0.0, 1.0 - hole.depth_m / 1000.0 / (kWallSlope * radius));
    if (x > floor) {
        const double up = (x - floor) / (1.0 - floor);
        out.height_m += hole.depth_m * up * up;
        out.rise_m_km += 2.0 * hole.depth_m * up / ((1.0 - floor) * radius);
    }
    if (hole.across_km >= slides) {
        // The middle grows with the crater until it stands about as high as the land around.
        const double grown = 1.0 - std::exp(1.0 - hole.across_km / slides);
        const double high = hills * grown * (hole.depth_m - hole.rim_m);
        const double ring = kRingWide * std::max(0.0, 1.0 - kRingsFrom * slides / hole.across_km);
        const double wide = kPeakWide * (ring > 0.0 ? 0.5 : 1.0);
        const double from = (x - ring) / wide;
        // Half as high as a hill once it has become a ring, which holds more rock.
        const double top = high * (ring > 0.0 ? 0.5 : 1.0) * std::exp(-4.0 * from * from);
        out.height_m += top;
        out.rise_m_km -= 8.0 * from / (wide * radius) * top;
    }
    return out;
}

double reach_km(const Hole& hole) {
    return 0.5 * hole.across_km * std::max(1.0, std::cbrt(hole.rim_m));
}

void strike(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    PhysicalLayer& p = atlas.physical;
    const std::size_t n = grid.size();
    const uint64_t seed = spec.seed;
    const double gravity = spec.planet.surface_gravity_ms2;
    p.crater_m.assign(n, 0.0F);
    CraterLayer& out = atlas.craters;
    out = {};
    if (spec.planet.impact_rate <= 0.0)
        return;

    // How the land around wears down: relief within squares of 10 km, from that between cells.
    std::vector<double> around(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        double square = 0.0;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            square += std::pow(static_cast<double>(p.elevation_m[grid.neighbor[e]]) -
                                   static_cast<double>(p.elevation_m[i]),
                               2.0);
        around[i] = std::sqrt(square / (grid.first_neighbor[i + 1] - grid.first_neighbor[i])) *
                    std::pow(kSquareKm / grid.spacing_km, kWideHills);
    }

    // More fall on a large planet, and its pull draws in those that would have passed by.
    const double escape = std::sqrt(2.0 * gravity * spec.planet.radius_km * 1000.0);
    const double earth_escape = std::sqrt(2.0 * kEarthGravity * kEarthRadiusKm * 1000.0);
    const auto drawn = [](double v) {
        return 1.0 + v * v / (kSlowest * kFastest);  // the mean over all speeds between them
    };
    const double rate = spec.planet.impact_rate *
                        std::pow(spec.planet.radius_km / kEarthRadiusKm, 2.0) * drawn(escape) /
                        drawn(earth_escape);
    const auto myr_between = [&](double mt) {
        return kYears * std::pow(mt, kYearsPower) / rate / 1.0e6;
    };
    uint64_t bin = 0;
    for (double mt = kSmallestMt; mt < kLargestMt; mt *= 2.0, ++bin) {
        // The longest that any of this size could show: iron, straight down, on cold flat land.
        const double slowest = std::hypot(escape, kSlowest);
        const Arrival most{slowest, std::cbrt(12.0 * 2.0 * mt * kMegatonneJ /
                                              (slowest * slowest * kPi * kIronDensity))};
        const Hole widest = hole_of(most, kIronDensity, 1.0, gravity);
        if (widest.across_km < kSmallestKm)
            continue;
        // Mud buries those in the sea, and the slowest where it is deep.
        const double shows = std::log(std::max(1.0, widest.depth_m / kShowsM));
        const double oldest = std::min(
            kOldestMyr, shows * std::max(1.0 / (kWearsCold * within_square(widest.across_km)),
                                         widest.depth_m / kDeepMud));
        const double each = 1.0 / (1.0 / myr_between(mt) -
                                   1.0 / myr_between(2.0 * mt));  // Myr from one to the next
        double age = 0.0;
        for (uint64_t k = 0;; ++k) {
            const uint64_t id = (bin << 40) + k;
            const auto draw = [&](uint64_t what) {
                return random_unit(seed, Stage::craters, id, what);
            };
            age -= each * std::log(1.0 - draw(0));
            if (age > oldest)
                break;
            // As many fall with more than an energy as its power -0.78.
            const double low = std::pow(2.0, -kYearsPower);
            const double energy =
                mt * std::pow(1.0 - draw(1) * (1.0 - low), -1.0 / kYearsPower) * kMegatonneJ;
            const bool iron = draw(2) < kIron;
            Impactor body;
            body.density = iron ? kIronDensity : kStoneDensity;
            body.speed_ms = std::hypot(escape, kSlowest + (kFastest - kSlowest) * draw(3));
            // Of a stream from any one side, most hit at 45 degrees.
            body.sine = std::max(0.05, std::sqrt(draw(4)));
            body.size_m =
                std::cbrt(12.0 * energy / (body.speed_ms * body.speed_ms * kPi * body.density));
            const Vec3 place = random_direction(seed, Stage::craters, id);
            const double lat = std::asin(std::clamp(place.z, -1.0, 1.0)) * 180.0 / kPi;
            const double lng = std::atan2(place.y, place.x) * 180.0 / kPi;
            const uint32_t c = find_cell(p.cell, cell_at(lat, lng, spec.base_resolution));
            const auto height = static_cast<double>(p.elevation_m[c]);
            const bool ocean = p.surface[c] == static_cast<uint8_t>(Surface::ocean);
            const double sea = ocean ? std::max(0.0, -height) : 0.0;
            const bool deep = p.crust[c] == static_cast<uint8_t>(CrustType::oceanic);
            if (deep && age > static_cast<double>(p.ocean_crust_age_myr[c]))
                continue;  // that floor had not been made
            const Hole hole = hole_of(through_the_air(body, gravity, sea, spec.planet.air_bar),
                                      body.density, body.sine, gravity);
            if (hole.across_km < kSmallestKm)
                continue;
            double left = 0.0;
            if (ocean) {
                left = std::exp(-(deep ? kDeepMud : kShelfMud) * age / hole.depth_m);
            } else {
                const double relief = hole.depth_m * within_square(hole.across_km) + around[c];
                left = std::exp(-wears(static_cast<ClimateZone>(p.climate_zone[c])) * age * relief /
                                hole.depth_m);
            }
            if (left * hole.depth_m < kShowsM)
                continue;
            out.cell.push_back(c);
            out.latitude_deg.push_back(lat);
            out.longitude_deg.push_back(lng);
            out.across_km.push_back(static_cast<float>(hole.across_km));
            out.depth_m.push_back(static_cast<float>(hole.depth_m));
            out.rim_m.push_back(static_cast<float>(hole.rim_m));
            out.left.push_back(static_cast<float>(left));
            out.age_myr.push_back(static_cast<float>(age));
            out.impactor_m.push_back(static_cast<float>(body.size_m));
            out.iron.push_back(iron ? 1 : 0);
            out.mud_m.push_back(-std::numeric_limits<float>::infinity());
            out.water_m.push_back(-std::numeric_limits<float>::infinity());
        }
    }

    // A later and larger one has wiped out those that lay where it fell.
    std::vector<Vec3> middle(out.size());
    std::vector<uint32_t> by_size(out.size());
    for (std::size_t k = 0; k < out.size(); ++k) {
        const double lat = out.latitude_deg[k] * kPi / 180.0;
        const double lng = out.longitude_deg[k] * kPi / 180.0;
        middle[k] = {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
        by_size[k] = static_cast<uint32_t>(k);
    }
    std::stable_sort(by_size.begin(), by_size.end(),
                     [&](uint32_t a, uint32_t b) { return out.across_km[a] > out.across_km[b]; });
    std::vector<uint8_t> gone(out.size(), 0);
    for (std::size_t a = 0; a < by_size.size(); ++a) {
        const uint32_t k = by_size[a];
        for (std::size_t b = 0; b < a && gone[k] == 0; ++b) {
            const uint32_t over = by_size[b];
            const double far = grid.radius_km * length(middle[k] - middle[over]);
            gone[k] = out.age_myr[over] < out.age_myr[k] &&
                              far < 0.5 * static_cast<double>(out.across_km[over])
                          ? 1
                          : 0;
        }
    }
    const auto keep = [&](auto& column) {
        std::size_t to = 0;
        for (std::size_t k = 0; k < column.size(); ++k)
            if (gone[k] == 0)
                column[to++] = column[k];
        column.resize(to);
    };
    keep(out.cell);
    keep(out.latitude_deg);
    keep(out.longitude_deg);
    keep(out.across_km);
    keep(out.depth_m);
    keep(out.rim_m);
    keep(out.left);
    keep(out.age_myr);
    keep(out.impactor_m);
    keep(out.iron);
    keep(out.mud_m);
    keep(out.water_m);
    keep(middle);

    // Large ones change the height of whole cells, and with it where rivers run.
    for (std::size_t k = 0; k < out.size(); ++k) {
        const Hole hole{static_cast<double>(out.across_km[k]), static_cast<double>(out.depth_m[k]),
                        static_cast<double>(out.rim_m[k])};
        if (hole.across_km < kSteersRivers * grid.spacing_km)
            continue;
        const double reach = reach_km(hole) + grid.spacing_km;
        std::vector<uint32_t> near{out.cell[k]};
        std::vector<uint8_t> seen(n, 0);
        seen[out.cell[k]] = 1;
        for (std::size_t j = 0; j < near.size(); ++j) {
            const uint32_t c = near[j];
            // The mean over the cell, from points spread evenly over a disc of its size.
            constexpr int kPoints = 64;
            const Vec3 east = normalized(cross({0.0, 0.0, 1.0}, grid.center[c]));
            const Vec3 north = cross(grid.center[c], east);
            const double disc = std::sqrt(grid.area_km2[c] / kPi) / grid.radius_km;
            double sum = 0.0;
            for (int q = 0; q < kPoints; ++q) {
                const double r = disc * std::sqrt((q + 0.5) / kPoints);
                const double turn = q * kPi * (3.0 - std::sqrt(5.0));
                const Vec3 at = normalized(grid.center[c] + east * (r * std::cos(turn)) +
                                           north * (r * std::sin(turn)));
                sum += lift_of(hole, grid.radius_km * length(at - middle[k]), gravity).height_m;
            }
            p.crater_m[c] += static_cast<float>(sum / kPoints * static_cast<double>(out.left[k]));
            for (uint32_t e = grid.first_neighbor[c]; e < grid.first_neighbor[c + 1]; ++e) {
                const uint32_t b = grid.neighbor[e];
                if (seen[b] == 0 && grid.radius_km * length(grid.center[b] - middle[k]) < reach) {
                    seen[b] = 1;
                    near.push_back(b);
                }
            }
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (p.crater_m[i] == 0.0F)
            continue;
        p.elevation_m[i] += p.crater_m[i];
        // A hole in the land is no arm of the sea, and a rim can rise above shallow water.
        const bool under = p.elevation_m[i] < 0.0F;
        if (p.surface[i] != static_cast<uint8_t>(Surface::ocean) || !under)
            p.surface[i] = static_cast<uint8_t>(under ? Surface::basin : Surface::land);
    }
}

void fill_craters(const Grid& grid, const Climate& climate, WorldAtlas& atlas) {
    CraterLayer& all = atlas.craters;
    const PhysicalLayer& p = atlas.physical;
    const double gravity = atlas.spec.planet.surface_gravity_ms2;
    constexpr float kNone = -std::numeric_limits<float>::infinity();
    std::vector<float> mud(all.size(), kNone), water(all.size(), kNone);
    const Terrain terrain(atlas);
    for (std::size_t k = 0; k < all.size(); ++k) {
        const uint32_t c = all.cell[k];
        // Cells know the water of those that are larger than they are.
        if (p.surface[c] == static_cast<uint8_t>(Surface::ocean) ||
            static_cast<double>(all.across_km[k]) >= kSteersRivers * grid.spacing_km)
            continue;
        const Hole hole{static_cast<double>(all.across_km[k]), static_cast<double>(all.depth_m[k]),
                        static_cast<double>(all.rim_m[k])};
        const auto left = static_cast<double>(all.left[k]);
        const double radius = 0.5 * hole.across_km;
        const double lat = all.latitude_deg[k] * kPi / 180.0;
        const double lng = all.longitude_deg[k] * kPi / 180.0;
        const Vec3 middle{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        const GroundPoint land = terrain.without_streams(middle, hole.across_km, c);
        if (land.river_discharge_m3s > 0.0 && land.river_distance_km < radius) {
            // A river runs in, brings mud and leaves over the rim, which it cuts down.
            const double brings_km3 = kMudInWater * land.river_discharge_m3s * 3.156e7 * 1.0e-9 *
                                      static_cast<double>(all.age_myr[k]) * 1.0e6;
            const auto holds = [&](double level) {
                constexpr int kRings = 64;
                double km3 = 0.0;
                for (int q = 0; q < kRings; ++q) {
                    const double r = radius * (q + 0.5) / kRings;
                    km3 += 2.0 * kPi * r * radius / kRings * 1.0e-3 *
                           std::max(0.0, level - left * lift_of(hole, r, gravity).height_m);
                }
                return km3;
            };
            double low = left * (hole.rim_m - hole.depth_m), high = 0.0;
            if (holds(high) > brings_km3) {
                for (int q = 0; q < 30; ++q) {
                    const double half = 0.5 * (low + high);
                    (holds(half) > brings_km3 ? high : low) = half;
                }
                if (p.gorge_depth_m[land.cell] < kDrainsM)
                    water[k] = 0.0F;
            }
            mud[k] = static_cast<float>(high);
            continue;
        }
        // Otherwise the rim keeps out the water of the land around. What falls inside runs to the
        // middle and dries from the lake, which grows until the two are even or it spills.
        double runs = 0.0, dries = 0.0;
        for (std::size_t m = 0; m < climate.rain.size(); ++m) {
            runs += static_cast<double>(climate.runoff[m][c]);
            dries +=
                static_cast<double>(climate.thirst[m][c]) - static_cast<double>(climate.rain[m][c]);
        }
        if (runs <= 0.0)
            continue;
        const double share = dries > 0.0 ? runs / (runs + dries) : 1.0;  // of the crater's area
        // What spills has soon cut through the loose rim, down to the land outside.
        const double level =
            std::min(0.0, lift_of(hole, radius * std::sqrt(share), gravity).height_m);
        water[k] = static_cast<float>(level * left);
    }
    all.mud_m = mud;
    all.water_m = water;
}

}  // namespace worldgen
