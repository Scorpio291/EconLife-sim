#include "worldgen/habitation.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <map>
#include <numeric>
#include <string>

#include "worldgen/generator.h"
#include "worldgen/map_image.h"
#include "worldgen/network.h"

using namespace worldgen;
using Catch::Matchers::WithinRel;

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

double sum(const std::vector<float>& column) {
    return std::accumulate(column.begin(), column.end(), 0.0);
}

double farmland_km2(const WorldAtlas& atlas, const Habitation& h) {
    double out = 0.0;
    for (std::size_t i = 0; i < h.farmland_share.size(); ++i)
        out += static_cast<double>(h.farmland_share[i]) * atlas.physical.area_km2[i];
    return out;
}

// The busiest cells, where there is most to go wrong.
std::vector<uint32_t> busiest(const Habitation& h, std::size_t most) {
    std::vector<uint32_t> cells(h.city_people.size());
    std::iota(cells.begin(), cells.end(), 0u);
    std::stable_sort(cells.begin(), cells.end(),
                     [&](uint32_t a, uint32_t b) { return h.city_people[a] > h.city_people[b]; });
    cells.resize(most);
    return cells;
}

}  // namespace

TEST_CASE("worldgen: people live within what the land can feed", "[worldgen][people]") {
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        const uint64_t before = content_hash(atlas);
        double earlier = 0.0;
        for (const Period& period : default_periods()) {
            const Habitation h = settle(atlas, period);
            CAPTURE(seed, period.key);
            REQUIRE_THAT(farmland_km2(atlas, h),
                         WithinRel(period.cropped_share * h.good_land_km2, 1e-4));
            bool within = true;
            for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
                const float farms = h.farmland_share[i], forest = h.forest_share[i];
                within = within && forest >= 0.0f && farms + forest <= 1.0f + 1e-6f &&
                         h.land_quality[i] >= 0.0f && h.land_quality[i] <= 1.0f &&
                         (farms <= 0.0f || h.land_quality[i] > 0.0f);
            }
            CHECK(within);  // fields only on land fit for them, and no forest under them
            REQUIRE_THAT(
                h.population,
                WithinRel(sum(h.farmers) + sum(h.local_people) + sum(h.city_people), 1e-5));
            REQUIRE(h.population <= h.fed * (1.0 + 1e-9));
            REQUIRE(h.population > 0.9 * h.fed);  // haulage eats a little
            // Carriers never bring more to the towns than farmers have to spare.
            REQUIRE(sum(h.city_people) <= h.fed - sum(h.farmers));
            REQUIRE(h.population > earlier);
            earlier = h.population;

            std::size_t at_sea = 0, overfull = 0;
            for (std::size_t i = 0; i < h.farmers.size(); ++i) {
                const bool sea = atlas.physical.surface[i] == static_cast<uint8_t>(Surface::ocean);
                at_sea += sea && h.farmers[i] + h.local_people[i] + h.city_people[i] > 0.0f;
                overfull += h.farmland_share[i] > 0.72f || h.farmland_share[i] < 0.0f;
            }
            REQUIRE(at_sea == 0);
            REQUIRE(overfull == 0);
        }
        REQUIRE(content_hash(atlas) == before);  // settling changes nothing in the planet
    }
}

TEST_CASE("worldgen: an Earth-like planet holds about as many people as Earth",
          "[worldgen][people]") {
    // In millions, from the estimates that the US Census Bureau collects:
    // census.gov/data/tables/time-series/demo/international-programs/historical-est-worldpop.html
    // The shares of farmland were chosen to come near them, so this guards a
    // calibration. Mean of three planets, within a factor of two.
    const std::map<std::string, double> earth = {
        {"neolithic", 7.0},  {"bronze_age", 38.0},    {"iron_age", 65.0},    {"classical", 223.0},
        {"medieval", 396.0}, {"early_modern", 640.0}, {"industrial", 1656.0}};
    std::map<std::string, double> mean;
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        for (const auto& [key, unused] : earth)
            mean[key] += in(atlas, key.c_str()).population / 3.0e6;
    }
    for (const auto& [key, people] : earth) {
        CAPTURE(key, mean[key], people);
        REQUIRE(mean[key] > people / 2.0);
        REQUIRE(mean[key] < people * 2.0);
    }
}

