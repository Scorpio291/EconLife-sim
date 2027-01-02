#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "made.h"
#include "meanders.h"
#include "streams.h"
#include "vec3.h"
#include "worldgen/generator.h"
#include "worldgen/terrain.h"

using namespace worldgen;

TEST_CASE("a river's bends grow until it cuts them off", "[worldgen][meanders]") {
    const MeanderLayer layer = grow_meanders(5);
    REQUIRE(layer.x == grow_meanders(5).x);
    REQUIRE(layer.x != grow_meanders(6).x);
    const std::size_t n = layer.x.size();
    const auto spot = [&](std::size_t i) {
        return std::pair(static_cast<double>(layer.x[i % n]) + (i >= n ? kMeanderLength : 0.0),
                         static_cast<double>(layer.y[i % n]));
    };
    double way = 0.0;
    double closest = 1.0e9;
    std::size_t far = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto [x, y] = spot(i);
        const auto [x1, y1] = spot(i + 1);
        const double step = std::hypot(x1 - x, y1 - y);
        REQUIRE(step < 2.5);  // one river, also where the pattern repeats
        way += step;
        far += std::abs(y) > kMeanderReach ? 1U : 0U;
        // It never runs into itself.
        for (std::size_t j = i + 10; j < n && j + 10 < i + n; ++j)
            closest = std::min(
                closest,
                std::hypot(std::remainder(spot(j).first - x, kMeanderLength), spot(j).second - y));
    }
    REQUIRE(closest > 1.0);
    // Rivers that wind freely are some 1.5 to 3 times as long as their valleys.
    REQUIRE(way / kMeanderLength > 1.5);
    REQUIRE(way / kMeanderLength < 3.0);
    REQUIRE(far < n / 20);
    REQUIRE(layer.oxbow.size() > 100);
    for (const float age : layer.oxbow_age)
        REQUIRE((age >= 0.0F && age <= 1.0F));

    const Meanders river(layer);
    for (double s = -700.0; s < 1300.0; s += 7.3) {
        for (const double wound : {0.3, 1.0}) {
            const Meanders::Offset at = river.at(s, wound);
            const Meanders::Offset off = river.from_river(at.s, at.d, wound);
            REQUIRE(std::hypot(off.s, off.d) < 0.01);
            REQUIRE(std::abs(at.s - s) < 30.0);
        }
        const Meanders::Offset straight = river.from_river(s, 3.0, 0.0);
        REQUIRE(std::abs(straight.d - 3.0) < 1.0e-9);
    }
}

TEST_CASE("rivers turn no corners, however little room they have", "[worldgen][meanders]") {
    // The second winds in longer loops than most.
    for (const uint64_t seed : {uint64_t{5}, uint64_t{711707}}) {
        const Meanders river(grow_meanders(seed));
        for (int part = 1; part <= 100; ++part) {
            INFO("seed " << seed << ", wound " << part / 100.0);
            CHECK(river.sharpest(part / 100.0) > 0.6);
        }
    }
}

TEST_CASE("small streams end in the river that they come to", "[worldgen][meanders]") {
    constexpr double kRadius = 6371.0;
    const Streams streams(3, kRadius, 40.0, 4);
    // Land that falls evenly from west to east, straight across a river on the meridian.
    const Streams::Ground ground = [&](const Vec3& at, std::size_t, uint32_t) {
        StreamGround out;
        const double east_km = kRadius * std::atan2(at.y, at.x);
        out.height_m = 500.0 - east_km;
        out.relief_m = 50.0;
        out.above_m = 300.0;
        out.by_stream = true;
        out.stream_km = std::abs(east_km);
        out.stream = {std::sqrt(1.0 - at.z * at.z), 0.0, at.z};
        return out;
    };
    std::size_t ending = 0;
    for (double north_km = -60.0; north_km < 60.0; north_km += 1.0) {
        const double lat = north_km / kRadius;
        for (const Stretch& s : streams.near({std::cos(lat), 0.0, std::sin(lat)}, 1, 0, ground)) {
            // The river lies on the bent map of the streams as well.
            const auto side = [&](const Vec3& place) {
                const Vec3 on_river =
                    streams.bent({std::sqrt(1.0 - place.z * place.z), 0.0, place.z}, 1, 0.0);
                return kRadius * (place.y - on_river.y);
            };
            const double a = side(s.from), b = side(s.to);
            REQUIRE((a > -0.3 || b < 0.3));
            ending += a < -0.3 && std::abs(b) < 0.3 ? 1U : 0U;
        }
    }
    REQUIRE(ending > 20);
}

TEST_CASE("distances to rivers are true, and large rivers wind where the land is flat",
          "[worldgen][meanders]") {
    WorldSpec spec;
    spec.seed = 2;
    spec.base_resolution = 3;
    const WorldAtlas atlas = made(spec);
    REQUIRE(atlas.meanders.x.size() > 1000);
    const Terrain terrain(atlas);
    const PhysicalLayer& p = atlas.physical;
    // (The small streams take most of the time, and have no part in this.)
    const auto look = [&](double lat, double lng, uint32_t near) {
        const double a = lat * kPi / 180.0, b = lng * kPi / 180.0;
        return terrain.without_streams(
            {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)}, 0.05, near);
    };
    std::vector<double> rates;
    for (uint32_t c = 0; c < atlas.cell_count(); ++c) {
        if (p.surface[c] != 1 || p.discharge_m3s[c] < 1000.0F || p.latitude_deg[c] > 80.0F ||
            p.latitude_deg[c] < -80.0F)
            continue;
        const auto lat = static_cast<double>(p.latitude_deg[c]);
        const auto lng = static_cast<double>(p.longitude_deg[c]);
        const double step_deg = 0.0005, km = step_deg * kPi / 180.0 * spec.planet.radius_km;
        // Within a width of the river, where its banks are drawn. Farther off the distance comes
        // out less exact, as the bends of the ground change on the way.
        for (int k = 0; k < 40; ++k) {
            const double at = lat + 0.01 * (k - 20);
            const GroundPoint here = look(at, lng, c);
            if (here.river_discharge_m3s < 1000.0 || here.river_distance_km > here.river_width_km ||
                here.river_distance_km < 0.1 * here.river_width_km)
                continue;
            const double north = look(at + step_deg, lng, c).river_distance_km;
            const double east =
                look(at, lng + step_deg / std::cos(at * kPi / 180.0), c).river_distance_km;
            rates.push_back(
                std::hypot(north - here.river_distance_km, east - here.river_distance_km) / km);
        }
    }
    REQUIRE(rates.size() > 50);
    std::sort(rates.begin(), rates.end());
    REQUIRE(rates[rates.size() / 2] > 0.95);
    REQUIRE(rates[rates.size() / 2] < 1.05);
    REQUIRE(rates[rates.size() / 10] > 0.8);
    REQUIRE(rates[rates.size() * 9 / 10] < 1.25);
}
