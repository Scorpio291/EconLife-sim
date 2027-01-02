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
constexpr double kMarginWidthKm = 120.0;    // typical; varies from about 50 to 300 km

// A mountain belt stops rising when its own weight makes the crust flow. The
// stress crust can carry over geological time is of the order of 100-200 MPa.
constexpr double kCrustStrengthPa = 1.7e8;

// How long present boundaries have been working, as a round geological figure:
// India met Asia about 50 Myr ago, the high Andes are about 25 Myr old.
constexpr double kCollisionMyr = 40.0;
constexpr double kSubductionMyr = 25.0;

constexpr double kBlendKm = 120.0;

constexpr double kCollisionHalfWidthKm = 450.0;
constexpr double kCordilleraOffsetKm = 200.0;  // volcanic front to trench, 150-300 km
constexpr double kCordilleraHalfWidthKm = 180.0;
// Most of the plate motion at a subduction zone goes into the mantle. The part
// taken up by squeezing the plate above is around a tenth.
constexpr double kUpperPlateShortening = 0.12;
// Plains sink beside a mountain belt, as the Ganges and Po plains did.
constexpr double kForelandDepthKm = 0.5;

constexpr double kTrenchDepthKm = 3.0;  // below the neighbouring sea floor
constexpr double kTrenchWidthKm = 90.0;
constexpr double kArcHeightKm = 5.5;  // volcanic pile above the sea floor
constexpr double kArcHalfWidthKm = 75.0;

// Rivers bury the sea floor beside continents. The pile fades out to sea and
// builds up over tens of millions of years (the continental rise).
constexpr double kSedimentRiseKm = 1.5;
constexpr double kSedimentReachKm = 350.0;
constexpr double kSedimentMyr = 50.0;

// Mantle plumes. Counts for Earth run from 40 to 50 hot spots.
constexpr double kPlumesPerKm2 = 45.0 / 510.0e6;
constexpr double kPlumeTrailMyr = 60.0;
constexpr double kVolcanoEveryMyr = 3.0;
constexpr double kVolcanoScatterKm = 70.0;  // volcanoes sit to either side of the line
constexpr double kVolcanoRadiusKm = 45.0;   // to 1/e of the height; Hawaii is near 50
constexpr double kVolcanoHeightKm = 9.0;    // Mauna Kea stands about 10 km above the floor
// A volcano grown too tall for its own weight slumps and spreads. Mauna Kea, 10 km
// from foot to top, is about as high as they get on Earth.
constexpr double kVolcanoLimitEarthKm = 10.0;
constexpr double kVolcanoWearMyr = 18.0;  // erosion and sinking plate
// A new plume's broad head floods the floor with a plateau, such as Kerguelen.
constexpr double kPlateauShare = 0.35;
constexpr double kPlateauHeightKm = 2.8;
constexpr double kPlateauRadiusKm = 380.0;

// The hot rock of a plume also lifts the plate above it, continents included: by 0.5 to
// 1.2 km over a width of 1000 to 1500 km (Crough 1983; King and Adam 2014 agree).
constexpr double kSwellLowKm = 0.5, kSwellHighKm = 1.2;
constexpr double kSwellNarrowKm = 1000.0, kSwellWideKm = 1500.0;
// A plume lives for about as long as the trails are followed here, and its head
// spreads out and lifts the land within some millions of years.
constexpr double kSwellRiseMyr = 5.0;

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

