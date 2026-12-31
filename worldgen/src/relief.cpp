// Relief: how high the crust floats, where plates raise or sink it, and where
// the sea stands.

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

#include "random.h"
#include "stages.h"

namespace worldgen {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kKmPerMyrPerCmPerYear = 10.0;

// Isostasy: crust floats on the mantle in proportion to its thickness.
constexpr double kMantleDensity = 3300.0;       // kg/m3
constexpr double kContinentalDensity = 2830.0;  // Christensen and Mooney 1995
constexpr double kContinentalFloat = (kMantleDensity - kContinentalDensity) / kMantleDensity;
constexpr double kOceanicCrustKm = 7.0;
constexpr double kOceanicDensity = 2900.0;
constexpr double kOceanicFloat = (kMantleDensity - kOceanicDensity) / kMantleDensity;

constexpr double kContinentalCrustKm = 38.0;  // away from mountains and margins
// Continents stand on cold, heavy roots and ridges on hot mantle, so crust
// thickness alone overstates the step between them. Measured on Earth: ridge
// crests lie 2.6 km below the sea and continents average 0.8 km above it.
constexpr double kRidgeBelowContinentKm = 3.4;
constexpr double kMarginThinningKm = 18.0;  // stretched edge of a continent
constexpr double kMarginWidthKm = 130.0;

// A mountain belt stops rising when its own weight makes the crust flow. The
// stress crust can carry over geological time is of the order of 100-200 MPa.
constexpr double kCrustStrengthPa = 1.7e8;

// How long present boundaries have been working, as a round geological figure:
// India met Asia about 50 Myr ago, the high Andes are about 25 Myr old.
constexpr double kCollisionMyr = 40.0;
constexpr double kSubductionMyr = 25.0;
constexpr double kRiftMyr = 10.0;

constexpr double kCollisionHalfWidthKm = 450.0;
constexpr double kCordilleraOffsetKm = 200.0;  // volcanic front to trench, 150-300 km
constexpr double kCordilleraHalfWidthKm = 180.0;
// Most of the plate motion at a subduction zone goes into the mantle. The part
// taken up by squeezing the plate above is around a tenth.
constexpr double kUpperPlateShortening = 0.12;
constexpr double kRiftHalfWidthKm = 160.0;

constexpr double kTrenchDepthKm = 3.0;  // below the neighbouring sea floor
constexpr double kTrenchWidthKm = 90.0;
constexpr double kArcHeightKm = 5.5;  // volcanic pile above the sea floor
constexpr double kArcHalfWidthKm = 75.0;

double bell(double distance, double half_width) {
    const double x = distance / half_width;
    return std::exp(-x * x);
}

// Depth of the sea floor below a ridge crest as it cools: Stein and Stein's
// GDH1 model (1992), in km.
double cooling_subsidence_km(double age_myr) {
    if (age_myr < 20.0)
        return 0.365 * std::sqrt(age_myr);
    return 5.651 - 2.473 * std::exp(-0.0278 * age_myr) - 2.600;
}

// Marks every cell that is ocean when the sea stands at `level`.
double flood(const Grid& grid, const std::vector<double>& height, double level, double smallest,
             std::vector<uint8_t>& surface) {
    const std::size_t n = grid.size();
    surface.assign(n, static_cast<uint8_t>(Surface::land));
    std::vector<uint8_t> visited(n, 0);
    std::vector<uint32_t> members;
    double ocean_area = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        if (visited[i] != 0 || height[i] >= level)
            continue;
        members.assign(1, i);
        visited[i] = 1;
        double area = 0.0;
        for (std::size_t k = 0; k < members.size(); ++k) {
            const uint32_t a = members[k];
            area += grid.area_km2[a];
            for (uint32_t e = grid.first_neighbor[a]; e < grid.first_neighbor[a + 1]; ++e) {
                const uint32_t b = grid.neighbor[e];
                if (visited[b] == 0 && height[b] < level) {
                    visited[b] = 1;
                    members.push_back(b);
                }
            }
        }
        const bool ocean = area >= smallest;
        for (const uint32_t a : members)
            surface[a] = static_cast<uint8_t>(ocean ? Surface::ocean : Surface::basin);
        if (ocean)
            ocean_area += area;
    }
    return ocean_area;
}

}  // namespace

