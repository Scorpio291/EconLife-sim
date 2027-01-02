// The climate model on Earth's own map. Nothing else in the generator can be held
// against the real world so directly.

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <fstream>
#include <vector>

#include "ice.h"
#include "stages.h"

using namespace worldgen;

namespace {

struct Earth {
    Grid grid;
    WorldAtlas atlas;
    Climate climate;
};

// Mean height of each cell in metres, below 0 for the ocean, in the order of the
// cells' indexes. From the Terrain Tiles on AWS (ETOPO1 and GMTED2010).
const Earth& earth() {
    static const Earth kEarth = [] {
        constexpr int kResolution = 3;
        Earth e;
        e.atlas.spec.base_resolution = kResolution;
        e.grid = build_grid(kResolution, e.atlas.spec.planet.radius_km);
        const std::size_t n = e.grid.size();
        std::ifstream in(WORLDGEN_TEST_DATA "/earth_height_m_res3.bin", std::ios::binary);
        std::vector<unsigned char> bytes(2 * n);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(in.gcount() == static_cast<std::streamsize>(bytes.size()));
        PhysicalLayer& p = e.atlas.physical;
        p.elevation_m.resize(n);
        p.surface.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto height = static_cast<int16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));
            p.elevation_m[i] = static_cast<float>(height);
            p.surface[i] = static_cast<uint8_t>(height < 0 ? Surface::ocean : Surface::land);
        }
        build_insolation(e.atlas.spec, e.grid, e.atlas);
        e.climate = build_climate(e.atlas.spec, e.grid, e.atlas);
        return e;
    }();
    return kEarth;
}

// Mean over the land within `km` of a place, for the year or for one month.
double near(const std::vector<float>& values, double latitude, double longitude, double km) {
    const Earth& e = earth();
    const double a = latitude * kPi / 180.0, b = longitude * kPi / 180.0;
    const Vec3 at{std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)};
    double sum = 0.0, count = 0.0;
    for (std::size_t i = 0; i < e.grid.size(); ++i) {
        if (e.atlas.physical.surface[i] == static_cast<uint8_t>(Surface::ocean) ||
            angle_between(at, e.grid.center[i]) * e.grid.radius_km > km)
            continue;
        sum += static_cast<double>(values[i]);
        count += 1.0;
    }
    REQUIRE(count > 0.0);
    return sum / count;
}
double rain(double latitude, double longitude) {
    return near(earth().atlas.physical.precipitation_mm, latitude, longitude, 600.0);
}
double rain_in(int month, double latitude, double longitude) {
    return near(earth().climate.rain[static_cast<std::size_t>(month)], latitude, longitude, 600.0) *
           kDaysPerMonth;
}
constexpr int kJanuary = 0, kJuly = 6;

}  // namespace

// Places are means over the land within 600 km. The bounds leave room for a model
// this simple; the figures in brackets are ERA5's, 1990 to 2019.

TEST_CASE("worldgen: on Earth's map the great deserts are dry and the great forests wet",
          "[worldgen][earth]") {
    const double sahara = rain(23, 10);       // (13 mm a year)
    const double amazon = rain(-5, -63);      // (2,700)
    const double congo = rain(-1, 22);        // (1,700)
    const double borneo = rain(1, 114);       // (3,100)
    const double australia = rain(-25, 130);  // (270)
    CAPTURE(sahara, amazon, congo, borneo, australia);
    REQUIRE(sahara < 200.0);
    REQUIRE(australia < 400.0);
    REQUIRE(amazon > 1000.0);
    REQUIRE(congo > 800.0);
    REQUIRE(borneo > 1500.0);
}

TEST_CASE("worldgen: on Earth's map rain follows the sun with the monsoon", "[worldgen][earth]") {
    REQUIRE(rain_in(kJuly, 21, 79) > 5.0 * rain_in(kJanuary, 21, 79));      // India
    REQUIRE(rain_in(kJuly, 12, 5) > 5.0 * rain_in(kJanuary, 12, 5));        // the Sahel
    REQUIRE(rain_in(kJanuary, -14, 133) > 2.0 * rain_in(kJuly, -14, 133));  // northern Australia
    REQUIRE(rain_in(kJuly, 40, 116) > 3.0 * rain_in(kJanuary, 40, 116));    // northern China
}