// How far hot rock below holds every cell up, in km, now and at each step back in time.
// The plumes stay in place and the plates drift over them, so land rises as it arrives.
std::array<std::vector<double>, kGorgeSteps + 1> swell_relief(const WorldSpec& spec,
                                                              const Grid& grid,
                                                              const WorldAtlas& atlas) {
    const uint64_t seed = spec.seed;
    const auto count = static_cast<uint64_t>(
        std::lround(kPlumesPerKm2 * 4.0 * kPi * grid.radius_km * grid.radius_km));
    struct Swell {
        Vec3 at;
        double height_km, half_width_km, age_myr;
    };
    std::vector<Swell> swells;
    for (uint64_t p = 0; p < count; ++p) {
        const auto between = [&](uint64_t k, double low, double high) {
            return low + (high - low) * random_unit(seed, Stage::swells, p, k);
        };
        // A bell has sunk to a tenth of its height 1.5 half widths out, so it looks 3 wide.
        swells.push_back(
            {random_direction(seed, Stage::plumes, p), between(0, kSwellLowKm, kSwellHighKm),
             between(1, kSwellNarrowKm, kSwellWideKm) / 3.0, between(2, 0.0, kPlumeTrailMyr)});
    }
    std::array<std::vector<double>, kGorgeSteps + 1> lift;
    for (std::size_t back = 0; back <= kGorgeSteps; ++back) {
        lift[back].assign(grid.size(), 0.0);
        const double ago = static_cast<double>(back) * kGorgeStepMyr;
        for (std::size_t i = 0; i < grid.size(); ++i) {
            const Plate& plate = atlas.plates[atlas.physical.plate[i]];
            const Vec3 axis{plate.axis_x, plate.axis_y, plate.axis_z};
            const double angle =
                -ago * plate.speed_cm_per_year * kKmPerMyrPerCmPerYear / grid.radius_km;
            const Vec3 here = grid.center[i];
            const Vec3 then = here * std::cos(angle) + cross(axis, here) * std::sin(angle) +
                              axis * (dot(axis, here) * (1.0 - std::cos(angle)));
            for (const Swell& s : swells) {
                if (s.age_myr <= ago)
                    continue;
                const double far = grid.radius_km * length(then - s.at);
                if (far < 4.0 * s.half_width_km)
                    lift[back][i] += s.height_km * bell(far, s.half_width_km) *
                                     (1.0 - std::exp((ago - s.age_myr) / kSwellRiseMyr));
            }
        }
    }
    return lift;
}

