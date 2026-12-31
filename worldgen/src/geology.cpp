// Geology: which rock a cell is made of, what has shaped it, and where that has
// left ore, fuel and salt.

#include <h3api.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include "random.h"
#include "stages.h"

namespace worldgen {

namespace {

// How strongly something must have acted on a cell to count, on the scales of
// Traces.
constexpr double kArcCounts = 0.35;
constexpr double kSqueezeCounts = 0.22;
constexpr double kOldBeltCounts = 0.18;
constexpr double kStretchCounts = 0.06;
constexpr double kMarginCounts = 0.35;
constexpr double kForelandCounts = 0.15;
constexpr double kPlumeCountsKm = 1.0;

// Layers of sand and mud, in km. Most dry land carries some, about 2 km on
// average; it is thickest where the crust sank and was filled as it went.
constexpr double kLowlandSedimentKm = 1.6;
constexpr double kSagKm = 3.0;          // wide hollows inside continents
constexpr double kForelandKm = 5.0;     // Alberta and the Ganges plain: 4 to 6
constexpr double kMarginKm = 7.0;       // quiet edges of continents: 5 to 12
constexpr double kStretchKm = 14.0;     // a rift stretched to 1.4 times: about 4
constexpr double kCoverCountsKm = 0.6;  // less than this and the rock below shows

// Bodies of one kind lie in clusters, some hundred kilometres across.
constexpr double kDistrictKm = 1100.0;
// Bell curves are cut here, so no deposit is absurdly large or rich.
constexpr double kMostSigma = 2.6;

double part(double value) {
    return std::clamp(value, 0.0, 1.0);
}

// Water carried from mountain belts, as a share of what a river carries.
std::vector<double> share_from_belts(const PhysicalLayer& layer) {
    const std::size_t n = layer.cell.size();
    std::vector<double> all(n), belts(n);
    std::vector<uint32_t> feeders(n, 0);
    constexpr unsigned kBelts = kVolcanicArc | kMountainBelt | kOldBelt;
    for (std::size_t i = 0; i < n; ++i) {
        all[i] = layer.area_km2[i];
        belts[i] = (layer.setting[i] & kBelts) != 0u ? layer.area_km2[i] : 0.0;
        if (layer.downstream[i] != kNowhere)
            ++feeders[layer.downstream[i]];
    }
    std::vector<uint32_t> ready;
    for (uint32_t i = 0; i < n; ++i) {
        if (feeders[i] == 0)
            ready.push_back(i);
    }
    for (std::size_t k = 0; k < ready.size(); ++k) {
        const uint32_t i = ready[k], down = layer.downstream[i];
        if (down == kNowhere)
            continue;
        all[down] += all[i];
        belts[down] += belts[i];
        if (--feeders[down] == 0)
            ready.push_back(down);
    }
    for (std::size_t i = 0; i < n; ++i)
        belts[i] /= all[i];
    return belts;
}

// Height of the lowest point that a cell without a way to the sea drains to.
// NaN where the water does reach the sea.
std::vector<double> closed_basin_floor(const PhysicalLayer& layer) {
    const std::size_t n = layer.cell.size();
    constexpr double kOpen = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> floor(n, kOpen);
    std::vector<uint8_t> known(n, 0);
    std::vector<uint32_t> path;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t at = i;
        path.clear();
        while (known[at] == 0) {
            known[at] = 1;
            path.push_back(at);
            if (layer.downstream[at] == kNowhere) {
                if (layer.surface[at] != static_cast<uint8_t>(Surface::ocean))
                    floor[at] = static_cast<double>(layer.water_level_m[at]);
                break;
            }
            at = layer.downstream[at];
        }
        const double found = floor[at];
        for (const uint32_t c : path)
            floor[c] = found;
    }
    return floor;
}

}  // namespace

