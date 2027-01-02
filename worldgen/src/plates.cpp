// Plates: their shape, motion and boundaries, and the age of the sea floor.

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

#include "random.h"
#include "stages.h"

namespace worldgen {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kKmPerMyrPerCmPerYear = 10.0;

// Earth is usually described with 7 major and about 8 minor plates.
constexpr uint32_t kAutoPlatesMin = 10;
constexpr uint32_t kAutoPlatesMax = 20;

constexpr uint64_t kPlacesTried = 4;
constexpr int kPlatesResolution = 3;  // cells of some 120 km on Earth

// Present-day plates move at roughly 1 to 10 cm a year.
constexpr double kPlateSpeedMin = 1.0;
constexpr double kPlateSpeedMax = 10.0;

// Boundaries within 20 degrees of pure sliding are read as transform faults.
constexpr double kTransformSine = 0.342;

// Sea floor older than about 200 Myr has nearly all been subducted on Earth.
constexpr double kSeaFloorLifetimeMyr = 200.0;
// The slowest ridges on Earth (Gakkel) open at about 1 cm a year in total.
constexpr double kSlowestHalfRateKmPerMyr = 5.0;

// How far around a boundary cell to look when judging which way the boundary
// faces. Its nearest neighbours show only the zigzag of the hexagons. This is a
// distance and not a number of cells, so every resolution sees the same boundary.
constexpr double kBoundaryViewKm = 450.0;

// How far the line along which a continent breaks strays from the middle of the ridge, and over
// what distance: the coasts of the South Atlantic swing by some 500 km over 3,000.
constexpr double kBreakWandersKm = 500.0;
constexpr double kBreakBendsKm = 2500.0;
// Where plates slide past each other as they part, the break jumps from weak zone to weak zone.
constexpr double kTearStraysKm = 250.0, kTearsKm = 1500.0;
// The plates of today began to move as they do at some time since Pangaea broke.
constexpr double kOldestMotionMyr = 180.0;

Vec3 plate_velocity(const Plate& p, const Vec3& at) {
    return cross({p.axis_x, p.axis_y, p.axis_z}, at) * p.speed_cm_per_year;
}

// Continental crust covers 41% of Earth while land covers 29%; the rest is
// flooded shelf. This curve passes through that point and through 0 and 1.
double continental_crust_fraction(double land_fraction) {
    return 1.0 - std::pow(1.0 - land_fraction, 1.54);
}

// Which plate each cell of a grid belongs to, grown from cell to cell.
std::vector<uint16_t> grow_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    const uint64_t seed = spec.seed;
    uint32_t count = spec.surface.plate_count;
    if (count == 0) {
        count = kAutoPlatesMin +
                static_cast<uint32_t>(random_unit(seed, Stage::plate_count) *
                                      static_cast<double>(kAutoPlatesMax - kAutoPlatesMin + 1));
    }

    std::vector<uint32_t> start;
    std::vector<uint32_t> label;
    std::vector<double> growth;
    for (uint32_t p = 0; p < count; ++p) {
        // Of a few random places, the one farthest from the plates already
        // placed. Without this, some start side by side and one of them stays a
        // tiny ring of boundary inside the other.
        uint32_t cell = kNoCell;
        double cell_gap = 0.0;
        for (uint64_t attempt = 0; attempt < kPlacesTried || cell == kNoCell; ++attempt) {
            const Vec3 d = random_direction(seed, Stage::plate_seed, (uint64_t{p} << 32) | attempt);
            const double lat = std::asin(d.z) * 180.0 / kPi;
            const double lng = std::atan2(d.y, d.x) * 180.0 / kPi;
            const uint32_t found = find_cell(grid.cell, cell_at(lat, lng, kPlatesResolution));
            double gap = kInfinity;
            for (const uint32_t other : start)
                gap = std::min(gap, grid.distance_km(found, other));
            if (gap > cell_gap) {
                cell_gap = gap;
                cell = found;
            }
        }
        start.push_back(cell);
        label.push_back(p);
        // Unequal growth gives a few large plates and several small ones.
        growth.push_back(std::exp(1.3 * (random_unit(seed, Stage::plate_growth, p) - 0.5)));

        Plate plate;
        const Vec3 axis = random_direction(seed, Stage::plate_motion, uint64_t{p} << 32);
        plate.axis_x = axis.x;
        plate.axis_y = axis.y;
        plate.axis_z = axis.z;
        const double u = random_unit(seed, Stage::plate_motion, p, 1);
        plate.speed_cm_per_year = kPlateSpeedMin * std::pow(kPlateSpeedMax / kPlateSpeedMin, u);
        atlas.plates.push_back(plate);
    }

