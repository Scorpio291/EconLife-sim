#pragma once

// Deltas: the land that a river's mud and sand build where it meets still water.
//
// Nothing here draws a shape. A river drops its load at its mouth, so the mouth moves out
// and the river gets longer. A longer river runs less steeply and piles its bed up, until it
// breaks out and takes a shorter way to the sea. Waves carry what sticks out along the
// shore. Fans, arcs and bird's feet follow from the load, the depth and the waves.

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace worldgen {

struct DeltaInput {
    double flow_m3s = 0.0;
    double load_km3_a_year = 0.0;   // of ground that it builds
    double waves_km3_a_year = 0.0;  // the most that waves can carry along the shore
    double years = 0.0;
    uint64_t seed = 0;
    // Where the river comes from, in km from its mouth, upwards from there.
    std::vector<std::pair<double, double>> river_km;
    // Height of the ground in m, at a place in km from the mouth: x out to sea, y to its left.
    std::function<double(double x_km, double y_km)> ground_m;
    // The same for a square of side * side places at once, in rows from the lowest y, each
    // from the lowest x, `step_km` apart. The mouth is in column `mouth_x` of row `mouth_y`.
    // May be left empty.
    std::function<std::vector<double>(int side, int mouth_x, int mouth_y, double step_km)> square_m;
};

// A piece of a channel, down the river.
struct DeltaChannel {
    double x_km[2] = {}, y_km[2] = {};
    double level_m[2] = {};
    double flow_m3s = 0.0;
};

struct DeltaShape {
    // The land it has built, in rows of `wide` cells from y = bottom, each from x = left,
    // all in cells from the mouth. Height above the sea; 0 where nothing is built.
    int left = 0, bottom = 0, wide = 0, tall = 0;
    double spacing_km = 0.0;
    std::vector<float> height_m;
    std::vector<DeltaChannel> channels;  // down the river, each after the one it leaves
    // The first of them begins at this place of `river_km`, a little above the old mouth.
    std::size_t begins = 0;
};

// True where the waves leave nothing of a delta.
bool waves_take_all(double load_km3_a_year, double waves_km3_a_year);

DeltaShape grow_delta(const DeltaInput& in);

// Lets more water into channels where one of them ends, from there down to the sea. Where they
// part, each takes as much of it as of the water that it had before.
void pour(std::vector<DeltaChannel>& channels, double x_km, double y_km, double flow_m3s);

}  // namespace worldgen