TEST_CASE("worldgen: on Earth's map winters are harsh inland and mild by the sea",
          "[worldgen][earth]") {
    const Climate& c = earth().climate;
    const auto warmth = [&](int month, double latitude, double longitude) {
        return near(c.temperature_c[static_cast<std::size_t>(month)], latitude, longitude, 300.0);
    };
    const double siberia = warmth(kJuly, 62, 120) - warmth(kJanuary, 62, 120);  // (about 55 K)
    const double norway = warmth(kJuly, 61, 8) - warmth(kJanuary, 61, 8);       // (about 17 K)
    const double amazon = warmth(kJuly, -3, -63) - warmth(kJanuary, -3, -63);   // (under 2 K)
    CAPTURE(siberia, norway, amazon);
    REQUIRE(siberia > 25.0);
    REQUIRE(norway < siberia - 5.0);
    REQUIRE(std::abs(amazon) < 5.0);
}

TEST_CASE("worldgen: on Earth's map summers inland are warm", "[worldgen][earth]") {
    const auto july = [](double latitude, double longitude) {
        return near(earth().climate.temperature_c[kJuly], latitude, longitude, 300.0);
    };
    const double kansas = july(38, -98);   // (27 C)
    const double spain = july(40, -4);     // (25)
    const double moscow = july(56, 37);    // (19)
    const double siberia = july(62, 130);  // (18)
    CAPTURE(kansas, spain, moscow, siberia);
    REQUIRE(kansas > 20.0);
    REQUIRE(spain > 15.0);
    REQUIRE(moscow > 14.0);
    REQUIRE(siberia > 8.0);  // cold land is not ice where summers melt it
}

TEST_CASE("worldgen: Earth's map gets about as much rain as Earth", "[worldgen][earth]") {
    const Earth& e = earth();
    const PhysicalLayer& p = e.atlas.physical;
    double dry = 0.0, land = 0.0, water = 0.0, runs_off = 0.0;
    for (std::size_t i = 0; i < e.grid.size(); ++i) {
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            continue;
        const double km2 = e.grid.area_km2[i];
        double thirst = 0.0;
        for (std::size_t m = 0; m < e.climate.thirst.size(); ++m) {
            thirst += static_cast<double>(e.climate.thirst[m][i]) * kDaysPerMonth;
            runs_off += static_cast<double>(e.climate.runoff[m][i]) * kDaysPerMonth * km2;
        }
        land += km2;
        water += static_cast<double>(p.precipitation_mm[i]) * km2;
        dry += static_cast<double>(p.precipitation_mm[i]) < 0.2 * thirst ? km2 : 0.0;
    }
    CAPTURE(water / land, runs_off / water, dry / land);
    REQUIRE(water / land > 550.0);  // (820 mm a year)
    REQUIRE(water / land < 1050.0);
    REQUIRE(runs_off / water > 0.2);  // (0.36)
    REQUIRE(runs_off / water < 0.5);
    REQUIRE(dry / land > 0.08);  // (0.19 is arid, UNEP 1997)
    REQUIRE(dry / land < 0.35);
}

TEST_CASE("worldgen: an ice age on Earth's map covers Canada and spares the tropics",
          "[worldgen][earth]") {
    const Earth& e = earth();
    const PhysicalLayer& p = e.atlas.physical;
    const std::size_t n = e.grid.size();
    IceAgeInput in;
    in.height_m.assign(p.elevation_m.begin(), p.elevation_m.end());
    in.rough_m.assign(n, 300.0);
    in.downstream.assign(n, kNoCell);
    in.form.assign(n, 0.3);
    in.ocean.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        in.ocean[i] = p.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
    WorldAtlas then = e.atlas;
    const Climate cold = build_climate(then.spec, e.grid, then, 6.1);
    in.warm = &e.climate;
    in.cold = &cold;
    const IceAges ages = follow_ice(e.grid, in);
    const std::vector<float> ice(ages.thickest_m.begin(), ages.thickest_m.end());

    const double canada = near(ice, 65, -80, 500.0), antarctica = near(ice, -80, 60, 800.0);
    const double greenland = near(ice, 72, -40, 300.0);  // (3,000 m today)
    CAPTURE(canada, antarctica, greenland);
    REQUIRE(canada > 1000.0);
    REQUIRE(antarctica > 2000.0);
    REQUIRE(greenland > 1500.0);
    REQUIRE(near(ice, -5, -63, 600.0) == 0.0);   // the Amazon
    REQUIRE(near(ice, 23, 10, 600.0) == 0.0);    // the Sahara
    REQUIRE(near(ice, -25, 130, 600.0) == 0.0);  // Australia
    double volume = 0.0;
    for (std::size_t i = 0; i < n; ++i)
        volume += ages.thickest_m[i] / 1000.0 * e.grid.area_km2[i];
    CAPTURE(volume);
    // About 30 million km3 today and 50 more in the last ice age.
    REQUIRE(volume > 50.0e6);
    REQUIRE(volume < 120.0e6);
}
