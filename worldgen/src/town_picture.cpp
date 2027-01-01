#include "town_picture.h"

#include <algorithm>
#include <cmath>

#include "random.h"

namespace worldgen {

namespace {

constexpr double kLaneKm = 0.0045;
constexpr double kHouseKm = 0.017;
constexpr double kSmallestShown = 0.5;    // pixels, radius
constexpr double kVillagesFromKm = 0.13;  // pixels larger than this show no villages

double step(double from, double to, double value) {
    const double t = std::clamp((value - from) / (to - from), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
Color mixed(const Color& a, const Color& b, double t) {
    Color out{};
    for (std::size_t c = 0; c < 3; ++c)
        out[c] = a[c] + (b[c] - a[c]) * t;
    return out;
}
double unit(uint64_t h) {
    return static_cast<double>(h >> 11) * 0x1.0p-53;
}
uint64_t whole(double v) {
    return static_cast<uint64_t>(static_cast<int64_t>(v));
}

// The plot a point lies in: plots have a middle each, and a point belongs to the
// nearest. `uneven` 0 gives squares and 1 gives plots of every shape.
struct Plot {
    uint64_t id = 0;
    double edge = 0.0;  // distance to the border, in plot widths
    double x = 0.0;     // from the plot's middle
};
Plot plot_2d(uint64_t key, double x, double y, double uneven) {
    const double fx = std::floor(x), fy = std::floor(y);
    std::array<std::array<double, 2>, 9> middle{};
    double best = 1.0e9;
    std::size_t own = 0;
    Plot out;
    for (std::size_t k = 0; k < 9; ++k) {
        const double cx = fx + static_cast<double>(k % 3) - 1.0;
        const double cy = fy + static_cast<double>(k / 3) - 1.0;
        const uint64_t h = mix(mix(key ^ whole(cx)) ^ whole(cy));
        middle[k] = {cx + 0.5 + uneven * (unit(h) - 0.5), cy + 0.5 + uneven * (unit(mix(h)) - 0.5)};
        const double d = std::hypot(x - middle[k][0], y - middle[k][1]);
        if (d < best) {
            best = d;
            own = k;
            out.id = h;
        }
    }
    out.x = x - middle[own][0];
    // The border with a neighbour runs halfway between the two middles.
    out.edge = 1.0e9;
    for (std::size_t k = 0; k < 9; ++k) {
        if (k == own)
            continue;
        const double ax = middle[k][0] - middle[own][0], ay = middle[k][1] - middle[own][1];
        const double apart = std::hypot(ax, ay);
        out.edge =
            std::min(out.edge,
                     0.5 * apart - ((x - middle[own][0]) * ax + (y - middle[own][1]) * ay) / apart);
    }
    return out;
}
Plot plot_3d(uint64_t key, const Vec3& p) {
    const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    double best = 1.0e9, second = 1.0e9;
    Plot out;
    for (int k = 0; k < 27; ++k) {
        const double cx = fx + k % 3 - 1, cy = fy + k / 3 % 3 - 1, cz = fz + k / 9 - 1;
        const uint64_t h = mix(mix(mix(key ^ whole(cx)) ^ whole(cy)) ^ whole(cz));
        const uint64_t h2 = mix(h), h3 = mix(h2);
        const Vec3 line = p - Vec3{cx + unit(h), cy + unit(h2), cz + unit(h3)};
        const double d = dot(line, line);
        if (d < best) {
            second = best;
            best = d;
            out.id = h;
        } else {
            second = std::min(second, d);
        }
    }
    out.edge = 0.5 * (std::sqrt(second) - std::sqrt(best));
    return out;
}

// How much of a pattern this wide still shows: 0 when pixels are too large.
double visible(double wave_km, double pixel_km) {
    return std::clamp(wave_km / (2.2 * pixel_km) - 1.0, 0.0, 1.0);
}

}  // namespace

TownPicture::TownPicture(Places& places, const std::vector<uint32_t>& cells, double pixel_km)
    : terrain_(&places.terrain()),
      people_(&places.habitation()),
      seed_(places.terrain().atlas().spec.seed),
      radius_km_(places.terrain().atlas().spec.planet.radius_km) {
    const bool villages = pixel_km < kVillagesFromKm;
    const double walk = people_->period.walk_km;
    const auto add = [&](const Place& p) {
        Spot s;
        const double lat = p.latitude_deg * kPi / 180.0, lng = p.longitude_deg * kPi / 180.0;
        s.at = {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
        const Vec3 side = normalized(
            cross(std::abs(s.at.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}, s.at));
        const double turn = 2.0 * kPi * unit(mix(p.id));
        s.east = side * std::cos(turn) + cross(s.at, side) * std::sin(turn);
        s.north = cross(s.at, s.east);
        s.radius_km = p.radius_km;
        s.village = p.kind == Place::Kind::village;
        s.reach_km = std::max(1.7 * p.radius_km, villages ? 2.0 * walk : 0.0);
        s.id = p.id;
        spots_.push_back(s);
    };
    for (const uint32_t c : cells) {
        if (villages) {
            for (const Place& p : places.in_cell(c)) {
                if (p.kind != Place::Kind::city)
                    add(p);
            }
        }
    }
    // A great city can reach across several cells.
    for (const Place& p : places.cities_wider_than(kSmallestShown * pixel_km, cells))
        add(p);
}

Cover TownPicture::at(const Vec3& point, const GroundPoint& ground, double pixel_km, int column,
                      int row) const {
    Cover out;
    if (ground.water != Water::none)
        return out;
    const Period& period = people_->period;
    const std::vector<uint32_t>& near = squares_[square(column, row)];

    // Fields lie around the villages, on ground that is not too steep.
    const double share =
        terrain_->blend(point.x, point.y, point.z, ground.cell, people_->farmland_share);
    double tended = share;
    if (pixel_km < kVillagesFromKm) {
        double closest = 1.0e9;
        for (const uint32_t k : near) {
            const Vec3 line = point - spots_[k].at;
            closest = std::min(closest, dot(line, line));
        }
        const double walk = std::sqrt(closest) * radius_km_ / period.walk_km;
        const double around = share * (0.25 + 1.9 * std::exp(-walk * walk));
        tended += (around - tended) * step(kVillagesFromKm, 0.5 * kVillagesFromKm, pixel_km);
    }
    tended = std::min(0.95, tended) * (1.0 - step(0.16, 0.34, ground.slope));
    out.woods = 1.0 - std::min(1.0, 1.3 * share);  // timber, firewood and pasture
    static constexpr std::array<Color, 6> kCrops = {{{176, 160, 92},
                                                     {148, 148, 78},
                                                     {112, 134, 66},
                                                     {134, 112, 80},
                                                     {164, 156, 104},
                                                     {98, 122, 60}}};
    const Color average{140, 139, 79};
    const double field_km = 0.1 + 0.09 * period.walk_km;
    const double seen = visible(field_km, pixel_km);
    Color field = average;
    double in_field = tended;
    if (seen > 0.0 && tended > 0.0) {
        const Plot plot = plot_3d(mix(seed_ ^ 77), point * (radius_km_ / (1.5 * field_km)));
        const double group =
            0.5 + 0.8 * octave_noise(seed_, Stage::fields, 0, point * (radius_km_ / 2.5));
        const double rank = std::clamp(0.45 * unit(mix(plot.id)) + 0.55 * group, 0.0, 1.0);
        const double cut = rank < tended ? 1.0 : 0.0;
        Color crop = kCrops[plot.id % kCrops.size()];
        // Hedges, ditches and paths between the fields.
        const double border_km = plot.edge * 1.5 * field_km;
        const double line = step(0.009, 0.003, border_km) * visible(0.012, pixel_km);
        crop = mixed(crop, {78, 92, 52}, 0.8 * line);
        field = mixed(average, crop, seen);
        in_field += (cut - in_field) * seen;
    }
    out.color = field;
    out.share = 0.9 * in_field;
    out.woods *= 1.0 - in_field;

    // Streets and houses.
    for (const uint32_t k : near) {
        const Spot& s = spots_[k];
        const Vec3 line = point - s.at;
        const double x = dot(line, s.east) * radius_km_, y = dot(line, s.north) * radius_km_;
        const double away = std::hypot(x, y);
        if (away > 1.7 * s.radius_km || s.radius_km < kSmallestShown * pixel_km)
            continue;
        // Towns spread unevenly, and not up steep slopes.
        const Vec3 ragged = point * (radius_km_ / (0.9 * s.radius_km));
        const double out_km = away *
                              (1.0 + 0.45 * octave_noise(seed_, Stage::fields, 1, ragged) +
                               0.25 * octave_noise(seed_, Stage::fields, 2, ragged * 2.7)) *
                              (1.0 + 2.0 * step(0.15, 0.5, ground.slope));
        const double rim = out_km / s.radius_km;
        const double built = step(1.15, 0.85, rim);
        if (built <= 0.0)
            continue;
        const double crowded = (s.village ? 0.5 : 0.92) * (1.0 - 0.45 * step(0.3, 1.1, rim));
        // Where loads travel far, slate and concrete replace local thatch and tile.
        const double brought = step(1000.0, 4000.0, period.land_haul_km);
        static constexpr std::array<Color, 4> kLocal = {
            {{156, 104, 74}, {138, 112, 78}, {168, 120, 84}, {122, 92, 70}}};
        static constexpr std::array<Color, 4> kBrought = {
            {{142, 140, 140}, {168, 162, 154}, {118, 118, 124}, {160, 116, 94}}};
        const Color yard = s.village ? Color{124, 126, 78} : Color{128, 120, 94};
        const Color street{172, 160, 138}, paved{112, 112, 114};
        const Color way = mixed(street, paved, 0.8 * brought);
        const Color roofs = mixed({146, 107, 76}, {147, 134, 128}, brought);
        const Color whole_town = mixed(mixed(yard, roofs, 0.62 * crowded), way, 0.16);
        const double blocks_km = 0.085 + 0.045 * period.street_order + (s.village ? 0.03 : 0.0);
        const double uneven = 0.95 * (1.0 - period.street_order);
        // Old streets bend.
        const double bend = 0.045 * (1.0 - 0.8 * period.street_order);
        const double bx =
            x + bend * octave_noise(seed_, Stage::fields, 3, point * (radius_km_ / 0.3));
        const double by =
            y + bend * octave_noise(seed_, Stage::fields, 4, point * (radius_km_ / 0.3));

        // Quarters differ in how closely they are built, and a few are parks.
        const double quarter_km = 5.0 * blocks_km;
        Plot quarter;
        Color ground_floor = whole_town;
        Color open = yard;
        double density = crowded;
        const double quarters = s.village ? 0.0 : visible(0.5 * quarter_km, pixel_km);
        if (quarters > 0.0) {
            quarter = plot_2d(s.id ^ 5, bx / quarter_km, by / quarter_km, std::max(0.35, uneven));
            const double u = unit(mix(quarter.id));
            const bool park = u < 0.07;
            density = park ? 0.03 : std::min(0.97, crowded * (0.62 + 0.55 * u));
            if (park)
                open = {84, 112, 56};
            Color tone = mixed(mixed(open, roofs, 0.72 * density), way, park ? 0.04 : 0.16);
            for (double& c : tone)
                c *= 0.9 + 0.2 * unit(mix(quarter.id ^ 1));
            ground_floor = mixed(whole_town, tone, quarters);
        }
        Color town = ground_floor;
        const double blocks = visible(0.5 * blocks_km, pixel_km);
        if (blocks > 0.0) {
            const Plot block = plot_2d(s.id, bx / blocks_km, by / blocks_km, uneven);
            const double to_street = block.edge * blocks_km;
            const double half = kLaneKm * (0.5 + 0.6 * brought);
            Color inside = mixed(open, roofs, 0.72 * density);
            const double houses = visible(kHouseKm, pixel_km);
            if (houses > 0.0) {
                const double size = kHouseKm * (s.village ? 1.5 : 1.0);
                const Plot house = plot_2d(block.id, bx / size, by / size, 0.25 + 0.4 * uneven);
                const bool stands =
                    unit(mix(house.id)) < density && house.edge * size > 0.0012 && to_street > half;
                Color roof = mixed(kLocal[house.id % 4], kBrought[house.id % 4], brought);
                for (double& c : roof)  // the two sides of a ridge
                    c *= house.x < 0.0 ? 1.14 : 0.86;
                inside = mixed(inside, stands ? roof : open, houses);
            }
            const double lane = step(half + 0.6 * pixel_km, half - 0.3 * pixel_km, to_street) *
                                std::min(1.0, 2.0 * half / pixel_km);
            town =
                mixed(ground_floor, mixed(inside, way, density < 0.1 ? 0.4 * lane : lane), blocks);
        }
        // Main streets, and in large towns avenues between whole districts.
        if (!s.village) {
            const auto avenue = [&](double wide_km, double half, uint64_t key) {
                if (s.radius_km < wide_km)
                    return;
                const double shown = visible(0.3 * wide_km, pixel_km);
                if (shown <= 0.0)
                    return;
                const Plot district = key == 5 ? quarter
                                               : plot_2d(s.id ^ key, bx / wide_km, by / wide_km,
                                                         std::max(0.35, uneven));
                const double drawn = std::max(half, 0.5 * pixel_km);
                const double on =
                    step(drawn + 0.6 * pixel_km, drawn - 0.3 * pixel_km, district.edge * wide_km);
                town = mixed(town, mixed(way, {196, 186, 166}, 0.35),
                             0.85 * on * shown * std::min(1.0, 0.35 + half / pixel_km));
            };
            avenue(quarter_km, 0.0045 + 0.003 * brought, 5);
            avenue(6.0 * quarter_km, 0.008 + 0.012 * brought, 6);
        }
        out.color = mixed(out.color, town, out.share > 0.0 ? built : 1.0);
        out.share = std::max(out.share, built * (s.village ? 0.9 : 1.0));
        out.woods *= 1.0 - built;
    }
    return out;
}

}  // namespace worldgen
