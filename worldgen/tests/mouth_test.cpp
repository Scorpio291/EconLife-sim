// Where rivers come to the sea and to lakes.

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "deltas.h"
#include "made.h"
#include "random.h"
#include "vec3.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

WorldAtlas planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return made(spec);
}

bool sea(const PhysicalLayer& p, uint32_t cell) {
    return p.surface[cell] == static_cast<uint8_t>(Surface::ocean);
}

// The largest river into every cell.
std::vector<uint32_t> largest_into(const PhysicalLayer& p) {
    std::vector<uint32_t> out(p.cell.size(), kNowhere);
    for (uint32_t c = 0; c < p.cell.size(); ++c) {
        const uint32_t to = p.downstream[c];
        if (to != kNowhere && p.discharge_m3s[c] > 2.0F &&
            (out[to] == kNowhere || p.discharge_m3s[c] > p.discharge_m3s[out[to]]))
            out[to] = c;
    }
    return out;
}

// A coast with a pond behind it, and a bay that the river comes to.
double bay_m(double x_km, double y_km) {
    if (std::hypot(x_km + 12.0, y_km - 14.0) < 5.0)
        return -3.0;  // the pond
    if (x_km < 0.0 || (x_km < 15.0 && std::abs(y_km) > 6.0))
        return 8.0;
    return -4.0 - 0.3 * x_km;
}

DeltaInput into_bay(uint64_t seed) {
    DeltaInput in;
    in.flow_m3s = 5000.0;
    in.load_km3_a_year = 0.02;
    in.years = 7000.0;
    in.seed = seed;
    in.ground_m = bay_m;
    return in;
}

// Whether two pieces of channel cross each other, other than at their ends.
bool cross_over(const DeltaChannel& a, const DeltaChannel& b) {
    const auto side = [](const DeltaChannel& c, double x, double y) {
        return (c.x_km[1] - c.x_km[0]) * (y - c.y_km[0]) -
               (c.y_km[1] - c.y_km[0]) * (x - c.x_km[0]);
    };
    return side(a, b.x_km[0], b.y_km[0]) * side(a, b.x_km[1], b.y_km[1]) < -1.0e-9 &&
           side(b, a.x_km[0], a.y_km[0]) * side(b, a.x_km[1], a.y_km[1]) < -1.0e-9;
}

}  // namespace

TEST_CASE("a river fills its bay and not a pond beside it", "[worldgen][mouths]") {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const DeltaShape d = grow_delta(into_bay(seed));
        REQUIRE(d.channels.size() > 3);
        double farthest = 0.0;
        for (const DeltaChannel& c : d.channels) {
            farthest = std::max(farthest, c.x_km[1]);
            CAPTURE(c.x_km[1], c.y_km[1]);
            CHECK(std::hypot(c.x_km[1] + 12.0, c.y_km[1] - 14.0) > 4.0);
        }
        CHECK(farthest > 5.0);
    }
}

TEST_CASE("channels of a delta do not cross, and each goes on from another", "[worldgen][mouths]") {
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const DeltaShape d = grow_delta(into_bay(seed));
        for (const DeltaChannel& c : d.channels) {
            CHECK(c.level_m[1] <= c.level_m[0]);
            bool from_another = false;
            for (const DeltaChannel& other : d.channels) {
                CHECK_FALSE(cross_over(c, other));
                if (other.x_km[1] == c.x_km[0] && other.y_km[1] == c.y_km[0]) {
                    from_another = true;
                    CHECK(other.level_m[1] == c.level_m[0]);
                }
            }
            if (!from_another) {  // at the head of the delta
                CHECK(c.x_km[0] == d.channels[0].x_km[0]);
                CHECK(c.y_km[0] == d.channels[0].y_km[0]);
            }
        }
    }
}