void build_geology(const WorldSpec& spec, const Grid& grid, const Traces& traces,
                   WorldAtlas& atlas) {
    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    const uint64_t seed = spec.seed;
    layer.rock.resize(n);
    layer.rock_age_myr.resize(n);
    layer.sediment_km.resize(n);
    layer.setting.assign(n, 0);

    // 0..1 with even odds, changing over `km`.
    const auto drift = [&](uint32_t i, double km, double shift) {
        const Vec3 p = grid.center[i] * (grid.radius_km / km) + Vec3{shift, -shift, 2.0 * shift};
        const int octaves = visible_octaves(km, grid.spacing_km, 6);
        return 1.0 / (1.0 + std::exp(-4.5 * fractal_noise(seed, Stage::rock, p, octaves)));
    };

    for (uint32_t i = 0; i < n; ++i) {
        const bool sea = layer.surface[i] == static_cast<uint8_t>(Surface::ocean);
        const bool continental = layer.crust[i] == static_cast<uint8_t>(CrustType::continental);
        const auto height = static_cast<double>(layer.elevation_m[i]);
        const auto t = static_cast<double>(layer.temperature_c[i]);
        const auto rain = static_cast<double>(layer.precipitation_mm[i]);
        const double arc = traces.arc[i], squeezed = traces.squeezed[i],
                     old_belt = traces.old_belt[i], stretched = traces.stretched[i],
                     foreland = traces.foreland[i], margin = traces.margin[i];
        unsigned setting = 0;
        const auto when = [&setting](bool holds, Setting bit) {
            if (holds)
                setting |= bit;
        };
        Rock rock = Rock::sea_floor;
        double age = static_cast<double>(layer.ocean_crust_age_myr[i]);
        double sediment = 0.0;
        when(arc > kArcCounts, kVolcanicArc);
        when(traces.plume_km[i] > kPlumeCountsKm, kHotSpot);
        if (!continental) {
            if ((setting & (kVolcanicArc | kHotSpot)) != 0u) {
                rock = Rock::volcanic;
                age = std::min(age, 40.0 * drift(i, 900.0, 3.0));
            }
            when(layer.boundary[i] == static_cast<uint8_t>(Boundary::divergent), kSpreadingRidge);
            when(age > 20.0 && height < -3500.0, kDeepSea);
            // Dust and shells settle at a few metres in a million years.
            sediment = 0.003 * static_cast<double>(layer.ocean_crust_age_myr[i]);
        } else {
            when(squeezed > kSqueezeCounts, kMountainBelt);
            when(old_belt > kOldBeltCounts, kOldBelt);
            when(stretched > kStretchCounts, kRift);
            when(foreland > kForelandCounts, kForeland);
            when(margin > kMarginCounts && arc < 0.05 && squeezed < 0.1, kMargin);
            when(setting == 0u, kStableInterior);

            const double lowland = part((700.0 - height) / 700.0);
            const double sag = part(3.0 * (drift(i, 1500.0, 7.0) - 0.6));
            sediment = (kLowlandSedimentKm * lowland + kSagKm * sag * lowland +
                        kForelandKm * part(foreland) + kMarginKm * margin * margin +
                        kStretchKm * stretched) *
                           (0.35 + 1.3 * drift(i, 700.0, 13.0)) -
                       6.0 * squeezed - 3.0 * old_belt - 3.0 * arc;
            sediment = std::max(0.0, sediment);
            if (arc > kArcCounts && drift(i, 400.0, 17.0) < 0.55 + 0.6 * arc) {
                rock = Rock::volcanic;
                age = 1.0 + 70.0 * drift(i, 900.0, 3.0);
            } else if (sediment > kCoverCountsKm) {
                rock = drift(i, 600.0, 19.0) > 0.66 ? Rock::limestone : Rock::sandstone;
                // Most layers are young, but some old ones were never disturbed.
                const double u = drift(i, 1300.0, 23.0);
                const bool ancient = (setting & kStableInterior) != 0u && u > 0.86;
                age = ancient ? 700.0 + 12000.0 * (u - 0.86) : 5.0 + 640.0 * u * u;
            } else if ((setting & (kMountainBelt | kOldBelt)) != 0u) {
                rock = Rock::folded;
                const double u = drift(i, 2500.0, 29.0);
                age = (setting & kMountainBelt) != 0u ? 10.0 + 90.0 * u : 250.0 + 2200.0 * u * u;
            } else {
                rock = Rock::shield;
                age = 900.0 + 2700.0 * drift(i, 2500.0, 29.0);
            }
            if (!sea) {
                when(t > 19.0 && rain > 1000.0 && height < 1500.0 && squeezed < 0.5, kWeathered);
            }
        }
        layer.rock[i] = static_cast<uint8_t>(rock);
        layer.rock_age_myr[i] = static_cast<float>(age);
        layer.sediment_km[i] = static_cast<float>(sediment);
        layer.setting[i] = static_cast<uint16_t>(setting);
    }

    const std::vector<double> from_belts = share_from_belts(layer);
    const std::vector<double> basin_floor = closed_basin_floor(layer);
    for (uint32_t i = 0; i < n; ++i) {
        if (layer.surface[i] == static_cast<uint8_t>(Surface::ocean))
            continue;
        const auto height = static_cast<double>(layer.elevation_m[i]);
        const auto t = static_cast<double>(layer.temperature_c[i]);
        const auto rain = static_cast<double>(layer.precipitation_mm[i]);
        double steepest = 0.0;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            steepest = std::max(
                steepest,
                std::abs(static_cast<double>(layer.elevation_m[grid.neighbor[e]]) - height) /
                    grid.distance_km(i, grid.neighbor[e]));  // m a km
        unsigned setting = layer.setting[i];
        if (basin_floor[i] == basin_floor[i] && height < basin_floor[i] + 400.0 && rain < 600.0)
            setting |= kSaltBasin;
        if (static_cast<double>(layer.discharge_m3s[i]) > 15.0 && from_belts[i] > 0.15)
            setting |= kRiverGravel;
        if (t > -3.0 && t < 11.0 && rain > 550.0 && steepest < 4.0)
            setting |= kBog;
        layer.setting[i] = static_cast<uint16_t>(setting);
    }
}