// Height that mantle plumes have added to the sea floor, in km.
//
// A plume stays put while its plate moves over it, so the volcanoes it built lie
// in a line along the plate's motion, older and lower the farther they are.
std::vector<double> plume_relief(const WorldSpec& spec, const Grid& grid, const WorldAtlas& atlas) {
    const uint64_t seed = spec.seed;
    std::vector<double> added(grid.size(), 0.0);
    std::vector<uint32_t> seen(grid.size(), kNoCell);
    uint32_t stamp = 0;

    // Adds shape(distance) to every cell within `reach_km` of a point.
    const auto deposit = [&](const Vec3& at, double reach_km, const auto& shape) {
        const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)) * 180.0 / kPi;
        const double lng = std::atan2(at.y, at.x) * 180.0 / kPi;
        std::vector<uint32_t> cells{find_cell(grid.cell, cell_at(lat, lng, spec.base_resolution))};
        seen[cells[0]] = stamp;
        for (std::size_t k = 0; k < cells.size(); ++k) {
            const uint32_t a = cells[k];
            added[a] += shape(a, grid.radius_km * angle_between(at, grid.center[a]));
            for (uint32_t e = grid.first_neighbor[a]; e < grid.first_neighbor[a + 1]; ++e) {
                const uint32_t b = grid.neighbor[e];
                if (seen[b] != stamp &&
                    grid.radius_km * angle_between(at, grid.center[b]) < reach_km) {
                    seen[b] = stamp;
                    cells.push_back(b);
                }
            }
        }
        ++stamp;
    };
    // A cell shows the average over its area: a cone narrower than the cell is
    // spread out and lowered so that its volume stays the same.
    const double seen_radius = std::hypot(kVolcanoRadiusKm, 0.5 * grid.spacing_km);
    const double spread = (kVolcanoRadiusKm / seen_radius) * (kVolcanoRadiusKm / seen_radius);

    const double surface = 4.0 * kPi * grid.radius_km * grid.radius_km;
    const auto count = static_cast<uint64_t>(std::lround(kPlumesPerKm2 * surface));
    const int octaves = visible_octaves(500.0, grid.spacing_km, 5);
    for (uint64_t p = 0; p < count; ++p) {
        const Vec3 source = random_direction(seed, Stage::plumes, p);
        const double lat = std::asin(source.z) * 180.0 / kPi;
        const double lng = std::atan2(source.y, source.x) * 180.0 / kPi;
        const uint16_t home =
            atlas.physical.plate[find_cell(grid.cell, cell_at(lat, lng, spec.base_resolution))];
        const Plate& plate = atlas.plates[home];
        const Vec3 axis{plate.axis_x, plate.axis_y, plate.axis_z};
        const double turn_per_myr =
            plate.speed_cm_per_year * kKmPerMyrPerCmPerYear / grid.radius_km;
        const double strength = 0.35 + 0.75 * random_unit(seed, Stage::plumes, p, 1);
        Vec3 oldest = source;
        for (uint64_t v = 0; static_cast<double>(v) * kVolcanoEveryMyr < kPlumeTrailMyr; ++v) {
            const double age =
                (static_cast<double>(v) + random_unit(seed, Stage::plumes, p, 500 + v)) *
                kVolcanoEveryMyr;
            // Rodrigues' rotation about the plate's axis.
            const double angle = turn_per_myr * age;
            const Vec3 at =
                normalized(source * std::cos(angle) + cross(axis, source) * std::sin(angle) +
                           axis * (dot(axis, source) * (1.0 - std::cos(angle))));
            const uint32_t cell = find_cell(
                grid.cell, cell_at(std::asin(std::clamp(at.z, -1.0, 1.0)) * 180.0 / kPi,
                                   std::atan2(at.y, at.x) * 180.0 / kPi, spec.base_resolution));
            if (atlas.physical.plate[cell] != home)
                break;  // carried off this plate and lost at its edge
            oldest = at;
            const double u = random_unit(seed, Stage::plumes, p, 100 + v);
            const double vigour = 0.1 + 1.3 * u * u;  // most are small, a few are giants
            const double height =
                kVolcanoHeightKm * strength * vigour * std::exp(-age / kVolcanoWearMyr) * spread;
            deposit(at, 3.0 * seen_radius,
                    [&](uint32_t, double d) { return height * bell(d, seen_radius); });
        }
        if (random_unit(seed, Stage::plumes, p, 2) < kPlateauShare) {
            const double radius =
                kPlateauRadiusKm * (0.6 + 0.8 * random_unit(seed, Stage::plumes, p, 3));
            deposit(oldest, 1.8 * radius, [&](uint32_t cell, double d) {
                const double ragged =
                    d + 0.5 * radius *
                            fractal_noise(seed, Stage::plateau_shape,
                                          grid.center[cell] * (grid.radius_km / 500.0), octaves);
                // Flat-topped, with a slope about a quarter of the radius wide.
                return kPlateauHeightKm / (1.0 + std::exp((ragged / radius - 0.8) / 0.08));
            });
        }
    }
    // Neighbouring volcanoes on a slow plate merge into one pile, which its own
    // weight holds down in the same way as mountains.
    const double limit = kVolcanoLimitEarthKm * 9.81 / spec.planet.surface_gravity_ms2;
    for (double& km : added)
        km = limit * (1.0 - std::exp(-km / limit));
    return added;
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

