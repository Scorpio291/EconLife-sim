#pragma once

// Where a planet's size, gravity, air, day and year come from: how heavy it is, its suns, its
// moons and its seas.

#include <vector>

#include "worldgen/world_spec.h"

namespace worldgen {

// A moon as it is now.
struct Moon {
    double mass = 0.0;  // the Moon = 1; more than it was made with where two became one
    double away_km = 0.0;
    double month_days = 0.0;  // its way around, in Earth's days
};

// What followed.
struct Followed {
    PlanetSpec planet;  // size, gravity, air, day, year, distance and light
    std::vector<Moon> moons;
};

// Works it out. The land share of `rest` counts, and the tilt and impacts of its planet stay
// as they are. Throws WorldGenError, in words for a player, where the planet would be one
// that this generator cannot make: without air, or with one side always dark.
Followed follow(const OriginSpec& origin, const WorldSpec& rest = {});

}  // namespace worldgen