TEST_CASE("water that joins a channel of a delta runs on to the sea", "[worldgen][mouths]") {
    DeltaShape d = grow_delta(into_bay(1));
    const auto at_sea = [&] {
        double sum = 0.0;
        for (const DeltaChannel& c : d.channels) {
            const bool on =
                std::any_of(d.channels.begin(), d.channels.end(), [&](const DeltaChannel& o) {
                    return o.x_km[0] == c.x_km[1] && o.y_km[0] == c.y_km[1];
                });
            sum += on ? 0.0 : c.flow_m3s;
        }
        return sum;
    };
    const double before = at_sea();
    const std::vector<DeltaChannel> was = d.channels;
    const DeltaChannel& first = was[0];
    pour(d.channels, first.x_km[1], first.y_km[1], 700.0);
    CHECK(std::abs(at_sea() - before - 700.0) < 1.0e-6 * before);
    CHECK(d.channels[0].flow_m3s == first.flow_m3s);
    for (std::size_t k = 0; k < was.size(); ++k)
        CHECK(d.channels[k].flow_m3s >= was[k].flow_m3s);
}

TEST_CASE("rivers come down to the water they meet, without a step", "[worldgen][mouths]") {
    const WorldAtlas atlas = planet(9);
    const PhysicalLayer& p = atlas.physical;
    const Terrain terrain(atlas);
    const DeltaLayer& d = atlas.deltas;
    const std::vector<uint32_t> largest = largest_into(p);
    int ended = 0, in_lakes = 0, seen = 0, wet = 0, rising = 0;
    double lowest_m = 0.0, rises_m = 0.0;
    for (uint32_t c = 0; c < atlas.cell_count(); ++c) {
        if (p.river_ends[c] >= 1.0F || p.river_ends[c] <= 0.1F || sea(p, c) ||
            p.discharge_m3s[c] < 20.0F)
            continue;
        ++ended;
        in_lakes += p.through_lake[c];
        const auto ends = static_cast<double>(p.river_ends[c]);
        // A river ends as high as its lake stands, or where a delta in that lake begins.
        if (p.through_lake[c] != 0 && p.water_level_m[c] > p.elevation_m[c]) {
            const float level = p.water_level_m[c];
            float highest = level;
            for (std::size_t k = 0; k < d.size(); ++k) {
                if (std::abs(d.water_level_m[k] - level) > 1.0F)
                    continue;
                const std::size_t end =
                    k + 1 < d.size() ? d.first_channel[k + 1] : d.flow_m3s.size();
                for (std::size_t i = d.first_channel[k]; i < end; ++i)
                    highest = std::max(highest, level + d.from_level_m[i]);
            }
            CHECK(p.river_meets_m[c] > level - 1.0F);
            CHECK(p.river_meets_m[c] < highest + 1.0F);
        }
        double before = 0.0, rises = 0.0;
        for (int k = 0; k < 12; ++k) {
            // The last tenth of the way, down to just above its end.
            const double t = ends - 0.1 + 0.0083 * k;
            const Vec3 at =
                terrain.off_course_map(normalized(terrain.river_course(c, largest[c], t)), 0.05);
            const GroundPoint g = terrain.at_direction(at.x, at.y, at.z, 0.05, c);
            ++seen;
            if (g.water == Water::none)
                continue;
            ++wet;
            lowest_m = std::min(lowest_m, g.water_level_m);
            if (before != 0.0)
                rises = std::max(rises, g.water_level_m - before);
            before = g.water_level_m;
        }
        rising += rises > 2.0 ? 1 : 0;
        rises_m = std::max(rises_m, rises);
    }
    CAPTURE(ended, in_lakes, seen, wet, rising, rises_m, lowest_m);
    CHECK(ended > 50);
    CHECK(in_lakes > 3);
    CHECK(wet > 0.9 * seen);
    // None lies below the sea that it runs to.
    CHECK(lowest_m >= 0.0);
    // Where a river falls to the coast within one cell, the hills that it crosses are finer than
    // what the atlas knows of its way, and some lie in hollows lower than its next reach.
    CHECK(rising * 20 < ended);
}