    // Plates spread from their starting cells at once. Uneven ground makes the
    // boundaries wander instead of following straight midlines.
    std::vector<double> resistance(grid.size());
    const int octaves = visible_octaves(2500.0, grid.spacing_km, 7);
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const Vec3 p = grid.center[i] * (grid.radius_km / 2500.0);
        resistance[i] = std::exp(1.8 * fractal_noise(seed, Stage::plate_growth, p, octaves));
    }
    // Each plate's own speed of growth must follow it, so run them as one queue
    // over (cell) with the owner's speed looked up from the settled neighbour.
    std::vector<uint16_t> owner(grid.size(), 0);
    std::vector<double> best(grid.size(), kInfinity);
    using Entry = std::tuple<double, uint32_t, uint32_t>;
    std::vector<Entry> heap;
    const auto later = std::greater<>{};
    for (std::size_t k = 0; k < start.size(); ++k)
        heap.emplace_back(0.0, label[k], start[k]);
    std::make_heap(heap.begin(), heap.end(), later);
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), later);
        const auto [cost, plate, cell] = heap.back();
        heap.pop_back();
        if (best[cell] < kInfinity)
            continue;
        best[cell] = cost;
        owner[cell] = static_cast<uint16_t>(plate);
        for (uint32_t k = grid.first_neighbor[cell]; k < grid.first_neighbor[cell + 1]; ++k) {
            const uint32_t next = grid.neighbor[k];
            if (best[next] < kInfinity)
                continue;
            const double step = grid.distance_km(cell, next) * 0.5 *
                                (resistance[cell] + resistance[next]) / growth[plate];
            heap.emplace_back(cost + step, plate, next);
            std::push_heap(heap.begin(), heap.end(), later);
        }
    }
    return owner;
}

// Always grown on the same grid, as a way from cell to cell is never quite as long on another: so
// every resolution has the same plates. Between the cells of that grid most of those around
// decide, and edges wander by less than a cell.
void lay_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    const Grid coarse = build_grid(kPlatesResolution, spec.planet.radius_km);
    const std::vector<uint16_t> owner = grow_plates(spec, coarse, atlas);
    const double wave_km = 2.0 * coarse.spacing_km, reach = 1.5 * coarse.spacing_km;
    std::vector<uint16_t>& plate = atlas.physical.plate;
    plate.resize(grid.size());
    for (std::size_t i = 0; i < grid.size(); ++i) {
        Vec3 at = grid.center[i];
        if (spec.base_resolution > kPlatesResolution)
            at = normalized(warped(spec.seed, at * (grid.radius_km / wave_km), 0.25));
        const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)) * 180.0 / kPi;
        const double lng = std::atan2(at.y, at.x) * 180.0 / kPi;
        const uint32_t cell = find_cell(coarse.cell, cell_at(lat, lng, kPlatesResolution));
        plate[i] = owner[cell];
        if (spec.base_resolution <= kPlatesResolution)
            continue;
        std::vector<std::pair<uint16_t, double>> sum;
        const auto add = [&](uint32_t c) {
            const double off = grid.radius_km * length(at - coarse.center[c]) / reach;
            const double weight = std::max(0.0, 1.0 - off * off);
            for (auto& [which, total] : sum)
                if (which == owner[c]) {
                    total += weight * weight;
                    return;
                }
            sum.emplace_back(owner[c], weight * weight);
        };
        add(cell);
        for (uint32_t e = coarse.first_neighbor[cell]; e < coarse.first_neighbor[cell + 1]; ++e)
            add(coarse.neighbor[e]);
        plate[i] = std::max_element(sum.begin(), sum.end(), [](const auto& a, const auto& b) {
                       return a.second != b.second ? a.second < b.second : a.first > b.first;
                   })->first;
    }
}

