// Spreads magic fields over a finished planet and finds places for the zones.

#include "worldgen/magic.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <utility>

#include "grid.h"
#include "random.h"
#include "worldgen/habitation.h"

namespace worldgen {

namespace {

constexpr double kUneven = 0.3;    // how far a zone's edge moves in and out, of its radius
constexpr double kWeakest = 0.02;  // a field fainter than this is not followed further

MagicEffect weakened(const MagicEffect& full, double strength) {
    // Linear, so that a field which stops all growth does so only at full strength.
    return {1.0 + (full.food_yield - 1.0) * strength, 1.0 + (full.travel_effort - 1.0) * strength};
}
MagicEffect both(const MagicEffect& a, const MagicEffect& b) {
    return {a.food_yield * b.food_yield, a.travel_effort * b.travel_effort};
}

std::vector<float> spread_field(const WorldAtlas& atlas, const Grid& grid, const MagicField& field,
                                const std::vector<std::vector<float>>& above) {
    using Kind = MagicField::Source::Kind;
    const PhysicalLayer& p = atlas.physical;
    std::vector<double> best(grid.size(), 0.0);
    double everywhere = 0.0;
    for (const MagicField::Source& s : field.sources) {
        if (s.kind == Kind::everywhere)
            everywhere = std::max(everywhere, s.strength);
        if (s.kind == Kind::deposit) {
            for (std::size_t d = 0; d < atlas.deposits.size(); ++d) {
                if (atlas.deposit_types[atlas.deposits.type[d]].commodity == s.name) {
                    double& here = best[atlas.deposits.cell[d]];
                    here = std::max(here, s.strength);
                }
            }
        }
        for (std::size_t i = 0; i < grid.size(); ++i) {
            double here = 0.0;
            if (s.kind == Kind::boundary && p.boundary[i] != 0)
                here = s.strength;
            if (s.kind == Kind::setting && (p.setting[i] & s.what) != 0u)
                here = s.strength;
            if (s.kind == Kind::field)
                here = s.strength * static_cast<double>(above[s.what][i]);
            best[i] = std::max(best[i], here);
        }
    }
    // Outwards from the strongest source, fading with the distance.
    using Entry = std::pair<double, uint32_t>;
    std::priority_queue<Entry> queue;
    for (uint32_t i = 0; i < grid.size(); ++i) {
        if (best[i] > kWeakest)
            queue.emplace(best[i], i);
    }
    while (!queue.empty()) {
        const auto [strength, at] = queue.top();
        queue.pop();
        if (strength < best[at])
            continue;
        for (uint32_t e = grid.first_neighbor[at]; e < grid.first_neighbor[at + 1]; ++e) {
            const uint32_t to = grid.neighbor[e];
            const double there = strength * std::exp(-grid.distance_km(at, to) / field.falloff_km);
            if (there > best[to] && there > kWeakest) {
                best[to] = there;
                queue.emplace(there, to);
            }
        }
    }
    const auto shift = static_cast<double>(hash_of(field.key) % 1000);
    std::vector<float> out(grid.size());
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const double patch = fractal_noise(
            atlas.spec.seed, Stage::magic,
            grid.center[i] * (grid.radius_km / field.patch_km) + Vec3{shift, 0.0, -shift},
            visible_octaves(field.patch_km, grid.spacing_km, 6));
        out[i] = static_cast<float>(std::clamp(
            std::max(best[i], everywhere) * (1.0 + 1.6 * field.patchiness * patch), 0.0, 1.0));
    }
    return out;
}

}  // namespace