void build_relief(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    const uint64_t seed = spec.seed;
    const auto continental = [&](uint32_t i) {
        return layer.crust[i] == static_cast<uint8_t>(CrustType::continental);
    };
    const auto within_plate = [&](uint32_t a, uint32_t b) {
        return layer.plate[a] == layer.plate[b] ? grid.distance_km(a, b) : kInfinity;
    };
    const auto cells_on = [&](Boundary kind) {
        std::vector<uint32_t> out;
        for (uint32_t i = 0; i < n; ++i) {
            if (layer.boundary[i] == static_cast<uint8_t>(kind))
                out.push_back(i);
        }
        return out;
    };
    const NearestSource collision =
        nearest_source(grid, cells_on(Boundary::collision), within_plate);
    const NearestSource upper =
        nearest_source(grid, cells_on(Boundary::subduction_upper), within_plate);
    const NearestSource lower =
        nearest_source(grid, cells_on(Boundary::subduction_lower), within_plate);
    const NearestSource rift = nearest_source(grid, cells_on(Boundary::divergent), within_plate);

    std::vector<uint32_t> ocean_crust;
    for (uint32_t i = 0; i < n; ++i) {
        if (!continental(i))
            ocean_crust.push_back(i);
    }
    const NearestSource margin = nearest_source(
        grid, ocean_crust, [&](uint32_t a, uint32_t b) { return grid.distance_km(a, b); });

    const double strength_limit_km =
        kCrustStrengthPa / (kContinentalDensity * spec.planet.surface_gravity_ms2) / 1000.0;
    // Belts approach the height their weight allows; they never reach it.
    const auto supported = [&](double raised_km) {
        return strength_limit_km * (1.0 - std::exp(-raised_km / strength_limit_km));
    };
    const auto closing_km_per_myr = [&](uint32_t boundary_cell) {
        return std::abs(static_cast<double>(layer.closing_rate_cm_per_year[boundary_cell])) *
               kKmPerMyrPerCmPerYear;
    };

    layer.crust_thickness_km.resize(n);
    std::vector<double> height(n);  // km above an arbitrary common level
    for (uint32_t i = 0; i < n; ++i) {
        const auto noise_at = [&](double wavelength_km) {
            return grid.center[i] * (grid.radius_km / wavelength_km);
        };
        const double texture =
            0.45 + 1.1 * ridged_noise(seed, Stage::mountain_texture, noise_at(900.0), 4);
        double thickness;
        double h;
        if (continental(i)) {
            thickness = kContinentalCrustKm;
            if (margin.source[i] != kNoCell)
                thickness -= kMarginThinningKm * std::exp(-margin.distance[i] / kMarginWidthKm);
            thickness += 3.5 * fractal_noise(seed, Stage::crust_thickness, noise_at(2200.0), 5);
            // Worn-down belts of earlier collisions keep a thickened root.
            const double old_belt = ridged_noise(seed, Stage::old_mountains, noise_at(3500.0), 3);
            thickness += 14.0 * std::pow(old_belt, 4.0);

            // Squeezing a belt of width W by S thickens its crust by S / W.
            double thickened = 0.0;
            if (collision.source[i] != kNoCell) {
                const double shortening = closing_km_per_myr(collision.source[i]) * kCollisionMyr;
                // Both plates take half.
                thickened += thickness * 0.5 * shortening / (2.0 * kCollisionHalfWidthKm) *
                             bell(collision.distance[i], kCollisionHalfWidthKm);
            }
            if (upper.source[i] != kNoCell) {
                const double shortening =
                    closing_km_per_myr(upper.source[i]) * kSubductionMyr * kUpperPlateShortening;
                thickened += thickness * shortening / kCordilleraHalfWidthKm *
                             bell(upper.distance[i] - kCordilleraOffsetKm, kCordilleraHalfWidthKm);
            }
            const double raised = supported(thickened * texture * kContinentalFloat);
            double thinned = 0.0;
            if (rift.source[i] != kNoCell) {
                const double stretch = 1.0 + closing_km_per_myr(rift.source[i]) * kRiftMyr /
                                                 (2.0 * kRiftHalfWidthKm) *
                                                 bell(rift.distance[i], kRiftHalfWidthKm);
                thinned = thickness * (1.0 - 1.0 / stretch);
            }
            h = (thickness - thinned) * kContinentalFloat + raised;
            thickness += raised / kContinentalFloat - thinned;
        } else {
            thickness = kOceanicCrustKm;
            h = kContinentalCrustKm * kContinentalFloat - kRidgeBelowContinentKm -
                cooling_subsidence_km(static_cast<double>(layer.ocean_crust_age_myr[i]));
            if (upper.source[i] != kNoCell) {
                // Arc volcanoes stand apart, so the chain is broken into islands.
                const double chain = ridged_noise(seed, Stage::arc_texture, noise_at(500.0), 3);
                const double pile = 1.6 * chain * kArcHeightKm *
                                    bell(upper.distance[i] - kCordilleraOffsetKm, kArcHalfWidthKm);
                h += pile;
                thickness += pile / kOceanicFloat;
            }
        }
        if (lower.source[i] != kNoCell)
            h -= kTrenchDepthKm * bell(lower.distance[i], kTrenchWidthKm);
        h += 0.12 * fractal_noise(seed, Stage::fine_relief, noise_at(450.0), 3);
        height[i] = h;
        layer.crust_thickness_km[i] = static_cast<float>(thickness);
    }

    // Sea level is the one that leaves the requested share of the planet dry.
    double total_area = 0.0;
    for (const double a : grid.area_km2)
        total_area += a;
    const double wanted_ocean = (1.0 - spec.surface.land_fraction) * total_area;
    const double smallest = kSmallestOceanShare * total_area;
    double low = *std::min_element(height.begin(), height.end());
    double high = *std::max_element(height.begin(), height.end());
    double level = low;
    double best_miss = kInfinity;
    for (int round = 0; round < 40; ++round) {
        const double mid = 0.5 * (low + high);
        const double ocean = flood(grid, height, mid, smallest, layer.surface);
        const double miss = std::abs(ocean - wanted_ocean);
        if (miss < best_miss) {
            best_miss = miss;
            level = mid;
        }
        (ocean < wanted_ocean ? low : high) = mid;
    }
    const double ocean_area = flood(grid, height, level, smallest, layer.surface);

    PlanetSummary& s = atlas.summary;
    s.surface_area_km2 = total_area;
    s.land_fraction = 1.0 - ocean_area / total_area;
    s.max_elevation_m = -kInfinity;
    s.min_elevation_m = kInfinity;
    layer.elevation_m.resize(n);
    double land_height = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double metres = (height[i] - level) * 1000.0;
        layer.elevation_m[i] = static_cast<float>(metres);
        s.max_elevation_m = std::max(s.max_elevation_m, metres);
        s.min_elevation_m = std::min(s.min_elevation_m, metres);
        if (layer.surface[i] == static_cast<uint8_t>(Surface::ocean))
            s.ocean_volume_km3 += -metres / 1000.0 * grid.area_km2[i];
        else
            land_height += metres * grid.area_km2[i];
    }
    s.mean_land_elevation_m =
        ocean_area < total_area ? land_height / (total_area - ocean_area) : 0.0;
}

}  // namespace worldgen