// The sea floor that the plates of today have made between them. A piece of a plate is that young
// if the way it has come, back against the plate's motion, leads to the edge of the plate before
// the time when they began to move so. The sea is then as wide as the plates are fast, narrows to
// where they only turn against each other, and its two coasts fit together.
std::vector<uint8_t> new_sea_floor(const WorldSpec& spec, const Grid& grid,
                                   const WorldAtlas& atlas) {
    const std::vector<uint16_t>& plate = atlas.physical.plate;
    const std::size_t plates = atlas.plates.size();
    std::vector<uint8_t> beside(plates * plates, 0);
    for (uint32_t i = 0; i < grid.size(); ++i)
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            beside[plate[i] * plates + plate[grid.neighbor[e]]] = 1;
    const int octaves = visible_octaves(kBreakBendsKm, grid.spacing_km, 7);
    // Nor does it tear cleanly along the way that the plates move.
    std::vector<Vec3> place(grid.size());
    for (std::size_t i = 0; i < grid.size(); ++i)
        place[i] = normalized(warped(spec.seed, grid.center[i] * (grid.radius_km / kTearsKm),
                                     kTearStraysKm / kTearsKm));
    std::vector<uint8_t> out(grid.size(), 0);
    for (uint16_t own = 0; own < plates; ++own) {
        for (uint16_t other = 0; other < plates; ++other) {
            if (own == other || beside[own * plates + other] == 0)
                continue;
            const auto turning = [&](uint16_t p) {
                const Plate& a = atlas.plates[p];
                return Vec3{a.axis_x, a.axis_y, a.axis_z} *
                       (a.speed_cm_per_year * kKmPerMyrPerCmPerYear);
            };
            // Each moves half of it, seen from the ridge between them; km a Myr at the equator.
            const Vec3 turn = (turning(own) - turning(other)) * 0.5;
            const double fastest = length(turn);
            if (fastest <= 0.0)
                continue;
            const Vec3 axis = turn * (1.0 / fastest);
            const double myr = moving_myr(spec.seed, own, other);
            for (uint32_t i = 0; i < grid.size(); ++i) {
                if (plate[i] != own || out[i] != 0)
                    continue;
                const Vec3 from = place[i];
                const double around = length(cross(axis, from));
                const double most_km = fastest * around * myr;
                const double widest_km = 2.0 * (most_km - 0.5 * kBreaksAfterKm);
                if (widest_km <= 0.0)
                    continue;
                // Step by step back to where it was made.
                const double step_km = 0.5 * grid.spacing_km;
                uint32_t cell = i;
                for (double km = step_km; km < widest_km; km += step_km) {
                    const double angle = -km / (around * grid.radius_km);
                    const Vec3 at = from * std::cos(angle) + cross(axis, from) * std::sin(angle) +
                                    axis * (dot(axis, from) * (1.0 - std::cos(angle)));
                    for (bool nearer = true; nearer;) {
                        nearer = false;
                        for (uint32_t e = grid.first_neighbor[cell];
                             e < grid.first_neighbor[cell + 1]; ++e)
                            if (dot(grid.center[grid.neighbor[e]], at) >
                                dot(grid.center[cell], at)) {
                                cell = grid.neighbor[e];
                                nearer = true;
                                break;
                            }
                    }
                    if (plate[cell] == own)
                        continue;
                    if (plate[cell] == other) {
                        // The continent broke along its weakest line, not where the ridge now
                        // lies: what one side has more the other has less.
                        // And no side can have more than all of it.
                        const double half_km = most_km - 0.5 * kBreaksAfterKm;
                        if (half_km > 0.0) {
                            const double bend =
                                kBreakWandersKm * (own < other ? 1.0 : -1.0) *
                                fractal_noise(spec.seed, Stage::parting_line,
                                              at * (grid.radius_km / kBreakBendsKm), octaves, 0.6);
                            out[i] = km < half_km * (1.0 + std::tanh(bend / half_km)) ? 1 : 0;
                        }
                    }
                    break;
                }
            }
        }
    }
    return out;
}

