#pragma once

// Ice ages: ice that gathers where snow outlasts the summer, flows downhill and carves.

#include <array>
#include <cstdint>
#include <vector>

#include "climate.h"
#include "grid.h"
#include "worldgen/world_atlas.h"

namespace worldgen {

// A glacier's bed is carved into a parabola, this deep for its width. Troughs lie between 0.2
// and 0.45 (Hirano and Aniya 1988). Soft rock gives wider ones than hard rock (Bernard and
// others 2021), not deeper ones.
double trough_form(Rock rock);

struct IceAgeInput {
    std::vector<double> height_m;  // of the ground, or the sea floor
    std::vector<double> rough_m;   // how far its peaks and valleys stand from that, rms
    std::vector<uint8_t> ocean;
    std::vector<uint32_t> downstream;  // kNoCell where none
    std::vector<double> form;          // of the troughs, by the rock: trough_form
    double gravity_ms2 = 9.81;
    double lapse_k_per_km = 4.5;
    const Climate* warm = nullptr;  // between ice ages, at the ground
    const Climate* cold = nullptr;  // in the middle of one
    std::vector<double> cold_at_m;  // the height for which that one is given; empty: the ground
};

struct IceAges {
    std::vector<double> thickest_m;   // of ice at the height of an ice age, mean over the cell
    std::vector<double> bed_m2;       // cross-section carved along the cell's river
    std::vector<double> fall_m;       // of the ice surface from a cell to the one downstream
    std::vector<double> still_low_m;  // how far the ground that ice pressed down has yet to rise
    // The highest that the sea has stood since the ice left, next to the ground as it lies today;
    // 0 if never higher than now.
    std::vector<double> old_shore_m;
};

IceAges follow_ice(const Grid& grid, const IceAgeInput& in);

// Ground gives way under ice, and rises again, in two ways at once: fast in the soft rock right
// below the crust, slowly in the stiff rock far below. Three figures for the north of the Gulf of
// Bothnia settle how fast and how much (Poutanen and Steffen 2014): ice had pressed the ground
// down some 500 m when it left 10,500 years ago, 90 to 130 m are still to come, and it rises by
// 10 mm a year.
struct Gives {
    double share, years;
};
inline constexpr std::array<Gives, 2> kGround{{{0.55, 3000.0}, {0.45, 11000.0}}};
// The last ice age ended so long ago.
inline constexpr double kSinceIceYears = 11.7e3;

// The highest place of a valley's bed from share `from_t` of its way through a cell on. Each
// array holds the values where it comes in, in the middle and where it leaves.
double highest_bed(const std::array<double, 3>& level, const std::array<double, 3>& gorge,
                   const std::array<double, 3>& trough, double from_t);

}  // namespace worldgen