TEST_CASE("valleys that the sea has drowned lead rivers to open water", "[worldgen][mouths]") {
    const WorldAtlas atlas = planet(9);
    const PhysicalLayer& p = atlas.physical;
    const Terrain terrain(atlas);
    const auto middle = [&](uint32_t c) {
        const double lat = static_cast<double>(p.latitude_deg[c]) / 57.29578;
        const double lng = static_cast<double>(p.longitude_deg[c]) / 57.29578;
        return Vec3{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    };
    int valleys = 0, looked = 0, wet = 0;
    for (uint32_t c = 0; c < atlas.cell_count(); ++c) {
        if (p.drowned_to[c] == kNowhere)
            continue;
        ++valleys;
        CHECK(sea(p, c));
        CHECK(p.drowned_m3s[c] > 0.0F);
        // Its water is still in it where it comes to open sea.
        uint32_t at = c;
        std::size_t steps = 0;
        for (; p.drowned_to[at] != kNowhere && steps <= atlas.cell_count(); ++steps) {
            const uint32_t on = p.drowned_to[at];
            CHECK((p.drowned_to[on] == kNowhere || p.drowned_m3s[on] >= p.drowned_m3s[at]));
            at = on;
        }
        REQUIRE(steps <= atlas.cell_count());
        CHECK(sea(p, at));
        if (p.drowned_m3s[c] < 300.0F)
            continue;
        const Vec3 half = normalized(middle(c) + middle(p.drowned_to[c]));
        const Vec3 real = terrain.off_course_map(half, 0.2);
        const GroundPoint g = terrain.at_direction(real.x, real.y, real.z, 0.2, c);
        ++looked;
        // A delta may have filled it; then its river runs there.
        wet += g.elevation_m < 0.0 || g.river_discharge_m3s > 0.0 ? 1 : 0;
    }
    CAPTURE(valleys, looked, wet);
    CHECK(valleys > 100);
    CHECK(looked > 20);
    CHECK(wet * 20 >= looked * 19);
}

TEST_CASE("deltas grow into lakes too, over the level of their water", "[worldgen][mouths]") {
    int lakes = 0;
    for (const uint64_t seed : {uint64_t{3}, uint64_t{9}}) {
        const WorldAtlas atlas = planet(seed);
        const DeltaLayer& d = atlas.deltas;
        const Terrain terrain(atlas);
        for (std::size_t k = 0; k < d.size(); ++k) {
            if (d.water_level_m[k] <= 0.0F)
                continue;
            ++lakes;
            CAPTURE(seed, k, d.latitude_deg[k], d.longitude_deg[k], d.water_level_m[k]);
            CHECK(d.water_level_m[k] > atlas.physical.elevation_m[d.cell[k]] - 200.0F);
        }
    }
    CHECK(lakes > 0);
}

TEST_CASE("the shore of a wide lake is no lower than its water", "[worldgen][mouths]") {
    int shores = 0, low = 0;
    for (const uint64_t seed : {3u, 9u}) {
        const WorldAtlas atlas = planet(seed);
        const PhysicalLayer& p = atlas.physical;
        const Terrain terrain(atlas);
        const double step = 0.1 / atlas.spec.planet.radius_km;
        for (uint32_t c = 0; c < atlas.cell_count(); ++c) {
            if (sea(p, c) || p.water_level_m[c] <= p.elevation_m[c] + 5.0F)
                continue;
            const auto level = static_cast<double>(p.water_level_m[c]);
            const double lat = static_cast<double>(p.latitude_deg[c]) / 57.29578;
            const double lng = static_cast<double>(p.longitude_deg[c]) / 57.29578;
            const Vec3 at{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
            const Vec3 east = normalized(cross({0.0, 0.0, 1.0}, at)), north = cross(at, east);
            const GroundPoint middle = terrain.at_direction(at.x, at.y, at.z, 0.1, c);
            if (middle.water != Water::lake || std::abs(middle.water_level_m - level) > 1.0)
                continue;
            for (int q = 0; q < 8; ++q) {
                const double turn = q * 0.25 * 3.14159265;
                const Vec3 way = east * std::cos(turn) + north * std::sin(turn);
                uint32_t near = c;
                for (int s = 1; s < 1500; ++s) {
                    const Vec3 next = normalized(at + way * (step * s));
                    const GroundPoint g = terrain.at_direction(next.x, next.y, next.z, 0.1, near);
                    near = g.cell;
                    if (g.water != Water::lake) {
                        ++shores;
                        low += g.water == Water::none && g.elevation_m < level - 3.0 ? 1 : 0;
                        break;
                    }
                }
            }
        }
    }
    CAPTURE(shores, low);
    CHECK(shores > 100);
    CHECK(low * 20 <= shores);
}
