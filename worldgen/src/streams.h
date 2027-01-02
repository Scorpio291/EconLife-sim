#pragma once

// Small valleys, branching and joined up, at any place and scale.
//
// Points stand on ever finer H3 grids, each a little off its cell's centre. From every
// point water runs to the lowest of its neighbours, over ground that the coarser
// streams have already cut. So small streams run into larger ones and those into the
// atlas's rivers. The idea is Dendry's (Gaillard and others, 2019): a point needs only
// its own surroundings, so any place can be worked out alone.

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

#include "vec3.h"

namespace worldgen {

// How high hills of this width stand, next to hills `kShoulderKm` wide. In elevation maps
// of eight regions of Earth (Alps, Appalachians, Ethiopia, Yunnan, Andes, Deccan, Norway,
// central France) height shrinks slowly with width from 30 km down to about 3 km, with
// exponents of 0.16 to 0.59, and fast below that, with 0.76 to 1.54, where slopes are
// whole. The first is set low in its range: small valleys also lose depth because they
// cannot cut below the larger ones.
inline constexpr double kShoulderKm = 3.0;
inline constexpr double kWideHills = 0.2, kNarrowHills = 1.1;
inline double hill_height(double width_km) {
    return std::pow(width_km / kShoulderKm, width_km > kShoulderKm ? kWideHills : kNarrowHills);
}

// A piece of a stream between two points, with the height of its bed at both ends.
struct Stretch {
    Vec3 from, to;
    double from_m = 0.0, to_m = 0.0;
    // How far the stream has cut a gorge of its own below that, after the river it runs to.
    double from_late_m = 0.0, to_late_m = 0.0;
    // The land that sheds its water into it; 0 where it follows a coarser stream.
    double from_km2 = 0.0, to_km2 = 0.0;
};

// A lake in a hollow that ice has left. Where the ground within its shore lies below its level,
// there is water; the rest is islands.
struct Pond {
    Vec3 at;
    double level_m = 0.0;
    double depth_m = 0.0;   // at its deepest
    double dug_m = 0.0;     // of that, below the ground as it was
    double floor_m = 0.0;   // the mud that has settled since
    double shore_km = 0.0;  // the farthest that it reaches
    Vec3 along;             // the way that the ice went, or zero
};

// What the streams need to know of the ground that the coarser ones have cut.
struct StreamGround {
    double height_m = 0.0;
    double relief_m = 0.0;   // from ridge to valley, over twice the width of a cell
    double above_m = 1.0e9;  // the nearest river, coarser stream or sea
    // How much lower the nearest river has cut of late than the ground here, and how far
    // above it a stream must lie that drains 1 km2 and keeps up.
    double late_m = 0.0, late_rise_m = 0.0;
    // How steep the wall of a gorge is here, if this is one, and how far it is to its rim.
    double wall_m_km = 0.0, wall_km = 0.0;
    // The chances that a hollow here was dug by ice, or has sunk in where frozen ground thawed.
    double iced = 0.0, thawed = 0.0;
    double mud_m = 0.0;       // washed off the land since, over all of it
    double evaporates = 0.0;  // the land whose water one km2 of lake loses to the air, in km2
    Vec3 ice_way;             // where the ice went, or zero
    uint32_t cell = 0;        // of the atlas
    bool by_stream = false;
    bool by_delta = false;     // whose channels lie close together and show only from nearby
    Vec3 stream;               // the nearest point of the coarser streams and the rivers
    double stream_km = 1.0e9;  // how far that is
};

struct StreamLevel {
    int resolution = 0;     // of H3
    double apart_km = 0.0;  // from one point to the next
    double reach_km = 0.0;  // to the edge of a stream's valley
    double relief = 0.0;    // how much of the relief over two cells is left at this width
};

class Streams {
   public:
    using Ground = std::function<StreamGround(const Vec3& at, std::size_t level, uint32_t near)>;

    // Levels finer than cells of `cell_resolution`.
    Streams(uint64_t seed, double radius_km, double cell_spacing_km, int cell_resolution);

    const std::vector<StreamLevel>& levels() const { return levels_; }

    // Stretches are straight lines over a map that is bent a little, for each level its own.
    // This gives a point's place on it, without the bends too small for `spacing_km`.
    Vec3 bent(const Vec3& at, std::size_t level, double spacing_km) const;

    // All stretches of a level whose valleys may reach `at`. `ground` must give the height
    // with the streams of coarser levels only. Good until the next call for the same level
    // on the same thread.
    const std::vector<Stretch>& near(const Vec3& at, std::size_t level, uint32_t cell,
                                     const Ground& ground) const;
    // The same for lakes, whose places are on the bent map as well.
    const std::vector<Pond>& ponds(const Vec3& at, std::size_t level, uint32_t cell,
                                   const Ground& ground) const;

   private:
    struct Kept;
    Kept& kept() const;

    uint64_t seed_ = 0;
    double radius_km_ = 0.0;
    uint64_t id_ = 0;  // tells planets apart in what each thread keeps
    std::vector<StreamLevel> levels_;
};

}  // namespace worldgen
