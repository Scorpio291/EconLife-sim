#pragma once

// Random numbers addressed by what they are for, not by when they are drawn.
//
// Every value is a pure function of (seed, stage, a, b), so adding a draw to one
// stage or visiting cells in another order cannot change any other value.

#include <cstdint>
#include <string>

#include "vec3.h"

namespace worldgen {

// Part of the world format: never renumber.
enum class Stage : uint64_t {
    plate_count = 1,
    plate_seed = 2,
    plate_growth = 3,
    plate_motion = 4,
    crust = 5,
    crust_thickness = 6,
    old_mountains = 7,
    mountain_texture = 8,
    arc_texture = 9,
    fine_relief = 10,
    belt_shape = 11,
    margin_shape = 12,
    warp = 13,
    plumes = 14,
    plateau_shape = 15,
    terrain_detail = 16,
    wind_belts = 17,
    river_course = 18,
    gullies = 19,
    ground_cover = 20,
    rock = 21,
    deposits = 22,
    settlers = 23,
    places = 24,
    names = 25,
    fields = 26,
    ways = 27,
    magic = 28,
    magic_edge = 29,
    streams = 30,
    stream_bends = 31,
};

inline uint64_t mix(uint64_t x) {  // SplitMix64 finaliser
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

inline uint64_t hash_of(const std::string& text) {
    uint64_t h = 0;
    for (const char c : text)
        h = mix(h ^ static_cast<uint64_t>(static_cast<unsigned char>(c)));
    return h;
}

inline uint64_t random_u64(uint64_t seed, Stage stage, uint64_t a = 0, uint64_t b = 0) {
    return mix(mix(mix(mix(seed) ^ static_cast<uint64_t>(stage)) ^ a) ^ b);
}

// Uniform in [0, 1).
inline double random_unit(uint64_t seed, Stage stage, uint64_t a = 0, uint64_t b = 0) {
    return static_cast<double>(random_u64(seed, stage, a, b) >> 11) * 0x1.0p-53;
}

// Uniform on the unit sphere.
Vec3 random_direction(uint64_t seed, Stage stage, uint64_t a);

// Smooth 3-D noise with mean near 0 and most values within -1..1. `p` is in
// units of the longest wavelength; each octave halves the wavelength and
// multiplies the amplitude by `persistence`.
double fractal_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves,
                     double persistence = 0.5);

// One octave of that noise, in about -1..1.
double octave_noise(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p);

// The same with its rate of change along x, y and z.
struct NoiseSlope {
    double value = 0.0;
    Vec3 slope;
};
NoiseSlope octave_noise_slope(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p);

// Waves of length 1 whose crests run at right angles to `across`, a unit vector,
// with their phase drifting at random. value is -1..1.
NoiseSlope stripes(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p, const Vec3& across);

// 0..1 with crests along connected lines, for mountain ridges.
double ridged_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves);

// Moves a point by up to about `amount` in a smooth random direction, so that
// patterns sampled there bend instead of running in even curves.
Vec3 warped(uint64_t seed, const Vec3& p, double amount);

// How many octaves a grid can show, starting from `wavelength_km`. Shorter waves
// than two cells would be noise, and leaving them out keeps the coarse planet a
// blurred version of the fine one.
int visible_octaves(double wavelength_km, double spacing_km, int most);

}  // namespace worldgen