namespace {

uint64_t hash_of(const std::string& text) {
    uint64_t h = 0;
    for (const char c : text)
        h = mix(h ^ static_cast<uint64_t>(static_cast<unsigned char>(c)));
    return h;
}

// How long ago rock can hold what this life leaves; 0 if it never lived.
double life_began(const LifeSpec& life, DepositType::Life kind) {
    switch (kind) {
        case DepositType::Life::photosynthesis:
            return life.photosynthesis_myr_ago;
        case DepositType::Life::sea_life:
            return life.sea_life_myr_ago;
        case DepositType::Life::land_plants:
            return life.land_plants_myr_ago;
        case DepositType::Life::none:
            break;
    }
    return 1.0e9;
}

// Coarse H3 cells, which every grid has: base_resolution is 2 or more.
constexpr int kRegionResolution = 2;

uint64_t parent_cell(uint64_t cell, int resolution) {
    H3Index parent = 0;
    if (cellToParent(cell, resolution, &parent) != E_SUCCESS)
        throw WorldGenError("H3 failed: cellToParent");
    return parent;
}

struct Region {
    uint64_t cell = 0;
    Vec3 center, side;       // unit vectors at right angles
    double cos_reach = 1.0;  // cosine of the angle from the centre to the farthest corner
};

Region region_around(uint64_t cell) {
    const auto direction = [](const LatLng& at) {
        const double c = std::cos(at.lat);
        return Vec3{c * std::cos(at.lng), c * std::sin(at.lng), std::sin(at.lat)};
    };
    Region out;
    out.cell = parent_cell(cell, kRegionResolution);
    LatLng center{};
    CellBoundary corners{};
    if (cellToLatLng(out.cell, &center) != E_SUCCESS ||
        cellToBoundary(out.cell, &corners) != E_SUCCESS)
        throw WorldGenError("H3 failed: cellToBoundary");
    out.center = direction(center);
    for (int i = 0; i < corners.numVerts; ++i)
        out.cos_reach = std::min(out.cos_reach, dot(out.center, direction(corners.verts[i])));
    out.side = normalized(cross(
        out.center, std::abs(out.center.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}));
    return out;
}

}  // namespace

bool can_form(const DepositType& type, const WorldSpec& spec, const PhysicalLayer& layer,
              std::size_t cell) {
    const auto age = static_cast<double>(layer.rock_age_myr[cell]);
    const double life = life_began(spec.life, type.life);
    if (type.settings != 0 && (type.settings & layer.setting[cell]) == 0)
        return false;
    if (type.rocks != 0 && (type.rocks >> layer.rock[cell] & 1) == 0)
        return false;
    if (type.where != DepositType::Where::any &&
        layer.surface[cell] == static_cast<uint8_t>(Surface::ocean)) {
        // Shelves are the drowned edges of continents.
        if (type.where == DepositType::Where::land ||
            layer.crust[cell] != static_cast<uint8_t>(CrustType::continental))
            return false;
    }
    // What grows or rusts today lies on the rock, whatever the rock's age.
    const bool on_top = type.min_age_myr == 0.0 && (type.settings & (kBog | kWeathered)) != 0;
    return life > 0.0 &&
           (on_top || (age >= type.min_age_myr && age <= type.max_age_myr && age <= life)) &&
           static_cast<double>(layer.sediment_km[cell]) >= type.min_sediment_km;
}