void place_continents(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    std::vector<double> field(grid.size());
    std::vector<uint32_t> order(grid.size());
    const int octaves = visible_octaves(5500.0, grid.spacing_km, 9);
    double total = 0.0;
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const Vec3 p = grid.center[i] * (grid.radius_km / 5500.0);
        field[i] = fractal_noise(spec.seed, Stage::crust, p, octaves, 0.56);
        order[i] = static_cast<uint32_t>(i);
        total += grid.area_km2[i];
    }
    const std::vector<uint8_t> young = new_sea_floor(spec, grid, atlas);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        if (young[a] != young[b])  // only where a planet is to have more than all the rest
            return young[a] < young[b];
        return field[a] != field[b] ? field[a] > field[b] : a < b;
    });
    const double wanted = total * continental_crust_fraction(spec.surface.land_fraction);
    atlas.physical.crust.assign(grid.size(), static_cast<uint8_t>(CrustType::oceanic));
    double covered = 0.0;
    for (const uint32_t i : order) {
        if (covered >= wanted)
            break;
        atlas.physical.crust[i] = static_cast<uint8_t>(CrustType::continental);
        covered += grid.area_km2[i];
    }

    // Scraps of sea floor caught inside a continent are pushed under or buried
    // in sediment, as in the Tarim and southern Caspian basins. Left in place
    // they would be pits several kilometres deep in the middle of dry land.
    std::vector<uint8_t> visited(grid.size(), 0);
    for (uint32_t i = 0; i < grid.size(); ++i) {
        if (visited[i] != 0 ||
            atlas.physical.crust[i] == static_cast<uint8_t>(CrustType::continental))
            continue;
        std::vector<uint32_t> members{i};
        visited[i] = 1;
        double area = 0.0;
        for (std::size_t k = 0; k < members.size(); ++k) {
            const uint32_t a = members[k];
            area += grid.area_km2[a];
            for (uint32_t e = grid.first_neighbor[a]; e < grid.first_neighbor[a + 1]; ++e) {
                const uint32_t b = grid.neighbor[e];
                if (visited[b] == 0 &&
                    atlas.physical.crust[b] == static_cast<uint8_t>(CrustType::oceanic)) {
                    visited[b] = 1;
                    members.push_back(b);
                }
            }
        }
        if (area < kSmallestOceanShare * total) {
            for (const uint32_t a : members)
                atlas.physical.crust[a] = static_cast<uint8_t>(CrustType::continental);
        }
    }
}

// What one boundary cell sees of the plate on the other side.
struct Contact {
    uint32_t cell = 0;
    uint16_t other = 0;
    double closing = 0.0;  // cm a year
    double relative_speed = 0.0;
    bool own_continental = false;
    bool other_continental = false;
};

std::vector<Contact> find_contacts(const Grid& grid, const WorldAtlas& atlas) {
    const auto& plate = atlas.physical.plate;
    std::vector<Contact> contacts;
    std::vector<uint32_t> seen_by(grid.size(), kNoCell);
    const int rings = std::max(2, static_cast<int>(std::lround(kBoundaryViewKm / grid.spacing_km)));
    for (uint32_t i = 0; i < grid.size(); ++i) {
        std::map<uint16_t, int> touching;
        for (uint32_t k = grid.first_neighbor[i]; k < grid.first_neighbor[i + 1]; ++k) {
            if (plate[grid.neighbor[k]] != plate[i])
                ++touching[plate[grid.neighbor[k]]];
        }
        if (touching.empty())
            continue;
        Contact c;
        c.cell = i;
        int most = 0;
        for (const auto& [other, edges] : touching) {  // ties go to the lowest id
            if (edges > most) {
                most = edges;
                c.other = other;
            }
        }

        std::vector<uint32_t> ring{i};
        std::vector<uint32_t> nearby{i};
        seen_by[i] = i;
        for (int r = 0; r < rings; ++r) {
            std::vector<uint32_t> next_ring;
            for (const uint32_t a : ring) {
                for (uint32_t k = grid.first_neighbor[a]; k < grid.first_neighbor[a + 1]; ++k) {
                    const uint32_t b = grid.neighbor[k];
                    if (seen_by[b] != i) {
                        seen_by[b] = i;
                        next_ring.push_back(b);
                        nearby.push_back(b);
                    }
                }
            }
            ring = std::move(next_ring);
        }
        Vec3 own_sum, other_sum;
        int own_n = 0, other_n = 0, own_land = 0, other_land = 0;
        for (const uint32_t b : nearby) {
            const bool continental =
                atlas.physical.crust[b] == static_cast<uint8_t>(CrustType::continental);
            if (plate[b] == plate[i]) {
                own_sum = own_sum + grid.center[b];
                ++own_n;
                own_land += continental ? 1 : 0;
            } else if (plate[b] == c.other) {
                other_sum = other_sum + grid.center[b];
                ++other_n;
                other_land += continental ? 1 : 0;
            }
        }
        c.own_continental = 2 * own_land >= own_n;
        c.other_continental = 2 * other_land >= other_n;

        const Vec3& at = grid.center[i];
        Vec3 across = other_sum * (1.0 / other_n) - own_sum * (1.0 / own_n);
        across = normalized(across - at * dot(across, at));
        const Vec3 relative =
            plate_velocity(atlas.plates[c.other], at) - plate_velocity(atlas.plates[plate[i]], at);
        c.closing = -dot(relative, across);
        c.relative_speed = length(relative);
        contacts.push_back(c);
    }
    return contacts;
}

}  // namespace

