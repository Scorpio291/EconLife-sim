#include "way_picture.h"

#include <algorithm>
#include <cmath>

#include "curve.h"

namespace worldgen {

namespace {

constexpr double kFineFromKm = 0.3;   // pixels larger than this need only rough ways
constexpr double kRoughFromKm = 1.5;  // and larger than this only straight ones
constexpr double kSitesFromKm = 9.0;  // whose ends need not be exact when larger still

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

}  // namespace

WayPicture::WayPicture(Ways& ways, const std::vector<uint32_t>& cells, double pixel_km, bool as_map)
    : period_(&ways.places().habitation().period),
      radius_km_(ways.places().terrain().atlas().spec.planet.radius_km),
      as_map_(as_map) {
    // Real half widths, the least that is drawn in pixels, and the largest pixels
    // that still show them: from above, and on a road map.
    struct Look {
        double half_km, pixels, until_km, map_pixels, map_until_km;
    };
    static constexpr std::array<Look, kinds> kLooks = {{{0.0017, 0.50, 0.060, 0.45, 0.10},
                                                        {0.0022, 0.55, 0.20, 0.5, 1.3},
                                                        {0.0045, 0.6, 0.6, 0.8, 9.0},
                                                        {0.0030, 0.55, 0.8, 0.8, 1.0e6},
                                                        {0.0150, 0.95, 1.6, 1.1, 1.0e6}}};
    for (std::size_t k = 0; k < kinds; ++k) {
        const Look& look = kLooks[k];
        half_km_[k] = std::max(look.half_km, (as_map ? look.map_pixels : look.pixels) * pixel_km);
        double until = as_map ? look.map_until_km : look.until_km;
        // Without railways, the main roads are what a map of the world shows.
        if (as_map && k == main_road && period_->railway_km <= 0.0)
            until = kLooks[motorway].map_until_km;
        strength_[k] = step(until, 0.5 * until, pixel_km);
    }

    Places& places = ways.places();
    const PhysicalLayer& p = places.terrain().atlas().physical;
    const auto centre = [&](uint32_t cell) {
        const bool exact = pixel_km < kSitesFromKm;
        const double lat =
            (exact ? places.city(cell).latitude_deg : static_cast<double>(p.latitude_deg[cell])) *
            kPi / 180.0;
        const double lng =
            (exact ? places.city(cell).longitude_deg : static_cast<double>(p.longitude_deg[cell])) *
            kPi / 180.0;
        return Vec3{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    };
    const auto curve = [&](const Ways::Line& line) {
        std::vector<Vec3> points;
        points.reserve(line.size());
        for (const Ways::Point& at : line)
            points.push_back({at[0], at[1], at[2]});
        const double km = radius_km_ * length(points[1] - points[0]);
        return smoothed(points, std::clamp(static_cast<int>(km / (5.0 * pixel_km)), 1, 12));
    };
    std::vector<uint32_t> legs;
    for (const uint32_t c : cells)
        legs.insert(legs.end(), ways.legs_at(c).begin(), ways.legs_at(c).end());
    std::sort(legs.begin(), legs.end());
    legs.erase(std::unique(legs.begin(), legs.end()), legs.end());
    for (const uint32_t k : legs) {
        const Leg& leg = ways.network().legs[k];
        const Kind kind = leg.road == Road::motorway    ? motorway
                          : leg.road == Road::main_road ? main_road
                                                        : lane;
        const bool road = strength_[kind] > 0.0;
        const bool rail = leg.railway && strength_[railway] > 0.0;
        if (pixel_km > kRoughFromKm) {
            if (road)
                add({centre(leg.a), centre(leg.b)}, kind);
            if (rail)
                add({centre(leg.a), centre(leg.b)}, railway);
            continue;
        }
        const bool fine = pixel_km < kFineFromKm;
        if (road)
            add(curve(ways.road(k, fine)), kind);
        if (rail)
            add(curve(ways.railway(k, fine)), railway);
    }
    if (strength_[village_lane] > 0.0) {
        for (const uint32_t c : cells) {
            for (const Ways::Line& line : ways.lanes(c))
                add(curve(line), village_lane);
        }
    }
}

void WayPicture::add(const std::vector<Vec3>& points, Kind kind) {
    for (std::size_t k = 0; k + 1 < points.size(); ++k) {
        Stretch s;
        s.a = points[k];
        s.line = points[k + 1] - points[k];
        s.middle = normalized(points[k] + points[k + 1]);
        const double km = radius_km_ * length(s.line);
        s.reach_km = 0.5 * km + 2.0 * half_km_[kind];
        s.kind = kind;
        stretches_.push_back(s);
    }
}

WayPicture::Ink WayPicture::at(const Vec3& point, const GroundPoint& ground, double pixel_km,
                               int column, int row) const {
    Ink out;
    if (ground.water == Water::sea || ground.water == Water::lake ||
        (ground.water == Water::river && ground.river_width_km * 1000.0 > period_->bridge_m))
        return out;
    std::array<double, kinds> nearest{};
    nearest.fill(1.0e9);
    for (const uint32_t k : squares_.at(column, row)) {
        const Stretch& s = stretches_[k];
        const Vec3 from = point - s.a;
        const double t =
            std::clamp(dot(from, s.line) / std::max(1.0e-24, dot(s.line, s.line)), 0.0, 1.0);
        const Vec3 gap = from - s.line * t;
        nearest[s.kind] = std::min(nearest[s.kind], dot(gap, gap));
    }
    // Where motorways are built, every road has a hard black surface.
    const bool asphalt = period_->motorway_km > 0.0;
    const Color pale = asphalt ? Color{186, 184, 176} : Color{196, 178, 138};
    const std::array<Color, kinds> close = {{asphalt ? Color{122, 118, 110} : Color{154, 134, 98},
                                             asphalt ? Color{112, 110, 106} : Color{160, 140, 102},
                                             asphalt ? Color{92, 92, 94} : Color{178, 166, 138},
                                             Color{104, 92, 82}, Color{86, 87, 92}}};
    static constexpr std::array<Color, kinds> kMap = {
        {{122, 126, 118}, {146, 150, 138}, {250, 214, 110}, {128, 204, 255}, {255, 112, 72}}};
    for (std::size_t k = 0; k < kinds; ++k) {
        if (nearest[k] > 1.0e8)
            continue;
        const double off = radius_km_ * std::sqrt(nearest[k]);
        double share = strength_[k] * std::clamp((half_km_[k] - off) / pixel_km + 0.5, 0.0, 1.0);
        if (share <= 0.0)
            continue;
        Color color = kMap[k];
        if (!as_map_) {
            color = mixed(close[k], k == railway ? Color{70, 62, 62} : pale,
                          step(0.002, 0.012, pixel_km));
            // Close up: the strip between the two sides of a motorway, and rails.
            if (k == motorway && pixel_km < 0.004 && off < 0.0022)
                color = {112, 124, 78};
            if (k == railway && pixel_km < 0.0016 && std::abs(off - 0.00075) < 0.0005)
                color = {176, 176, 180};
        }
        out.color = mixed(out.color, color, out.share > 0.0 ? share : 1.0);
        out.share = 1.0 - (1.0 - out.share) * (1.0 - share);
    }
    return out;
}

}  // namespace worldgen
