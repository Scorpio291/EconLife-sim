#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

#include "deltas.h"
#include "made.h"
#include "vec3.h"
#include "worldgen/generator.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

// A straight coast: land to the west, and a sea floor that falls half a metre a km.
double coast_m(double x_km, double) {
    return x_km < 0.0 ? 20.0 : -2.0 - 0.5 * x_km;
}

DeltaInput river(double waves_km3_a_year, uint64_t seed) {
    DeltaInput in;
    in.flow_m3s = 17000.0;
    in.load_km3_a_year = 0.1154;
    in.waves_km3_a_year = waves_km3_a_year;
    in.years = 7000.0;
    in.seed = seed;
    in.ground_m = coast_m;
    return in;
}

struct Measured {
    double area_km2 = 0.0, volume_km3 = 0.0, farthest_km = 0.0;
};

Measured measure(const DeltaShape& d) {
    Measured out;
    const double cell = d.spacing_km * d.spacing_km;
    for (int b = 0; b < d.tall; ++b) {
        for (int a = 0; a < d.wide; ++a) {
            const auto height = static_cast<double>(
                d.height_m[static_cast<std::size_t>(b) * static_cast<std::size_t>(d.wide) +
                           static_cast<std::size_t>(a)]);
            const double x = (a + d.left) * d.spacing_km;
            if (height <= 0.0 || x < 0.0)
                continue;
            out.area_km2 += cell;
            out.volume_km3 += cell * (0.7 - coast_m(x, 0.0)) / 1000.0;
            out.farthest_km = std::max(out.farthest_km, x);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("worldgen: a delta is made of what its river brings", "[worldgen]") {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const DeltaInput in = river(0.0, seed);
        const Measured m = measure(grow_delta(in));
        const double brought = in.load_km3_a_year * in.years;
        CAPTURE(m.volume_km3, brought, m.area_km2);
        // What is not in the plain yet lies before the mouths.
        REQUIRE(m.volume_km3 < 1.02 * brought);
        REQUIRE(m.volume_km3 > 0.85 * brought);
    }
}

TEST_CASE("worldgen: waves hold a delta back", "[worldgen]") {
    const double sand = 0.15 * river(0.0, 1).load_km3_a_year;
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const Measured calm = measure(grow_delta(river(0.0, seed)));
        const Measured rough = measure(grow_delta(river(6.0 * sand, seed)));
        CAPTURE(calm.area_km2, calm.farthest_km, rough.area_km2, rough.farthest_km);
        REQUIRE(rough.area_km2 < 0.8 * calm.area_km2);
        REQUIRE(rough.farthest_km < 0.8 * calm.farthest_km);
    }
    REQUIRE(grow_delta(river(20.0 * sand, 1)).channels.empty());
}

TEST_CASE("worldgen: the channels of a delta share its river and run down to the sea",
          "[worldgen]") {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const DeltaInput in = river(0.01, seed);
        const DeltaShape d = grow_delta(in);
        // What comes in and goes out at every place where pieces meet.
        std::map<std::pair<double, double>, double> gains;
        double most = 0.0;
        for (const DeltaChannel& c : d.channels) {
            REQUIRE(c.level_m[0] >= c.level_m[1]);
            gains[{c.x_km[0], c.y_km[0]}] -= c.flow_m3s;
            gains[{c.x_km[1], c.y_km[1]}] += c.flow_m3s;
            most = std::max(most, c.flow_m3s);
        }
        REQUIRE(most <= in.flow_m3s * 1.0001);
        double in_all = 0.0, out_all = 0.0;
        int mouths = 0;
        for (const auto& [place, gain] : gains) {
            if (gain < -1.0)
                in_all -= gain;
            if (gain > 1.0) {
                out_all += gain;
                ++mouths;
                // No branch ends on land: there is open water within two cells of its mouth.
                const int a = static_cast<int>(std::lround(place.first / d.spacing_km)) - d.left;
                const int b = static_cast<int>(std::lround(place.second / d.spacing_km)) - d.bottom;
                bool sea = false;
                for (int y = b - 2; y <= b + 2; ++y) {
                    for (int x = a - 2; x <= a + 2; ++x) {
                        const bool inside = x >= 0 && y >= 0 && x < d.wide && y < d.tall;
                        const auto at = static_cast<std::size_t>(y * d.wide + x);
                        const bool built = inside && d.height_m[at] > 0.0F;
                        sea = sea || (!built && in.ground_m((x + d.left) * d.spacing_km,
                                                            (y + d.bottom) * d.spacing_km) < 0.0);
                    }
                }
                REQUIRE(sea);
            }
        }
        CAPTURE(in_all, out_all, mouths);
        REQUIRE(std::abs(in_all - in.flow_m3s) < 0.01 * in.flow_m3s);
        REQUIRE(std::abs(out_all - in.flow_m3s) < 0.01 * in.flow_m3s);
        REQUIRE(mouths > 1);
    }
}