uint32_t Magic::zone_at(double x, double y, double z, uint32_t cell) const {
    const Vec3 at{x, y, z};
    for (const uint32_t k : near_[cell]) {
        const MagicZone& zone = zones_[k];
        const double lat = zone.latitude_deg * kPi / 180.0, lng = zone.longitude_deg * kPi / 180.0;
        const Vec3 middle{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        const double km = radius_km_ * angle_between(at, middle);
        if (km > (1.0 + kUneven) * zone.radius_km)
            continue;
        const double edge =
            1.0 +
            kUneven * std::clamp(1.5 * fractal_noise(seed_, Stage::magic_edge,
                                                     at * (radius_km_ / zone.radius_km), 6, 0.55),
                                 -1.0, 1.0);
        if (km < edge * zone.radius_km)
            return k;
    }
    return kNowhere;
}

MagicEffect Magic::at(double x, double y, double z, uint32_t cell) const {
    const uint32_t zone = near_[cell].empty() ? kNowhere : zone_at(x, y, z, cell);
    return zone == kNowhere ? fields_over_[cell]
                            : both(fields_over_[cell], rules_.zones[zones_[zone].kind].inside);
}

Magic enchant(const WorldAtlas& atlas, const MagicRules& rules) {
    const PhysicalLayer& p = atlas.physical;
    const Grid grid = build_grid(atlas.spec.base_resolution, atlas.spec.planet.radius_km);
    const auto n = static_cast<uint32_t>(grid.size());
    Magic out;
    out.rules_ = rules;
    out.seed_ = atlas.spec.seed;
    out.radius_km_ = grid.radius_km;
    out.fields_over_.assign(n, {});
    for (const MagicField& field : rules.fields) {
        out.strength_.push_back(spread_field(atlas, grid, field, out.strength_));
        for (uint32_t i = 0; i < n; ++i)
            out.fields_over_[i] =
                both(out.fields_over_[i],
                     weakened(field.full, static_cast<double>(out.strength_.back()[i])));
    }

    // Points are tried all over the planet, and a zone forms where the ground is right.
    // They don't depend on the grid, and each kind has points of its own, so adding a
    // kind moves no other kind.
    struct Spot {
        Vec3 at;
        double radius_km;
    };
    std::vector<Spot> taken;
    const double million_km2 = 4.0 * kPi * grid.radius_km * grid.radius_km / 1.0e6;
    for (std::size_t k = 0; k < rules.zones.size(); ++k) {
        const MagicZoneKind& kind = rules.zones[k];
        const uint64_t name = hash_of(kind.key);
        const auto tries = static_cast<uint64_t>(std::llround(kind.per_million_km2 * million_km2));
        std::vector<Spot> own;
        for (uint64_t t = 0; t < tries; ++t) {
            const uint64_t id = mix(name ^ (t + 1));
            const Vec3 at = random_direction(out.seed_, Stage::magic, id);
            const double lat = std::asin(std::clamp(at.z, -1.0, 1.0)) * 180.0 / kPi;
            const double lng = std::atan2(at.y, at.x) * 180.0 / kPi;
            const uint32_t cell =
                find_cell(grid.cell, cell_at(lat, lng, atlas.spec.base_resolution));
            const bool sea = p.surface[cell] == static_cast<uint8_t>(Surface::ocean);
            if ((kind.where == MagicZoneKind::Where::land && sea) ||
                (kind.where == MagicZoneKind::Where::sea && !sea) ||
                (kind.settings != 0 && (p.setting[cell] & kind.settings) == 0) ||
                (kind.field != kNowhere &&
                 static_cast<double>(out.strength_[kind.field][cell]) < kind.min_strength))
                continue;
            // Small ones are more common than large ones.
            const double u = random_unit(out.seed_, Stage::magic, id, 7);
            const double radius = 0.5 * kind.min_km * std::pow(kind.max_km / kind.min_km, u * u);
            // Zones of one kind keep apart.
            if (std::any_of(own.begin(), own.end(), [&](const Spot& s) {
                    return grid.radius_km * angle_between(s.at, at) < 2.0 * (s.radius_km + radius);
                }))
                continue;
            own.push_back({at, radius});
            MagicZone zone;
            zone.id = id;
            zone.kind = static_cast<uint16_t>(k);
            zone.name = place_name(out.seed_, id, at.x, at.y, at.z);
            zone.latitude_deg = lat;
            zone.longitude_deg = lng;
            zone.radius_km = radius;
            zone.cell = cell;
            out.zones_.push_back(std::move(zone));
        }
        taken.insert(taken.end(), own.begin(), own.end());
    }

    // Which zones can reach into which cells: outwards from the cell of each.
    out.near_.assign(n, {});
    std::vector<uint32_t> seen(n, kNoCell);
    for (uint32_t k = 0; k < taken.size(); ++k) {
        const double reach = (1.0 + kUneven) * taken[k].radius_km + grid.spacing_km;
        std::vector<uint32_t> queue = {out.zones_[k].cell};
        seen[queue[0]] = k;
        for (std::size_t at = 0; at < queue.size(); ++at) {
            const uint32_t c = queue[at];
            out.near_[c].push_back(k);
            for (uint32_t e = grid.first_neighbor[c]; e < grid.first_neighbor[c + 1]; ++e) {
                const uint32_t to = grid.neighbor[e];
                if (seen[to] != k &&
                    grid.radius_km * angle_between(grid.center[to], taken[k].at) < reach) {
                    seen[to] = k;
                    queue.push_back(to);
                }
            }
        }
    }

    // Averages over each cell, from points spread evenly in it.
    out.over_ = out.fields_over_;
    constexpr int kPoints = 37;
    for (uint32_t i = 0; i < n; ++i) {
        if (out.near_[i].empty())
            continue;
        const Vec3 c = grid.center[i];
        const Vec3 east =
            normalized(cross(std::abs(c.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}, c));
        const Vec3 north = cross(c, east);
        const double reach = std::sqrt(grid.area_km2[i] / kPi) / grid.radius_km;
        MagicEffect sum{0.0, 0.0};
        for (int k = 0; k < kPoints; ++k) {
            const double r = reach * std::sqrt((k + 0.5) / kPoints);
            const double turn = 2.399963229728653 * k;  // the golden angle
            const Vec3 at =
                normalized(c + east * (r * std::cos(turn)) + north * (r * std::sin(turn)));
            const MagicEffect here = out.at(at.x, at.y, at.z, i);
            sum.food_yield += here.food_yield;
            sum.travel_effort += here.travel_effort;
        }
        // Divided once, so that a cell with no effects stays at exactly 1.
        out.over_[i] = {sum.food_yield / kPoints, sum.travel_effort / kPoints};
    }
    return out;
}

}  // namespace worldgen
