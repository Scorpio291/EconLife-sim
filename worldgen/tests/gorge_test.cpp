#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "grid.h"
#include "made.h"
#include "stages.h"
#include "worldgen/generator.h"
#include "worldgen/terrain.h"

using namespace worldgen;

namespace {

bool river(const PhysicalLayer& p, std::size_t i) {
    return p.surface[i] != static_cast<uint8_t>(Surface::ocean) && p.downstream[i] != kNowhere &&
           p.water_level_m[i] <= p.elevation_m[i];
}

// A planet, and what its rivers would cut if all of it had risen in the same way.
struct Rising {
    WorldAtlas atlas;
    Grid grid;
    Traces traces;

    Rising() {
        WorldSpec spec;
        spec.seed = 5;
        spec.base_resolution = 3;
        atlas = made(spec);
        grid = build_grid(3, spec.planet.radius_km);
        for (std::vector<double>& step : traces.risen_m)
            step.assign(grid.size(), 0.0);
    }
    void rise(double metres) {
        for (std::vector<double>& step : traces.risen_m)
            step.assign(grid.size(), metres / static_cast<double>(kGorgeSteps));
    }
    void all_of(Rock rock) {
        std::fill(atlas.physical.rock.begin(), atlas.physical.rock.end(),
                  static_cast<uint8_t>(rock));
    }
    // Mean over rivers that carry between two flows and lie well above the sea.
    double mean(const std::vector<float>& column, double least = 0.0, double most = 1.0e9) const {
        const PhysicalLayer& p = atlas.physical;
        double sum = 0.0;
        int count = 0;
        for (std::size_t i = 0; i < grid.size(); ++i) {
            const auto flow = static_cast<double>(p.discharge_m3s[i]);
            if (river(p, i) && p.elevation_m[i] > 800.0F && flow >= least && flow < most) {
                sum += static_cast<double>(column[i]);
                ++count;
            }
        }
        REQUIRE(count > 20);
        return sum / count;
    }
};

}  // namespace

TEST_CASE("worldgen: rivers cut gorges only where the land has risen", "[worldgen]") {
    Rising world;
    const PhysicalLayer& p = world.atlas.physical;
    cut_gorges(world.grid, world.traces, world.atlas);
    for (std::size_t i = 0; i < world.grid.size(); ++i)
        REQUIRE(p.gorge_depth_m[i] == 0.0F);

    world.rise(500.0);
    cut_gorges(world.grid, world.traces, world.atlas);
    for (std::size_t i = 0; i < world.grid.size(); ++i) {
        REQUIRE(p.gorge_depth_m[i] <= 500.0F);
        REQUIRE((p.gorge_depth_m[i] > 0.0F) == (p.gorge_side_km[i] > 0.0F));
        if (!river(p, i))
            REQUIRE(p.gorge_depth_m[i] == 0.0F);
    }
    // More water cuts faster.
    CHECK(world.mean(p.gorge_depth_m, 500.0) > 1.2 * world.mean(p.gorge_depth_m, 1.0, 50.0));
}

TEST_CASE("worldgen: soft rock gives wide gorges and hard rock narrow ones", "[worldgen]") {
    Rising world;
    world.rise(500.0);
    const PhysicalLayer& p = world.atlas.physical;
    world.all_of(Rock::shield);
    cut_gorges(world.grid, world.traces, world.atlas);
    const double hard_deep = world.mean(p.gorge_depth_m), hard_wide = world.mean(p.gorge_side_km);
    world.all_of(Rock::sandstone);
    cut_gorges(world.grid, world.traces, world.atlas);
    CHECK(world.mean(p.gorge_depth_m) > hard_deep);
    CHECK(world.mean(p.gorge_side_km) > 2.0 * hard_wide);
}

TEST_CASE("worldgen: the water in gorges runs downhill", "[worldgen]") {
    const WorldAtlas atlas = [] {
        WorldSpec spec;
        spec.seed = 2;
        spec.base_resolution = 4;
        return made(spec);
    }();
    const PhysicalLayer& p = atlas.physical;
    int outside_belts = 0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        if (!river(p, i))
            continue;
        const uint32_t to = p.downstream[i];
        const float there = p.surface[to] == static_cast<uint8_t>(Surface::ocean)
                                ? 0.0F
                                : p.water_level_m[to] - p.gorge_depth_m[to];
        if (p.gorge_depth_m[i] > 0.0F)
            REQUIRE(p.water_level_m[i] - p.gorge_depth_m[i] >= there - 0.01F);
        outside_belts += p.gorge_depth_m[i] > 300.0F && p.discharge_m3s[i] > 100.0F &&
                         (p.setting[i] & (kMountainBelt | kOldBelt)) == 0;
    }
    // Canyons through high plains, not just mountain valleys.
    CHECK(outside_belts > 20);
}

