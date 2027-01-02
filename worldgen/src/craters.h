#pragma once

// What comes down from space: how hard it hits the ground, and the hole it leaves.

#include <cstddef>

#include "vec3.h"
#include "worldgen/world_atlas.h"

namespace worldgen {

struct Impactor {
    double size_m = 0.0;   // across, before it meets the air
    double density = 0.0;  // kg/m3
    double speed_ms = 0.0;
    double sine = 1.0;  // of the angle between its way and the ground
};

// Its speed and size where it meets the ground or the floor of a sea of this depth. Speed 0
// where it bursts high up. Air as thick as Earth's at the ground.
struct Arrival {
    double speed_ms = 0.0;
    double size_m = 0.0;
};
Arrival through_the_air(const Impactor& body, double gravity_ms2, double sea_m,
                        double air_bar = 1.0);

// The fresh crater, rim to rim, its depth below the rim and the rim's height above the land.
struct Hole {
    double across_km = 0.0, depth_m = 0.0, rim_m = 0.0;
};
Hole hole_of(const Arrival& body, double density, double sine, double gravity_ms2);
// From this width on the walls of a crater slide in and its middle springs up.
double complex_from_km(double gravity_ms2);

// How much a fresh crater raises (+) or lowers the land at `off_km` from its middle, and how
// fast that rises outwards, in m per km.
struct Lift {
    double height_m = 0.0, rise_m_km = 0.0;
};
// `hills` makes those in its middle higher or lower.
Lift lift_of(const Hole& hole, double off_km, double gravity_ms2, double hills = 1.0);
// As far as the blanket of rock thrown out is at least a metre thick.
double reach_km(const Hole& hole);

}  // namespace worldgen