TEST_CASE("worldgen: towns grow with their reach, up to an hour across", "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(1));
    Period period = period_named(default_periods(), "medieval");
    const auto largest = [&](const Period& with) {
        const Habitation h = settle(atlas, with);
        return static_cast<double>(*std::max_element(h.city_people.begin(), h.city_people.end()));
    };
    const double usual = largest(period);

    // The same harvest, but boats are no better than carts.
    Period no_boats = period;
    no_boats.river_haul_km = no_boats.sea_haul_km = no_boats.land_haul_km;
    REQUIRE(largest(no_boats) < 0.9 * usual);

    for (const double hour_km : {2.0, 3.0, 4.0}) {
        period.commute_km = hour_km;
        REQUIRE(largest(period) <=
                1.0001 * 3.14159265358979 * hour_km * hour_km * period.town_density);
    }
}

TEST_CASE("worldgen: places keep their sites and names through time", "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(2));
    const Terrain terrain(atlas);
    Places early(terrain, in(atlas, "medieval")), late(terrain, in(atlas, "early_modern"));
    std::size_t kept = 0, moved = 0;
    for (const uint32_t cell : busiest(early.habitation(), 6)) {
        std::map<uint64_t, Place> later;
        for (const Place& p : late.in_cell(cell))
            REQUIRE(later.emplace(p.id, p).second);  // no id twice
        for (const Place& p : early.in_cell(cell)) {
            const auto same = later.find(p.id);
            if (same == later.end())
                continue;
            ++kept;
            moved += same->second.latitude_deg != p.latitude_deg ||
                     same->second.longitude_deg != p.longitude_deg || same->second.name != p.name;
        }
    }
    REQUIRE(kept > 100);
    REQUIRE(moved == 0);
}

TEST_CASE("worldgen: single places add up to the people of their cell", "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(3));
    const Terrain terrain(atlas);
    Places people(terrain, in(atlas, "classical"));
    const Habitation& h = people.habitation();
    std::vector<uint32_t> cells = busiest(h, 8);
    std::map<uint32_t, std::vector<uint64_t>> ids;
    for (const uint32_t cell : cells) {
        double living = 0.0;
        std::size_t in_water = 0, elsewhere = 0;
        for (const Place& p : people.in_cell(cell)) {
            living += p.population;
            ids[cell].push_back(p.id);
            elsewhere += atlas.index_at(p.latitude_deg, p.longitude_deg) != cell;
            in_water += p.kind == Place::Kind::village &&
                        terrain.at(p.latitude_deg, p.longitude_deg, 0.4).water != Water::none;
        }
        REQUIRE_THAT(living, WithinRel(static_cast<double>(h.farmers[cell] + h.local_people[cell] +
                                                           h.city_people[cell]),
                                       1e-4));
        REQUIRE(elsewhere == 0);
        REQUIRE(in_water * 50 <= ids[cell].size());  // a cell can be nearly all water
    }
    // Asked in another order, every cell answers the same.
    Places again(terrain, in(atlas, "classical"));
    std::reverse(cells.begin(), cells.end());
    for (const uint32_t cell : cells) {
        std::vector<uint64_t> now;
        for (const Place& p : again.in_cell(cell))
            now.push_back(p.id);
        REQUIRE(now == ids[cell]);
    }
}

TEST_CASE("worldgen: a period mines only what it seeks and can reach", "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(1));
    const Terrain terrain(atlas);
    std::map<std::string, std::size_t> mines;
    for (const char* key : {"bronze_age", "industrial"}) {
        Places people(terrain, in(atlas, key));
        const Period& period = people.habitation().period;
        std::vector<uint32_t> cells;
        for (std::size_t i = 0; i < atlas.deposits.size() && cells.size() < 150; i += 5)
            cells.push_back(atlas.deposits.cell[i]);
        for (const uint32_t cell : cells) {
            for (const Place& p : people.in_cell(cell)) {
                if (p.kind != Place::Kind::mine)
                    continue;
                ++mines[key];
                const std::string& dug =
                    atlas.deposit_types[atlas.deposits.type.at(p.deposit)].commodity;
                CAPTURE(key, dug);
                REQUIRE(std::count(period.sought.begin(), period.sought.end(), dug) == 1);
                REQUIRE(static_cast<double>(atlas.deposits.depth_m[p.deposit]) <=
                        period.mine_depth_m);
                REQUIRE(atlas.deposits.cell[p.deposit] == cell);
            }
        }
    }
    REQUIRE(mines["bronze_age"] > 0);
    REQUIRE(mines["industrial"] > mines["bronze_age"]);
}