TEST_CASE("worldgen: the deltas of a planet are low land with rivers that reach the sea",
          "[worldgen]") {
    WorldSpec spec;
    spec.seed = 9;
    spec.base_resolution = 3;
    const WorldAtlas atlas = made(spec);
    const DeltaLayer& d = atlas.deltas;
    REQUIRE(d.size() > 20);
    const Terrain terrain(atlas);
    int plain = 0, dry = 0, water = 0, along = 0;
    for (std::size_t k = 0; k < d.size(); ++k) {
        CAPTURE(k, d.latitude_deg[k], d.longitude_deg[k]);
        REQUIRE(d.load_mt_a_year[k] > 0.0F);
        const double lat = d.latitude_deg[k] * kPi / 180.0, lng = d.longitude_deg[k] * kPi / 180.0;
        const double to = d.seaward_deg[k] * kPi / 180.0;
        const Vec3 origin{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng),
                         std::cos(lat)};
        const Vec3 east{-std::sin(lng), std::cos(lng), 0.0};
        const Vec3 ahead = north * std::cos(to) + east * std::sin(to);
        const Vec3 left = cross(origin, ahead);
        const auto look = [&](double x_km, double y_km) {
            const double x = x_km / spec.planet.radius_km, y = y_km / spec.planet.radius_km;
            const Vec3 point = terrain.off_course_map(
                origin * std::sqrt(1.0 - x * x - y * y) + ahead * x + left * y, 0.05);
            return terrain.at_direction(point.x, point.y, point.z, 0.05, d.cell[k]);
        };
        // In the middle of its land: cells with land all around.
        const int wide = d.wide[k], tall = d.tall[k];
        const auto height = [&](int a, int b) {
            return static_cast<double>(
                d.height_m[d.first_ground[k] + static_cast<std::size_t>(b * wide + a)]);
        };
        for (int b = 1; b + 1 < tall; b += 7) {
            for (int a = 1; a + 1 < wide; a += 7) {
                bool inside = true;
                for (int i = 0; i < 9; ++i)
                    inside = inside && height(a + i % 3 - 1, b + i / 3 - 1) > 0.0;
                if (!inside)
                    continue;
                const auto spacing = static_cast<double>(d.spacing_km[k]);
                const GroundPoint g = look((a + d.left[k]) * spacing, (b + d.bottom[k]) * spacing);
                ++plain;
                dry += g.water != Water::sea ? 1 : 0;
            }
        }
        const std::size_t last = k + 1 < d.size() ? d.first_channel[k + 1] : d.flow_m3s.size();
        for (std::size_t c = d.first_channel[k]; c < last; c += 17) {
            const GroundPoint g = look(0.5 * static_cast<double>(d.from_x_km[c] + d.to_x_km[c]),
                                       0.5 * static_cast<double>(d.from_y_km[c] + d.to_y_km[c]));
            ++along;
            water += g.water != Water::none ? 1 : 0;
        }
    }
    CAPTURE(plain, dry, along, water);
    REQUIRE(plain > 200);
    REQUIRE(dry == plain);
    REQUIRE(along > 200);
    REQUIRE(water >= 0.97 * along);
}
