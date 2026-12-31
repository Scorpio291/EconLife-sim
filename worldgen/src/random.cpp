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

// Gradient noise on the integer lattice, in about -1..1.
double lattice_noise(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p) {
    const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const double dx = p.x - fx, dy = p.y - fy, dz = p.z - fz;
    const auto fade = [](double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); };
    const double u = fade(dx), v = fade(dy), w = fade(dz);
    const auto corner = [&](int cx, int cy, int cz) {
        const auto ix = static_cast<uint64_t>(static_cast<int64_t>(fx) + cx) & 0x1FFFFFu;
        const auto iy = static_cast<uint64_t>(static_cast<int64_t>(fy) + cy) & 0x1FFFFFu;
        const auto iz = static_cast<uint64_t>(static_cast<int64_t>(fz) + cz) & 0x1FFFFFu;
        const uint64_t key = (ix << 42) | (iy << 21) | iz;
        const uint64_t h = random_u64(seed, stage, key, 1000 + octave);
        // The 12 edge directions of a cube, as in Perlin's improved noise.
        static constexpr double kEdges[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0},
                                                 {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
                                                 {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
        const double* e = kEdges[h % 12];
        return e[0] * (dx - cx) + e[1] * (dy - cy) + e[2] * (dz - cz);
    };
    const auto lerp = [](double a, double b, double t) { return a + (b - a) * t; };
    const double near = lerp(lerp(corner(0, 0, 0), corner(1, 0, 0), u),
                             lerp(corner(0, 1, 0), corner(1, 1, 0), u), v);
    const double far = lerp(lerp(corner(0, 0, 1), corner(1, 0, 1), u),
                            lerp(corner(0, 1, 1), corner(1, 1, 1), u), v);
    return lerp(near, far, w);
}

}  // namespace

double octave_noise(uint64_t seed, Stage stage, uint64_t octave, const Vec3& p) {
    return lattice_noise(seed, stage, octave, p);
}

double fractal_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves, double persistence) {
    double sum = 0.0, amplitude = 1.0, frequency = 1.0;
    for (int o = 0; o < octaves; ++o) {
        sum += amplitude * lattice_noise(seed, stage, static_cast<uint64_t>(o), p * frequency);
        amplitude *= persistence;
        frequency *= 2.0;
    }
    return sum;
}

double ridged_noise(uint64_t seed, Stage stage, const Vec3& p, int octaves) {
    double sum = 0.0, total = 0.0, amplitude = 1.0, frequency = 1.0;
    for (int o = 0; o < octaves; ++o) {
        const double value = lattice_noise(seed, stage, static_cast<uint64_t>(o), p * frequency);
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