Traces build_relief(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    const uint64_t seed = spec.seed;
    const auto continental = [&](uint32_t i) {
        return layer.crust[i] == static_cast<uint8_t>(CrustType::continental);
    };
    const auto within_plate = [&](uint32_t a, uint32_t b) {
        return layer.plate[a] == layer.plate[b];
    };
    const auto anywhere = [](uint32_t, uint32_t) { return true; };
    const auto cells_on = [&](Boundary kind) {
        std::vector<uint32_t> out;
        for (uint32_t i = 0; i < n; ++i) {
            if (layer.boundary[i] == static_cast<uint8_t>(kind))
                out.push_back(i);
        }
        return out;
    };
    const NearestSource collision = nearest_source(grid, cells_on(Boundary::collision), anywhere);
    const NearestSource upper =
        nearest_source(grid, cells_on(Boundary::subduction_upper), within_plate);
    const NearestSource lower =
        nearest_source(grid, cells_on(Boundary::subduction_lower), within_plate);
    const NearestSource rift = nearest_source(grid, cells_on(Boundary::divergent), anywhere);

    std::vector<uint32_t> sea_floor, continents;
    for (uint32_t i = 0; i < n; ++i)
        (continental(i) ? continents : sea_floor).push_back(i);
    const NearestSource to_sea_floor = nearest_source(grid, sea_floor, anywhere);
    const NearestSource to_continent = nearest_source(grid, continents, anywhere);
    const std::vector<double> plume = plume_relief(spec, grid, atlas);

    const double strength_limit_km =
        kCrustStrengthPa / (kContinentalDensity * spec.planet.surface_gravity_ms2) / 1000.0;
    // Belts approach the height their weight allows; they never reach it.
    const auto supported = [&](double raised_km) {
        return strength_limit_km * (1.0 - std::exp(-raised_km / strength_limit_km));
    };
    // Speed at the nearest boundary, blended over the distance at which crust
    // acts as one block. Unblended it jumps where one source hands over to the
    // next, which cuts straight scars through mountains.
    const auto boundary_speed = [&](const NearestSource& nearest) {
        std::vector<double> speed(n, -1.0);
        for (std::size_t i = 0; i < n; ++i) {
            if (nearest.source[i] != kNoCell)
                speed[i] = std::abs(static_cast<double>(
                               layer.closing_rate_cm_per_year[nearest.source[i]])) *
                           kKmPerMyrPerCmPerYear;
        }
        // Averaging a cell with its six neighbours spreads by 3/7 of the spacing
        // squared each round.
        const double rounds = kBlendKm * kBlendKm / (3.0 / 7.0 * grid.spacing_km * grid.spacing_km);
        std::vector<double> next(n);
        for (long k = std::lround(rounds); k > 0; --k) {
            for (std::size_t i = 0; i < n; ++i) {
                double sum = speed[i];
                int count = 1;
                for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
                    if (speed[i] >= 0.0 && speed[grid.neighbor[e]] >= 0.0) {
                        sum += speed[grid.neighbor[e]];
                        ++count;
                    }
                }
                next[i] = sum / count;
            }
            speed.swap(next);
        }
        return speed;
    };
    const std::vector<double> collision_speed = boundary_speed(collision);
    const std::vector<double> upper_speed = boundary_speed(upper);
    // How far the plates have moved apart at each rift, as far as the crust can follow.
    std::vector<double> parted_km(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const uint32_t at = rift.source[i];
        if (at == kNoCell)
            continue;
        uint16_t other = layer.plate[at];
        for (uint32_t e = grid.first_neighbor[at]; e < grid.first_neighbor[at + 1]; ++e)
            if (layer.plate[grid.neighbor[e]] != layer.plate[at])
                other = layer.plate[grid.neighbor[e]];
        const double km = -static_cast<double>(layer.closing_rate_cm_per_year[at]) *
                          kKmPerMyrPerCmPerYear * moving_myr(seed, layer.plate[at], other);
        parted_km[i] = std::clamp(km, 0.0, kBreaksAfterKm);
    }
    parted_km = spread(grid, std::move(parted_km), kBlendKm);

    const auto octaves = [&](double wavelength_km, int most) {
        return visible_octaves(wavelength_km, grid.spacing_km, most);
    };
    const int texture_octaves = octaves(800.0, 6);
    const int belt_octaves = octaves(1100.0, 5);
    const int margin_octaves = octaves(1800.0, 6);
    const int thickness_octaves = octaves(2200.0, 8);
    const int old_octaves = octaves(3000.0, 5);
    const int chain_octaves = octaves(500.0, 4);
    const int fine_octaves = octaves(450.0, 5);

    layer.crust_thickness_km.resize(n);
    Traces traces;
    for (std::vector<double>* t : {&traces.arc, &traces.squeezed, &traces.old_belt,
                                   &traces.stretched, &traces.foreland, &traces.margin})
        t->assign(n, 0.0);
    traces.plume_km = plume;
    const auto swell = swell_relief(spec, grid, atlas);
    for (std::size_t k = 0; k < kGorgeSteps; ++k) {
        traces.risen_m[k].resize(n);
        for (std::size_t i = 0; i < n; ++i)
            traces.risen_m[k][i] =
                1000.0 * (swell[kGorgeSteps - 1 - k][i] - swell[kGorgeSteps - k][i]);
    }
    std::vector<double> height(n);  // km above an arbitrary common level
    for (uint32_t i = 0; i < n; ++i) {
        const auto noise_at = [&](double wavelength_km) {
            return grid.center[i] * (grid.radius_km / wavelength_km);
        };
        // Belts and rifts wander off the plate boundary and swell and narrow
        // along it, since real crust is uneven. 1 is the typical width.
        const double wander_km =
            110.0 * fractal_noise(seed, Stage::belt_shape, noise_at(1100.0), belt_octaves, 0.6);
        const double width =
            std::exp(0.9 * fractal_noise(seed, Stage::belt_shape, noise_at(1700.0), 2));
        const Vec3 bent = warped(seed, noise_at(800.0), 0.35);
        const double texture =
            0.3 + 1.5 * ridged_noise(seed, Stage::mountain_texture, bent, texture_octaves);
        double thickness;
        double h;
        if (continental(i)) {
            thickness = kContinentalCrustKm;
            if (to_sea_floor.source[i] != kNoCell) {
                const double margin_width =
                    kMarginWidthKm *
                    std::exp(1.5 * fractal_noise(seed, Stage::margin_shape, noise_at(1800.0),
                                                 margin_octaves, 0.6));
                traces.margin[i] = std::exp(-to_sea_floor.distance[i] / margin_width);
                thickness -= kMarginThinningKm * traces.margin[i];
            }
            thickness += 4.0 * fractal_noise(seed, Stage::crust_thickness, noise_at(2200.0),
                                             thickness_octaves, 0.55);
            // Worn-down belts of earlier collisions keep a thickened root. They
            // survive in some regions and are planed off in others.
            const double region = fractal_noise(seed, Stage::old_mountains, noise_at(4200.0), 2);
            const double kept = 1.0 / (1.0 + std::exp(-9.0 * (region - 0.05)));
            const double old_belt = ridged_noise(seed, Stage::old_mountains,
                                                 warped(seed, noise_at(3000.0), 0.3), old_octaves);
            traces.old_belt[i] = kept * std::pow(old_belt, 2.5) * texture;
            thickness += 11.0 * traces.old_belt[i];

            // Squeezing a belt of width W by S thickens its crust by S / W.
            double thickened = 0.0;
            double edge = 0.0;  // where the belt's weight bends the plate beside it
            if (collision.source[i] != kNoCell) {
                const double half_width = kCollisionHalfWidthKm * width;
                const double d = collision.distance[i] + wander_km;
                const double shortening = collision_speed[i] * kCollisionMyr;
                // Both plates take half.
                const double strain = 0.5 * shortening / (2.0 * half_width);
                thickened += thickness * strain * bell(d, half_width);
                edge += std::min(1.0, strain) * bell(d - 1.9 * half_width, 0.45 * half_width);
            }
            const double thickened_by_collision = thickened;
            if (upper.source[i] != kNoCell) {
                const double half_width = kCordilleraHalfWidthKm * width;
                const double d = upper.distance[i] + wander_km - kCordilleraOffsetKm;
                const double shortening = upper_speed[i] * kSubductionMyr * kUpperPlateShortening;
                const double strain = shortening / half_width;
                thickened += thickness * strain * bell(d, half_width);
                traces.arc[i] = bell(d, 0.6 * half_width);
                edge += std::min(1.0, strain) * bell(d - 2.0 * half_width, 0.5 * half_width);
            }
            const double raised = supported(thickened * texture * kContinentalFloat);
            traces.squeezed[i] = raised / strength_limit_km;
            if (thickened > 0.0) {
                const double since =
                    thickened_by_collision > 0.5 * thickened ? kCollisionMyr : kSubductionMyr;
                for (std::vector<double>& step : traces.risen_m)
                    step[i] += 1000.0 * raised * kGorgeStepMyr / since;
            }
            traces.foreland[i] = edge;
            double thinned = 0.0;
            if (rift.source[i] != kNoCell) {
                const double half_width = 0.5 * kRiftWidthKm * width;
                traces.stretched[i] = parted_km[i] / kRiftWidthKm *
                                      bell(rift.distance[i] + 0.6 * wander_km, half_width);
                thinned = thickness * traces.stretched[i];
            }
            h = (thickness - thinned) * kContinentalFloat + raised - kForelandDepthKm * edge;
            thickness += raised / kContinentalFloat - thinned;
        } else {
            const auto age = static_cast<double>(layer.ocean_crust_age_myr[i]);
            thickness = kOceanicCrustKm;
            h = kContinentalCrustKm * kContinentalFloat - kRidgeBelowContinentKm -
                cooling_subsidence_km(age);
            if (to_continent.source[i] != kNoCell) {
                // A trench swallows the sediment before it can pile up.
                const double trapped =
                    lower.source[i] != kNoCell ? bell(lower.distance[i], 400.0) : 0.0;
                h += kSedimentRiseKm * (1.0 - trapped) * (1.0 - std::exp(-age / kSedimentMyr)) *
                     std::exp(-to_continent.distance[i] / kSedimentReachKm);
            }
            if (upper.source[i] != kNoCell) {
                // Arc volcanoes stand apart, so the chain is broken into islands.
                const double chain =
                    ridged_noise(seed, Stage::arc_texture, noise_at(500.0), chain_octaves);
                const double pile = 1.7 * chain * kArcHeightKm *
                                    bell(upper.distance[i] + 0.35 * wander_km - kCordilleraOffsetKm,
                                         kArcHalfWidthKm);
                traces.arc[i] = std::min(1.0, pile / kArcHeightKm);
                h += pile;
                thickness += pile / kOceanicFloat;
            }
            h += plume[i];
            thickness += plume[i] / kOceanicFloat;
        }
        h += swell[0][i];
        if (lower.source[i] != kNoCell)
            h -= kTrenchDepthKm * bell(lower.distance[i], kTrenchWidthKm);
        h += 0.18 * fractal_noise(seed, Stage::fine_relief, noise_at(450.0), fine_octaves, 0.6);
        height[i] = h;
        layer.crust_thickness_km[i] = static_cast<float>(thickness);
    }

    // Sea level is the one that leaves the requested share of the planet dry.
    double total_area = 0.0;
    for (const double a : grid.area_km2)
        total_area += a;
    const double wanted_ocean = (1.0 - spec.surface.land_fraction) * total_area;
    const double smallest = kSmallestOceanShare * total_area;
    double low = kInfinity;
    double high = -kInfinity;
    for (const double h : height) {
        low = std::min(low, h);
        high = std::max(high, h);
    }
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
    return traces;
}

}  // namespace worldgen