void build_deposits(const WorldSpec& spec, const Grid& grid, const std::vector<DepositType>& types,
                    WorldAtlas& atlas) {
    const uint64_t seed = spec.seed;
    const PhysicalLayer& layer = atlas.physical;
    atlas.deposit_types = types;
    DepositLayer& out = atlas.deposits;

    // Points are tried region by region, and a deposit forms at each one where the
    // ground is right. The regions are the same for every grid, so where a deposit
    // lies does not depend on how fine the grid is.
    const std::vector<uint32_t> region_of = [&] {
        std::vector<uint64_t> parent(grid.size());
        for (std::size_t i = 0; i < grid.size(); ++i)
            parent[i] = parent_cell(grid.cell[i], kRegionResolution);
        std::vector<uint64_t> all = parent;
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        std::vector<uint32_t> of(grid.size());
        for (std::size_t i = 0; i < grid.size(); ++i)
            of[i] = find_cell(all, parent[i]);
        return of;
    }();
    std::vector<Region> regions;
    for (std::size_t i = 0; i < grid.size(); ++i) {
        if (region_of[i] >= regions.size())
            regions.resize(region_of[i] + std::size_t{1});
        if (regions[region_of[i]].cell == 0)
            regions[region_of[i]] = region_around(grid.cell[i]);
    }

    std::vector<uint8_t> useful(regions.size());
    for (std::size_t k = 0; k < types.size(); ++k) {
        const DepositType& type = types[k];
        // Named by its key, so another list or order leaves this type alone.
        const uint64_t name = hash_of(type.key);
        // Regions without the right ground can be passed over. A cell can reach
        // into the regions of its neighbours.
        std::fill(useful.begin(), useful.end(), uint8_t{0});
        for (uint32_t i = 0; i < grid.size(); ++i) {
            if (!can_form(type, spec, layer, i))
                continue;
            useful[region_of[i]] = 1;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                useful[region_of[grid.neighbor[e]]] = 1;
        }
        for (std::size_t r = 0; r < regions.size(); ++r) {
            if (useful[r] == 0)
                continue;
            const Region& region = regions[r];
            const uint64_t place = mix(name ^ region.cell);
            const double cap_km2 =
                2.0 * kPi * (1.0 - region.cos_reach) * grid.radius_km * grid.radius_km;
            const auto tries = static_cast<uint64_t>(2.0 * type.per_million_km2 * cap_km2 / 1.0e6 +
                                                     random_unit(seed, Stage::deposits, place));
            for (uint64_t i = 0; i < tries; ++i) {
                const uint64_t id = mix(place ^ (i + 1));
                // Even over the round cap that holds the region; what falls outside the
                // region belongs to its neighbours.
                const double z =
                    1.0 - (1.0 - region.cos_reach) * random_unit(seed, Stage::deposits, id, 1);
                const double around = 2.0 * kPi * random_unit(seed, Stage::deposits, id, 2);
                const double aside = std::sqrt(std::max(0.0, 1.0 - z * z));
                const Vec3 at = region.center * z + region.side * (aside * std::cos(around)) +
                                cross(region.center, region.side) * (aside * std::sin(around));
                const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)) * 180.0 / kPi;
                const double lng = std::atan2(at.y, at.x) * 180.0 / kPi;
                if (cell_at(lat, lng, kRegionResolution) != region.cell)
                    continue;
                const uint32_t cell = find_cell(grid.cell, cell_at(lat, lng, spec.base_resolution));
                if (!can_form(type, spec, layer, cell))
                    continue;
                const auto draw = [&](uint64_t what) {
                    return random_unit(seed, Stage::deposits, id, what);
                };
                // Rich districts and barren ones; on average half the points stay.
                const double shift = static_cast<double>(name % 1000);
                const double district =
                    fractal_noise(seed, Stage::deposits,
                                  at * (grid.radius_km / kDistrictKm) + Vec3{shift, 0.0, 0.0}, 3);
                if (draw(10) > 1.0 / (1.0 + std::exp(-6.0 * district)))
                    continue;
                // Box and Muller's way to a bell curve.
                const double far = std::sqrt(-2.0 * std::log(1.0 - draw(11)));
                const double turn = 2.0 * kPi * draw(12);
                const auto times = [](double sigma, double spread) {
                    return std::pow(10.0, spread * std::clamp(sigma, -kMostSigma, kMostSigma));
                };
                const double depth = draw(13);
                out.type.push_back(static_cast<uint16_t>(k));
                out.cell.push_back(cell);
                out.latitude_deg.push_back(lat);
                out.longitude_deg.push_back(lng);
                out.ore_tonnes.push_back(type.median_mt * 1.0e6 * spec.resources.richness *
                                         times(far * std::cos(turn), type.tonnes_spread));
                out.grade.push_back(static_cast<float>(
                    std::min(1.0, type.grade * times(far * std::sin(turn), type.grade_spread))));
                out.depth_m.push_back(static_cast<float>(
                    type.min_depth_m + (type.max_depth_m - type.min_depth_m) * depth * depth));
            }
        }
    }
}

}  // namespace worldgen
