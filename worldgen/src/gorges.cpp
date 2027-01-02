// Gorges: rivers that cut down while the land rises around them.

#include <algorithm>
#include <cmath>

#include "stages.h"
#include "store.h"
#include "worldgen/geology.h"

namespace worldgen {

namespace {

constexpr double kSecondsPerYear = 3.156e7;
}  // namespace

// Cells on land, each after the one its water runs to.
std::vector<uint32_t> from_the_mouths_up(const PhysicalLayer& p) {
    const std::size_t n = p.cell.size();
    std::vector<uint32_t> order;
    std::vector<uint8_t> done(n, 0);
    std::vector<uint32_t> way;
    for (uint32_t i = 0; i < n; ++i) {
        way.clear();
        for (uint32_t c = i; done[c] == 0; c = p.downstream[c]) {
            done[c] = 1;
            way.push_back(c);
            if (p.downstream[c] == kNowhere)
                break;
        }
        order.insert(order.end(), way.rbegin(), way.rend());
    }
    return order;
}

// Layered rock cuts a few times faster than crystalline rock (Stock and Montgomery 1999
// find far wider ranges). Scarps of the Colorado Plateau wear back by 0.5 to several mm a
// year (Schmidt 1989). The Grand Canyon is 10 km wide after 5 to 6 million years: 0.8 on
// either side. Belts being squeezed are broken rock on steep slopes and slide.
RockStrength strength_of(Rock rock) {
    switch (rock) {
        case Rock::shield:
            return {0.5, 0.2};
        case Rock::folded:
            return {1.0, 1.0};
        case Rock::sandstone:
            return {3.0, 0.8};
        case Rock::limestone:
            return {2.0, 0.6};
        case Rock::volcanic:
        case Rock::sea_floor:
            break;
    }
    return {1.0, 0.4};
}

void cut_gorges(const Grid& grid, const Traces& traces, WorldAtlas& atlas) {
    PhysicalLayer& p = atlas.physical;
    const std::size_t n = grid.size();
    p.gorge_depth_m.assign(n, 0.0F);
    p.gorge_side_km.assign(n, 0.0F);
    const std::vector<uint32_t> order = from_the_mouths_up(p);
    const auto still = [&](uint32_t i) {
        return p.downstream[i] == kNowhere ||
               p.surface[i] == static_cast<uint8_t>(Surface::ocean) ||
               p.water_level_m[i] > p.elevation_m[i];
    };

    // Before the land rose, rivers cut as fast as it wore down. What counts is the part of
    // the rise that a river has not yet cut away: it makes the river steeper, so it cuts
    // more, first near the mouth and later upstream. Solved as in cut_valleys.
    std::vector<double> left(n, 0.0), risen(n, 0.0), depth_years(n, 0.0);
    const double step_years = kGorgeStepMyr * 1.0e6;
    for (const std::vector<double>& rise : traces.risen_m) {
        for (const uint32_t i : order) {
            if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
                continue;  // the sea stays where it is
            risen[i] += rise[i];
            left[i] += rise[i];
            if (still(i))
                continue;  // a lake or a hollow rises with its floor
            const uint32_t to = p.downstream[i];
            const double flow_m2 = static_cast<double>(p.discharge_m3s[i]) * kSecondsPerYear;
            const double cut = kCutPerYear * strength_of(static_cast<Rock>(p.rock[i])).cut *
                               std::sqrt(flow_m2) * step_years / (grid.distance_km(i, to) * 1000.0);
            left[i] = (left[i] + cut * left[to]) / (1.0 + cut);
            depth_years[i] += std::max(0.0, risen[i] - left[i]) * step_years;
        }
    }
    for (const uint32_t i : order) {
        if (still(i))
            continue;
        const uint32_t to = p.downstream[i];
        // Water does not run uphill, whatever the land did, and it needs the fall with which
        // it just keeps up with the rise.
        const double below =
            std::max(0.0, static_cast<double>(p.water_level_m[to] - p.gorge_depth_m[to])) +
            std::max(0.0, left[i] - left[to]);
        const double depth =
            std::min(risen[i] - left[i], static_cast<double>(p.water_level_m[i]) - below);
        if (depth <= 0.0)
            continue;
        // At a steady pace the mean depth over the time of cutting is half the last one.
        const double years = 2.0 * depth_years[i] / (risen[i] - left[i]);
        p.gorge_depth_m[i] = static_cast<float>(depth);
        p.gorge_side_km[i] = static_cast<float>(
            strength_of(static_cast<Rock>(p.rock[i])).back_mm_a_year * years * 1.0e-6);
    }
}

}  // namespace worldgen
