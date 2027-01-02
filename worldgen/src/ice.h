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
    std::vector<double> thickest_m;  // of ice at the height of an ice age, mean over the cell
    std::vector<double> bed_m2;      // cross-section carved along the cell's river
    std::vector<double> fall_m;      // of the ice surface from a cell to the one downstream
};

IceAges follow_ice(const Grid& grid, const IceAgeInput& in);

// The highest place of a valley's bed from share `from_t` of its way through a cell on. Each
// array holds the values where it comes in, in the middle and where it leaves.
double highest_bed(const std::array<double, 3>& level, const std::array<double, 3>& gorge,
                   const std::array<double, 3>& trough, double from_t);

}  // namespace worldgen