TEST_CASE("worldgen: nobody lives where nothing grows", "[worldgen][people]") {
    WorldSpec spec = planet(1);
    spec.life.land_plants_myr_ago = 0.0;
    const WorldAtlas atlas = generate(spec);
    const Habitation h = in(atlas, "modern");
    REQUIRE(h.population == 0.0);
    const Terrain terrain(atlas);
    Places people(terrain, h);
    REQUIRE(people.cities(10).empty());
    REQUIRE(people.in_cell(0).empty());
}

TEST_CASE("worldgen: a period without farming has no people", "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(1));
    Period wild = period_named(default_periods(), "medieval");
    wild.cropped_share = 0.0;
    const Habitation h = settle(atlas, wild);
    REQUIRE(h.fed == 0.0);
    const auto none = [](float people) { return people == 0.0f; };
    REQUIRE(std::all_of(h.farmland_share.begin(), h.farmland_share.end(), none));
    REQUIRE(std::all_of(h.farmers.begin(), h.farmers.end(), none));
    REQUIRE(std::all_of(h.city_people.begin(), h.city_people.end(), none));
    REQUIRE(connect(atlas, h).legs.empty());
}

TEST_CASE("worldgen: a picture of a town made in strips is the same picture",
          "[worldgen][people]") {
    const WorldAtlas atlas = generate(planet(1));
    const Terrain terrain(atlas);
    Places people(terrain, in(atlas, "medieval"));
    const Place town = people.cities(1).at(0);
    View view;
    view.latitude_deg = town.latitude_deg;
    view.longitude_deg = town.longitude_deg;
    view.half_width = 2.0 / 6371.0;
    view.width = view.height = 90;
    const MapImage whole = render_view(terrain, MapLayer::natural, view, {&people});
    REQUIRE(whole.rgb != render_view(terrain, MapLayer::natural, view).rgb);

    std::vector<uint8_t> joined;
    Places others(terrain, in(atlas, "medieval"));  // as another worker would have
    for (view.top = 0, view.rows = 30; view.top < 90; view.top += 30) {
        const MapImage strip = render_view(terrain, MapLayer::natural, view, {&others});
        joined.insert(joined.end(), strip.rgb.begin(), strip.rgb.end());
    }
    REQUIRE(joined == whole.rgb);
}

TEST_CASE("worldgen: the list of periods is read strictly", "[worldgen][people]") {
    const std::string header =
        "key,name,year,cropped_share,net_yield,km2_per_worker,land_haul_km,river_haul_km,"
        "sea_haul_km,walk_km,commute_km,town_density,street_order,mine_depth_m,ore_per_miner,"
        "main_road_km,motorway_km,railway_km,bridge_m,"
        "sought\n";
    const std::string fine =
        "elves,Elves,1,0.05,52,0.0135,450,4000,12000,1.2,4,16000,0,100,30,0,0,0,20,";
    REQUIRE(periods_from_csv(header + fine + "salt|mithril\n").at(0).sought.size() == 2);
    REQUIRE_THROWS_AS(periods_from_csv(""), WorldGenError);
    REQUIRE_THROWS_AS(periods_from_csv(fine + "salt\n"), WorldGenError);  // no header
    REQUIRE_THROWS_AS(periods_from_csv(header + fine + "salt\n" + fine + "salt\n"), WorldGenError);
    REQUIRE_THROWS_AS(periods_from_csv(header + "elves,Elves\n"), WorldGenError);
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string line = fine + "salt\n";
        return header + line.replace(line.find(from), from.size(), to);
    };
    REQUIRE_THROWS_AS(periods_from_csv(with("0.05", "1.5")), WorldGenError);
    REQUIRE_THROWS_AS(periods_from_csv(with("16000", "many")), WorldGenError);
    REQUIRE_THROWS_AS(periods_from_csv(with("450", "0")), WorldGenError);
    REQUIRE_THROWS_AS(period_named(default_periods(), "space_age"), WorldGenError);
}
