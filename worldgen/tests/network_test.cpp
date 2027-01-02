#include "worldgen/network.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numeric>
#include <set>
#include <utility>

#include "made.h"
#include "worldgen/generator.h"
#include "worldgen/map_image.h"

using namespace worldgen;

namespace {

WorldSpec planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return spec;
}

Habitation in(const WorldAtlas& atlas, const char* period) {
    return settle(atlas, period_named(default_periods(), period));
}

double km_between(const Ways::Point& a, const Ways::Point& b, double radius_km) {
    return radius_km * std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// Labels each cell with the group of cells it is joined to.
std::vector<uint32_t> groups(std::size_t cells,
                             const std::vector<std::pair<uint32_t, uint32_t>>& joined) {
    std::vector<uint32_t> group(cells);
    std::iota(group.begin(), group.end(), 0u);
    const auto find = [&](uint32_t i) {
        while (group[i] != i)
            i = group[i] = group[group[i]];
        return i;
    };
    for (const auto& [a, b] : joined)
        group[find(a)] = find(b);
    for (uint32_t i = 0; i < cells; ++i)
        group[i] = find(i);
    return group;
}

}  // namespace

TEST_CASE("worldgen: roads join towns and never leave the land", "[worldgen][roads]") {
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const WorldAtlas atlas = made(planet(seed));
        const Terrain terrain(atlas);
        const Habitation people = in(atlas, "industrial");
        const Network network = connect(atlas, people);
        const PhysicalLayer& p = atlas.physical;
        CAPTURE(seed);

        std::set<std::pair<uint32_t, uint32_t>> seen;
        std::vector<std::pair<uint32_t, uint32_t>> joined, could;
        std::size_t wrong = 0;
        for (const Leg& leg : network.legs) {
            REQUIRE(seen.emplace(leg.a, leg.b).second);
            joined.emplace_back(leg.a, leg.b);
            const auto& around = terrain.around(leg.a);
            wrong += leg.a >= leg.b || leg.road == Road::none || !(leg.travel > 0.0);
            wrong += std::find(around.begin(), around.end(), leg.b) == around.end();
            for (const uint32_t c : {leg.a, leg.b})
                wrong += p.surface[c] == static_cast<uint8_t>(Surface::ocean) ||
                         p.water_level_m[c] > p.elevation_m[c];
        }
        REQUIRE(wrong == 0);

        // Towns on the same dry land and close by are on the same network.
        const auto dry = [&](uint32_t c) {
            return p.surface[c] != static_cast<uint8_t>(Surface::ocean) &&
                   p.water_level_m[c] <= p.elevation_m[c] && p.temperature_c[c] > -9.0f;
        };
        for (uint32_t i = 0; i < atlas.cell_count(); ++i) {
            for (const uint32_t c : terrain.around(i)) {
                if (c != kNowhere && c > i && dry(i) && dry(c) && people.city_people[i] >= 20.0f &&
                    people.city_people[c] >= 20.0f)
                    could.emplace_back(i, c);
            }
        }
        const std::vector<uint32_t> group = groups(atlas.cell_count(), joined);
        std::size_t apart = 0;
        for (const auto& [a, b] : could)
            apart += group[a] != group[b];
        REQUIRE(could.size() > 1000);
        REQUIRE(apart == 0);
    }
}

TEST_CASE("worldgen: a period builds only what it can", "[worldgen][roads]") {
    const WorldAtlas atlas = made(planet(1));
    for (const Period& period : default_periods()) {
        const Habitation people = settle(atlas, period);
        const Network n = connect(atlas, people);
        const double millions = people.population / 1.0e6;
        CAPTURE(period.key);
        REQUIRE(!n.legs.empty());
        REQUIRE(n.main_road_km <= period.main_road_km * millions);
        REQUIRE(n.motorway_km <= period.motorway_km * millions);
        REQUIRE(n.railway_km <= period.railway_km * millions);
        const auto any = [&](const auto& is) {
            return std::any_of(n.legs.begin(), n.legs.end(), is);
        };
        REQUIRE(any([](const Leg& l) { return l.railway; }) == (period.railway_km > 0.0));
        REQUIRE(any([](const Leg& l) { return l.road == Road::motorway; }) ==
                (period.motorway_km > 0.0));
        // Busy links come first.
        double main = 0.0, lane = 0.0;
        std::size_t mains = 0, lanes = 0;
        for (const Leg& l : n.legs) {
            (l.road == Road::lane ? lane : main) += std::log(l.travel);
            ++(l.road == Road::lane ? lanes : mains);
        }
        if (mains > 0 && lanes > 0)
            REQUIRE(main / static_cast<double>(mains) > lane / static_cast<double>(lanes));
    }
}

namespace {

// The ways of a planet, and how much its lines climb.
struct Lines {
    WorldAtlas atlas = made(planet(2));
    double radius = atlas.spec.planet.radius_km;
    Terrain terrain{atlas};
    Places places{terrain, in(atlas, "industrial")};
    Ways ways{places, connect(atlas, places.habitation())};

    // The sum of squared slopes, over km. Cuttings and banks carry a line over what is
    // smaller than `over` steps of about half a km.
    double climb(const Ways::Line& line, std::size_t over) const {
        double sum = 0.0;
        for (std::size_t k = 0; k + over < line.size(); k += over) {
            const auto height = [&](const Ways::Point& p) {
                const GroundPoint g =
                    terrain.at_direction(p[0], p[1], p[2], 0.5 * static_cast<double>(over));
                return g.water == Water::none ? g.elevation_m : g.water_level_m;
            };
            const double km = km_between(line[k], line[k + over], radius);
            const double slope = (height(line[k + over]) - height(line[k])) / (1000.0 * km);
            sum += slope * slope * km;
        }
        return sum;
    }