TEST_CASE("worldgen: a gorge lies as deep in the ground as its river has cut", "[worldgen]") {
    WorldSpec spec;
    spec.seed = 2;
    spec.base_resolution = 4;
    WorldAtlas atlas = made(spec);
    WorldAtlas before = atlas;
    std::fill(before.physical.gorge_depth_m.begin(), before.physical.gorge_depth_m.end(), 0.0F);
    const Terrain cut(atlas), uncut(before);
    const PhysicalLayer& p = atlas.physical;
    int seen = 0;
    double ratio = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count() && seen < 40; ++i) {
        // Where ice has dug deeper than the river, its trough has taken the gorge away.
        if (p.gorge_depth_m[i] < 300.0F || p.discharge_m3s[i] < 200.0F || p.trough_bed_m[i] > 0.0F)
            continue;
        // Look for the water near the middle of the cell.
        const auto lat = static_cast<double>(p.latitude_deg[i]);
        const auto lng = static_cast<double>(p.longitude_deg[i]);
        double nearest = 1.0e9, best_lat = lat, best_lng = lng;
        for (int k = -40; k <= 40; ++k) {
            for (const bool along : {false, true}) {
                const double a = along ? lat + k * 0.004 : lat;
                const double b = along ? lng : lng + k * 0.004;
                const GroundPoint g = cut.at(a, b, 0.2);
                if (g.river_discharge_m3s > 0.0 && g.river_distance_km < nearest) {
                    nearest = g.river_distance_km;
                    best_lat = a;
                    best_lng = b;
                }
            }
        }
        if (nearest > 0.1)
            continue;
        ++seen;
        ratio += (uncut.at(best_lat, best_lng, 0.2).elevation_m -
                  cut.at(best_lat, best_lng, 0.2).elevation_m) /
                 static_cast<double>(p.gorge_depth_m[i]);
    }
    REQUIRE(seen > 15);
    CHECK(ratio / seen > 0.75);
    CHECK(ratio / seen < 1.25);
}

TEST_CASE("worldgen: layered rock makes cliffs and benches", "[worldgen]") {
    WorldSpec spec;
    spec.seed = 1;
    spec.base_resolution = 4;
    WorldAtlas layered = made(spec);
    PhysicalLayer& p = layered.physical;
    // Without the troughs of ice, whose smooth walls have no layers.
    for (std::vector<float>* column : {&p.trough_depth_m, &p.trough_bed_m, &p.trough_water_m})
        std::fill(column->begin(), column->end(), 0.0F);
    // The same dry land twice: once of layers, once of rock without any.
    std::vector<std::size_t> dry;
    for (std::size_t i = 0; i < layered.cell_count(); ++i) {
        if (p.gorge_depth_m[i] > 200.0F && p.precipitation_mm[i] < 500.0F)
            dry.push_back(i);
        p.rock[i] = static_cast<uint8_t>(Rock::sandstone);
        p.setting[i] = kStableInterior;
    }
    REQUIRE(dry.size() > 50);
    WorldAtlas massive = layered;
    // Folded, so that the layers no longer lie flat; nothing else changes.
    std::fill(massive.physical.setting.begin(), massive.physical.setting.end(),
              static_cast<uint16_t>(kOldBelt));
    const Terrain with(layered), without(massive);
    // Each place with itself: a hard layer makes it steeper than rock of one kind would be, and
    // a soft one flatter. The steepest places of all are no measure, as brooks make those too.
    std::vector<double> all, cliffs;
    std::size_t benches = 0;
    for (std::size_t k = 0; k < dry.size(); k += 1 + dry.size() / 60) {
        const auto lat = static_cast<double>(p.latitude_deg[dry[k]]);
        const auto lng = static_cast<double>(p.longitude_deg[dry[k]]);
        for (int j = 0; j < 60; ++j) {
            const double a = with.at(lat + 0.002 * j, lng, 0.3).slope;
            const double b = without.at(lat + 0.002 * j, lng, 0.3).slope;
            all.push_back(a);
            if (a > 1.25 * b)
                cliffs.push_back(a);
            benches += a < 0.8 * b ? 1U : 0U;
        }
    }
    const auto median = [](std::vector<double>& v) {
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    INFO(cliffs.size() << " on cliffs and " << benches << " on benches of " << all.size());
    REQUIRE(cliffs.size() > all.size() / 50);
    CHECK(median(cliffs) > 1.5 * median(all));
    CHECK(benches > 2 * cliffs.size());  // as a cliff stands steep, it takes little land
}
