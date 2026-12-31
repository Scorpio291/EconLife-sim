#include "worldgen/terrain.h"

#include <h3api.h>

#include <algorithm>
#include <cmath>

#include "grid.h"
#include "random.h"

namespace worldgen {

namespace {

// How fast hills shrink with their width. Measured landscapes have a Hurst
// exponent of about 0.7 to 0.8: halving the width leaves 0.6 of the height.
constexpr double kHurst = 0.8;
// The noise swings by about this much, root mean square, over half a wave.
constexpr double kNoiseSwing = 0.38;
// Even plains roll by some tens of metres from one cell to the next.
constexpr double kPlainsRoughnessM = 50.0;
// Hills no wider than this look the same from any map the viewer can draw.
constexpr int kMostOctaves = 14;

Vec3 vec(const std::array<double, 3>& a) {
    return {a[0], a[1], a[2]};
}

}  // namespace

Terrain::Terrain(const WorldAtlas& atlas) : atlas_(&atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    const double radius = atlas.spec.planet.radius_km;
    center_.assign(n, {0.0, 0.0, 0.0});
    around_.assign(n, {});
    slope_.assign(n, {0.0, 0.0, 0.0});
    reach_.resize(n);
    roughness_m_.resize(n);
    can_flood_.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const double lat = static_cast<double>(p.latitude_deg[i]) * kPi / 180.0;
        const double lng = static_cast<double>(p.longitude_deg[i]) * kPi / 180.0;
        center_[i] = {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
        // Neighbouring hexagons of area A have centres sqrt(2 A / sqrt 3) apart.
        const double spacing = std::sqrt(2.0 * p.area_km2[i] / std::sqrt(3.0));
        spacing_km_ += spacing / static_cast<double>(n);
        // Short of the second ring, so cells outside the ring never matter.
        reach_[i] = 1.15 * spacing / radius;

        around_[i].fill(kNoCell);
        around_[i][0] = static_cast<uint32_t>(i);
        H3Index disk[7] = {};
        if (gridDisk(p.cell[i], 1, disk) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::size_t next = 1;
        for (const H3Index c : disk) {
            if (c != 0 && c != p.cell[i])
                around_[i][next++] = find_cell(p.cell, c);
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        // The slope through the neighbours. They stand evenly around the cell, so
        // the least-squares plane is a plain sum.
        const Vec3 here = vec(center_[i]);
        Vec3 sum;
        double square = 0.0, height_square = 0.0;
        int count = 0;
        for (std::size_t k = 1; k < 7; ++k) {
            const uint32_t c = around_[i][k];
            if (c == kNoCell)
                continue;
            const Vec3 step = vec(center_[c]) - here;
            const double rise =
                static_cast<double>(p.elevation_m[c]) - static_cast<double>(p.elevation_m[i]);
            sum = sum + step * rise;
            square += dot(step, step);
            height_square += rise * rise;
            ++count;
            if (p.surface[c] == static_cast<uint8_t>(Surface::ocean))
                can_flood_[i] = 1;
        }
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            can_flood_[i] = 1;
        if (p.surface[i] == static_cast<uint8_t>(Surface::basin))
            can_flood_[i] = 0;
        sum = sum * (2.0 / square);
        slope_[i] = {sum.x, sum.y, sum.z};
        roughness_m_[i] = std::hypot(kPlainsRoughnessM, std::sqrt(height_square / count));
    }
}

GroundPoint Terrain::at(double latitude_deg, double longitude_deg, double spacing_km,
                        uint32_t near_cell) const {
    const double lat = latitude_deg * kPi / 180.0, lng = longitude_deg * kPi / 180.0;
    return at_direction(std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat),
                        spacing_km, near_cell);
}

GroundPoint Terrain::at_direction(double x, double y, double z, double spacing_km,
                                  uint32_t near_cell) const {
    const Vec3 point{x, y, z};
    GroundPoint out;
    // Walk to the nearest centre, always to the closest neighbour.
    uint32_t cell = near_cell;
    double best = dot(point, vec(center_[cell]));
    for (bool moved = true; moved;) {
        moved = false;
        for (const uint32_t c : around_[cell]) {
            if (c != kNoCell && dot(point, vec(center_[c])) > best) {
                best = dot(point, vec(center_[c]));
                cell = c;
                moved = true;
                break;
            }
        }
    }
    out.cell = cell;

    // Each cell carries its own height and slope; close to a centre that cell
    // counts most. The result has no steps, no kinks and no flat hexagons.
    double weight = 0.0, height = 0.0, rough = 0.0, open = 0.0;
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double t = 1.0 - dot(step, step) / (reach_[c] * reach_[c]);
        if (t <= 0.0)
            continue;
        const double w = t * t * t;
        weight += w;
        height +=
            w * (static_cast<double>(atlas_->physical.elevation_m[c]) + dot(vec(slope_[c]), step));
        rough += w * roughness_m_[c];
        open += w * can_flood_[c];
    }
    height /= weight;
    rough /= weight;
    open /= weight;

    // Detail starts at waves as wide as a cell, which the atlas cannot hold.
    const double radius = atlas_->spec.planet.radius_km;
    const uint64_t seed = atlas_->spec.seed;
    double wavelength = 2.0 * spacing_km_;
    double amplitude = rough / kNoiseSwing * std::pow(0.5, kHurst);
    // Bending the pattern makes ridges branch and curve like real ones.
    const Vec3 bent =
        warped(seed, point * (radius / (3.0 * spacing_km_)), 0.1) * (3.0 * spacing_km_ / radius);
    // In steep country the detail is ridges and valleys, in flat country swells.
    const double steep = rough / (rough + 250.0);
    double detail = 0.0;
    double carry = 1.0;
    for (int o = 0; o < kMostOctaves; ++o) {
        wavelength *= 0.5;
        amplitude *= std::pow(0.5, kHurst);
        // Waves fade in between four and two sample steps, so nothing pops.
        const double shown = std::clamp(wavelength / (2.0 * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        const double value = octave_noise(seed, Stage::terrain_detail, static_cast<uint64_t>(o),
                                          bent * (radius / wavelength));
        const double crest = 1.0 - std::min(1.0, 2.0 * std::sqrt(value * value + 0.0025));
        const double shape = (1.0 - steep) * value + steep * (crest * crest - 0.37);
        detail += shown * amplitude * carry * shape;
        // Small hills stand on the ridges; valley floors fill up and stay smooth.
        carry = std::pow(carry, 0.7) * std::clamp(0.85 + 1.5 * shape, 0.25, 1.4);
    }
    out.elevation_m = height + detail;

    // Only ground beside the ocean can be under it. Farther in, low ground stays
    // dry; the limit sinks gradually so that it draws no line of its own.
    out.sea = open > 0.0 && out.elevation_m < -4000.0 * (1.0 - open) * (1.0 - open);
    return out;
}

}  // namespace worldgen