    void joins_its_towns(const Ways::Line& line, const Leg& leg) {
        const auto at = [](const Place& p) {
            const double lat = p.latitude_deg * 3.14159265358979 / 180.0;
            const double lng = p.longitude_deg * 3.14159265358979 / 180.0;
            return Ways::Point{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                               std::sin(lat)};
        };
        REQUIRE(km_between(line.front(), at(places.city(leg.a)), radius) < 0.01);
        REQUIRE(km_between(line.back(), at(places.city(leg.b)), radius) < 0.01);
    }

    // One line in rough country can outweigh dozens, so it takes many to compare. On this
    // planet both comparisons come out alike from 50 lines to 400.
    template <typename Try>
    void over_legs_with_railways(Try&& look) {
        const std::vector<Leg>& legs = ways.network().legs;
        std::size_t tried = 0;
        for (uint32_t k = 0; k < legs.size() && tried < 200; k += 6) {
            if (!legs[k].railway)
                continue;
            ++tried;
            look(k, legs[k]);
        }
        REQUIRE(tried == 200);
    }
};

}  // namespace

TEST_CASE("worldgen: roads run from town to town over gentler ground", "[worldgen][roads]") {
    Lines on;
    double road = 0.0, direct = 0.0;
    on.over_legs_with_railways([&](uint32_t k, const Leg& leg) {
        const Ways::Line line = on.ways.road(k, true);
        on.joins_its_towns(line, leg);
        Ways::Line straight = line;
        for (std::size_t i = 0; i < straight.size(); ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(straight.size() - 1);
            double size = 0.0;
            for (std::size_t c = 0; c < 3; ++c) {
                straight[i][c] = line.front()[c] * (1.0 - t) + line.back()[c] * t;
                size += straight[i][c] * straight[i][c];
            }
            for (double& v : straight[i])
                v /= std::sqrt(size);
        }
        road += on.climb(line, 1);
        direct += on.climb(straight, 1);
    });
    REQUIRE(road < 0.8 * direct);
}

TEST_CASE("worldgen: railways run from town to town and climb less than roads",
          "[worldgen][roads]") {
    Lines on;
    double road = 0.0, rail = 0.0;
    on.over_legs_with_railways([&](uint32_t k, const Leg& leg) {
        const Ways::Line track = on.ways.railway(k, true);
        on.joins_its_towns(track, leg);
        road += on.climb(on.ways.road(k, true), 4);
        rail += on.climb(track, 4);
    });
    REQUIRE(rail < road);
}

TEST_CASE("worldgen: every village has a lane, whatever was asked before", "[worldgen][roads]") {
    const WorldAtlas atlas = made(planet(3));
    const double radius = atlas.spec.planet.radius_km;
    const Terrain terrain(atlas);
    Places places(terrain, in(atlas, "medieval")), others(terrain, in(atlas, "medieval"));
    const Network network = connect(atlas, places.habitation());
    Ways ways(places, network), again(others, network);
    const uint32_t cell = places.cities(1).at(0).cell;
    for (const uint32_t c : terrain.around(cell)) {
        if (c != kNowhere)
            again.lanes(c);
    }
    const std::vector<Ways::Line>& lanes = ways.lanes(cell);
    REQUIRE(lanes == again.lanes(cell));
    std::size_t lonely = 0;
    for (const Place& p : places.in_cell(cell)) {
        const double lat = p.latitude_deg * 3.14159265358979 / 180.0;
        const double lng = p.longitude_deg * 3.14159265358979 / 180.0;
        const Ways::Point at{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                             std::sin(lat)};
        double nearest = 1.0e9;
        for (const Ways::Line& l : lanes) {
            for (const Ways::Point& q : l)
                nearest = std::min(nearest, km_between(at, q, radius));
        }
        for (const uint32_t leg : ways.legs_at(cell)) {
            for (const Ways::Point& q : ways.road(leg, true))
                nearest = std::min(nearest, km_between(at, q, radius));
        }
        lonely += nearest > 0.1;
    }
    REQUIRE(lonely == 0);
}

TEST_CASE("worldgen: a road map made in strips is the same map", "[worldgen][roads]") {
    const WorldAtlas atlas = made(planet(1));
    const Terrain terrain(atlas);
    Places places(terrain, in(atlas, "modern"));
    Ways ways(places, connect(atlas, places.habitation()));
    const Place town = places.cities(1).at(0);
    View view;
    view.latitude_deg = town.latitude_deg;
    view.longitude_deg = town.longitude_deg;
    view.half_width = 60.0 / 6371.0;
    view.width = view.height = 90;
    for (const MapLayer layer : {MapLayer::natural, MapLayer::roads}) {
        view.top = view.rows = 0;
        const MapImage whole = render_view(terrain, layer, view, {&places, &ways});
        std::vector<uint8_t> joined;
        for (view.top = 0, view.rows = 30; view.top < 90; view.top += 30) {
            const MapImage strip = render_view(terrain, layer, view, {&places, &ways});
            joined.insert(joined.end(), strip.rgb.begin(), strip.rgb.end());
        }
        REQUIRE(joined == whole.rgb);
    }
    REQUIRE_THROWS_AS(render_view(terrain, MapLayer::roads, view, {&places}), WorldGenError);
}