double moving_myr(uint64_t seed, uint16_t plate, uint16_t other) {
    return kOldestMotionMyr *
           random_unit(seed, Stage::parting, std::min(plate, other), std::max(plate, other));
}

void build_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas) {
    lay_plates(spec, grid, atlas);
    place_continents(spec, grid, atlas);

    PhysicalLayer& layer = atlas.physical;
    const std::size_t n = grid.size();
    layer.boundary.assign(n, static_cast<uint8_t>(Boundary::none));
    layer.closing_rate_cm_per_year.assign(n, 0.0f);
    layer.ocean_crust_age_myr.assign(n, 0.0f);

    for (std::size_t i = 0; i < n; ++i) {
        Plate& p = atlas.plates[layer.plate[i]];
        p.area_km2 += grid.area_km2[i];
        if (layer.crust[i] == static_cast<uint8_t>(CrustType::continental))
            p.continental_fraction += grid.area_km2[i];
    }
    for (Plate& p : atlas.plates)
        p.continental_fraction /= p.area_km2;

    const std::vector<Contact> contacts = find_contacts(grid, atlas);

    // Sea floor is made at ridges and carried away at half the opening rate, so
    // its age is its distance to its own plate's ridge divided by that rate.
    std::vector<uint32_t> ridges;
    for (const Contact& c : contacts) {
        layer.closing_rate_cm_per_year[c.cell] = static_cast<float>(c.closing);
        if (-c.closing > kTransformSine * c.relative_speed) {
            layer.boundary[c.cell] = static_cast<uint8_t>(Boundary::divergent);
            ridges.push_back(c.cell);
        }
    }
    const NearestSource ridge = nearest_source(
        grid, ridges, [&](uint32_t a, uint32_t b) { return layer.plate[a] == layer.plate[b]; });
    for (std::size_t i = 0; i < n; ++i) {
        if (layer.crust[i] == static_cast<uint8_t>(CrustType::continental))
            continue;
        double age = kSeaFloorLifetimeMyr;  // the plate's own ridge is gone
        if (ridge.source[i] != kNoCell) {
            const double opening =
                -static_cast<double>(layer.closing_rate_cm_per_year[ridge.source[i]]);
            const double half_rate =
                std::max(0.5 * opening * kKmPerMyrPerCmPerYear, kSlowestHalfRateKmPerMyr);
            const double transit = ridge.distance[i] / half_rate;
            age = kSeaFloorLifetimeMyr * (1.0 - std::exp(-transit / kSeaFloorLifetimeMyr));
        }
        layer.ocean_crust_age_myr[i] = static_cast<float>(age);
    }

    // Where two ocean floors meet, the older, colder and denser one goes down.
    // Decided once for each pair of plates so the two sides always agree.
    std::map<std::pair<uint16_t, uint16_t>, std::pair<double, int>> floor_age;
    for (const Contact& c : contacts) {
        if (c.own_continental || c.other_continental)
            continue;
        auto& [sum, count] = floor_age[{layer.plate[c.cell], c.other}];
        sum += static_cast<double>(layer.ocean_crust_age_myr[c.cell]);
        ++count;
    }
    const auto mean_age = [&](uint16_t a, uint16_t b) {
        const auto it = floor_age.find({a, b});
        return it == floor_age.end() ? 0.0 : it->second.first / it->second.second;
    };
    for (const Contact& c : contacts) {
        if (layer.boundary[c.cell] == static_cast<uint8_t>(Boundary::divergent))
            continue;
        Boundary kind = Boundary::transform;
        if (c.closing > kTransformSine * c.relative_speed) {
            const uint16_t own = layer.plate[c.cell];
            if (c.own_continental && c.other_continental) {
                kind = Boundary::collision;
            } else if (c.own_continental != c.other_continental) {
                kind = c.own_continental ? Boundary::subduction_upper : Boundary::subduction_lower;
            } else {
                const double own_age = mean_age(own, c.other);
                const double other_age = mean_age(c.other, own);
                const bool dives = own_age != other_age ? own_age > other_age : own > c.other;
                kind = dives ? Boundary::subduction_lower : Boundary::subduction_upper;
            }
        }
        layer.boundary[c.cell] = static_cast<uint8_t>(kind);
    }
}

}  // namespace worldgen
