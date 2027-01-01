#include "random.h"

#include <cmath>

namespace worldgen {

Vec3 random_direction(uint64_t seed, Stage stage, uint64_t a) {
    const double z = 2.0 * random_unit(seed, stage, a, 101) - 1.0;
    const double t = 2.0 * kPi * random_unit(seed, stage, a, 102);
    const double r = std::sqrt(1.0 - z * z);
    return {r * std::cos(t), r * std::sin(t), z};
}

namespace {

uint64_t corner_hash(uint64_t seed, Stage stage, uint64_t octave, double x, double y, double z) {
    const auto wrap = [](double v) {
        return static_cast<uint64_t>(static_cast<int64_t>(v)) & 0x1FFFFFu;
    };
    const uint64_t key = (wrap(x) << 42) | (wrap(y) << 21) | wrap(z);
    return random_u64(seed, stage, key, 1000 + octave);
}

double fade(double t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}
double fade_slope(double t) {
    return 30.0 * t * t * (t - 1.0) * (t - 1.0);
}

// Gradient noise on the integer lattice, in about -1..1.
template <bool kWithSlope>
NoiseSlope lattice_noise(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p) {
    // The 12 edge directions of a cube, as in Perlin's improved noise.
    static constexpr double kEdges[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0},
                                             {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
                                             {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
    const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const double dx = p.x - fx, dy = p.y - fy, dz = p.z - fz;
    const double u = fade(dx), v = fade(dy), w = fade(dz);
    double value[8];
    const double* edge[8];
    for (int c = 0; c < 8; ++c) {
        const int cx = c & 1, cy = (c >> 1) & 1, cz = c >> 2;
        edge[c] = kEdges[corner_hash(seed, stage, octave, fx + cx, fy + cy, fz + cz) % 12];
        value[c] = edge[c][0] * (dx - cx) + edge[c][1] * (dy - cy) + edge[c][2] * (dz - cz);
    }
    const auto lerp = [](double a, double b, double t) { return a + (b - a) * t; };
    const auto blend = [&](const auto& of) {
        return lerp(lerp(lerp(of(0), of(1), u), lerp(of(2), of(3), u), v),
                    lerp(lerp(of(4), of(5), u), lerp(of(6), of(7), u), v), w);
    };
    NoiseSlope out;
    out.value = blend([&](int c) { return value[c]; });
    if constexpr (kWithSlope) {
        const double along_x = lerp(lerp(value[1] - value[0], value[3] - value[2], v),
                                    lerp(value[5] - value[4], value[7] - value[6], v), w);
        const double along_y = lerp(lerp(value[2] - value[0], value[3] - value[1], u),
                                    lerp(value[6] - value[4], value[7] - value[5], u), w);
        const double along_z = lerp(lerp(value[4] - value[0], value[5] - value[1], u),
                                    lerp(value[6] - value[2], value[7] - value[3], u), v);
        out.slope = {blend([&](int c) { return edge[c][0]; }) + fade_slope(dx) * along_x,
                     blend([&](int c) { return edge[c][1]; }) + fade_slope(dy) * along_y,
                     blend([&](int c) { return edge[c][2]; }) + fade_slope(dz) * along_z};
    }
    return out;
}

}  // namespace

double octave_noise(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p) {
    return lattice_noise<false>(seed, stage, octave, p).value;
}

NoiseSlope octave_noise_slope(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p) {
    return lattice_noise<true>(seed, stage, octave, p);
}

NoiseSlope stripes(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p, const Vec3& across) {
    const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const double dx = p.x - fx, dy = p.y - fy, dz = p.z - fz;
    const double u = fade(dx), v = fade(dy), w = fade(dz);
    // Every corner carries its own waves; near a corner its waves count most.
    double along = 0.0, beside = 0.0;
    for (int c = 0; c < 8; ++c) {
        const int cx = c & 1, cy = (c >> 1) & 1, cz = c >> 2;
        const double weight =
            (cx != 0 ? u : 1.0 - u) * (cy != 0 ? v : 1.0 - v) * (cz != 0 ? w : 1.0 - w);
        const double start =
            static_cast<double>(corner_hash(seed, stage, octave, fx + cx, fy + cy, fz + cz) >> 11) *
            0x1.0p-53;
        const double phase =
            2.0 * kPi *
            (start + (dx - cx) * across.x + (dy - cy) * across.y + (dz - cz) * across.z);
        along += weight * std::cos(phase);
        beside += weight * std::sin(phase);
    }
    // Where waves cancel, the result fades instead of jumping from side to side.
    const double size = std::sqrt(along * along + beside * beside + 0.01);
    return {along / size, across * (-2.0 * kPi * beside / size)};
}

double fractal_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves, double persistence) {
    double sum = 0.0, amplitude = 1.0, frequency = 1.0;
    for (int o = 0; o < octaves; ++o) {
        sum += amplitude * octave_noise(seed, stage, static_cast<uint64_t>(o), p * frequency);
        amplitude *= persistence;
        frequency *= 2.0;
    }
    return sum;
}

double ridged_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves) {
    double sum = 0.0, total = 0.0, amplitude = 1.0, frequency = 1.0;
    for (int o = 0; o < octaves; ++o) {
        const double value = octave_noise(seed, stage, static_cast<uint64_t>(o), p * frequency);
        const double crest = 1.0 / (1.0 + 4.0 * std::abs(value));
        sum += amplitude * crest * crest;
        total += amplitude;
        amplitude *= 0.5;
        frequency *= 2.0;
    }
    return sum / total;
}

Vec3 warped(uint64_t seed, const Vec3& p, double amount) {
    // Three unrelated parts of one noise field.
    const Vec3 q = p + Vec3{31.7, 11.3, 5.9}, r = p + Vec3{-17.1, 43.9, 23.3};
    return p + Vec3{fractal_noise(seed, Stage::warp, p, 3), fractal_noise(seed, Stage::warp, q, 3),
                    fractal_noise(seed, Stage::warp, r, 3)} *
                   amount;
}

int visible_octaves(double wavelength_km, double spacing_km, int most) {
    int octaves = 1;
    while (octaves < most && wavelength_km / 2.0 >= 2.0 * spacing_km) {
        wavelength_km /= 2.0;
        ++octaves;
    }
    return octaves;
}

}  // namespace worldgen
