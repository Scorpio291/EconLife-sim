#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <map>
#include <string>

#include "made.h"
#include "worldgen/generator.h"

using namespace worldgen;
using Catch::Matchers::WithinRel;

namespace {

WorldSpec planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return spec;
}

struct Found {
    std::size_t count = 0;
    double tonnes = 0.0;  // of the commodity itself
};
std::map<std::string, Found> by_commodity(const WorldAtlas& atlas) {
    std::map<std::string, Found> out;
    const DepositLayer& d = atlas.deposits;
    for (std::size_t i = 0; i < d.size(); ++i) {
        Found& f = out[atlas.deposit_types[d.type[i]].commodity];
        ++f.count;
        f.tonnes += d.ore_tonnes[i] * static_cast<double>(d.grade[i]);
    }
    return out;
}

DepositType type_named(const std::string& key) {
    for (const DepositType& t : default_deposit_types()) {
        if (t.key == key)
            return t;
    }
    throw WorldGenError("no type " + key);
}

}  // namespace

TEST_CASE("worldgen: every deposit lies where its kind can form", "[worldgen]") {
    // Checked against the list itself, not with the generator's own rule.
    std::size_t seen = 0;
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const WorldAtlas atlas = made(planet(seed));
        const PhysicalLayer& p = atlas.physical;
        const DepositLayer& d = atlas.deposits;
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < d.size(); ++i) {
            const DepositType& t = atlas.deposit_types[d.type[i]];
            const uint32_t c = d.cell[i];
            const bool sea = p.surface[c] == static_cast<uint8_t>(Surface::ocean);
            const bool setting = t.settings == 0 || (t.settings & p.setting[c]) != 0;
            const bool rock = t.rocks == 0 || (t.rocks & (1 << p.rock[c])) != 0;
            const bool place = t.where == DepositType::Where::any || !sea ||
                               (t.where == DepositType::Where::shelf &&
                                p.crust[c] == static_cast<uint8_t>(CrustType::continental));
            const bool deep = static_cast<double>(d.depth_m[i]) >= t.min_depth_m - 0.01 &&
                              static_cast<double>(d.depth_m[i]) <= t.max_depth_m + 0.01;
            const bool real = d.ore_tonnes[i] > 0.0 && d.grade[i] > 0.0f && d.grade[i] <= 1.0f;
            if (!setting || !rock || !place || !deep || !real ||
                atlas.index_at(d.latitude_deg[i], d.longitude_deg[i]) != c)
                ++wrong;
        }
        CAPTURE(seed);
        REQUIRE(wrong == 0);
        seen += d.size();
    }
    REQUIRE(seen > 10000);
}

TEST_CASE("worldgen: rocks follow from what the plates did", "[worldgen]") {
    const WorldAtlas atlas = made(planet(2));
    const PhysicalLayer& p = atlas.physical;
    std::array<double, 6> land{};
    double all = 0.0;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        const bool continental = p.crust[i] == static_cast<uint8_t>(CrustType::continental);
        REQUIRE(p.rock[i] < rock_names().size());
        REQUIRE((!continental || p.rock[i] != static_cast<uint8_t>(Rock::sea_floor)));
        REQUIRE(p.sediment_km[i] >= 0.0f);
        REQUIRE(p.rock_age_myr[i] >= 0.0f);
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            continue;
        land[p.rock[i]] += p.area_km2[i];
        all += p.area_km2[i];
    }
    // On Earth layered rock covers about two thirds of the land.
    const double layered = (land[4] + land[5]) / all;
    REQUIRE(layered > 0.4);
    REQUIRE(layered < 0.8);
    REQUIRE(land[1] > 0.0);
    REQUIRE(land[2] > 0.0);
    REQUIRE(land[3] > 0.0);
}

TEST_CASE("worldgen: life decides which fuels exist", "[worldgen]") {
    const auto with = [](double oxygen, double sea, double plants) {
        WorldSpec spec = planet(4);
        spec.life = {oxygen, sea, plants};
        return by_commodity(generate(spec));
    };
    const std::map<std::string, Found> earth = with(3000.0, 600.0, 400.0);
    REQUIRE(earth.at("coal").count > 0);
    REQUIRE(earth.at("oil").count > 0);

    const std::map<std::string, Found> no_plants = with(3000.0, 600.0, 0.0);
    REQUIRE(no_plants.count("coal") == 0);
    REQUIRE(no_plants.count("peat") == 0);
    REQUIRE(no_plants.at("oil").count == earth.at("oil").count);
    REQUIRE(no_plants.at("copper").tonnes == earth.at("copper").tonnes);

    const std::map<std::string, Found> dead = with(0.0, 0.0, 0.0);
    for (const char* fuel : {"coal", "peat", "oil", "gas", "phosphate_rock"})
        REQUIRE(dead.count(fuel) == 0);
    REQUIRE(dead.at("gold").count == earth.at("gold").count);
}

TEST_CASE("worldgen: an Earth-like planet holds about as much as Earth", "[worldgen]") {
    // USGS Mineral Commodity Summaries 2026, tonnes: iron over 260 billion; copper
    // 1.5 billion found and 3.5 billion thought to be there; bauxite ore 55 to 75
    // billion; phosphate rock over 300 billion. A planet differs from seed to seed,
    // so the mean of six is held to within a factor of 2.5.
    std::map<std::string, double> mean;
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        for (const auto& [name, found] : by_commodity(made(planet(seed))))
            mean[name] += found.tonnes / 6.0;
    }
    const auto near = [&](const char* name, double earth) {
        CAPTURE(name, mean[name], earth);
        REQUIRE(mean[name] > earth / 2.5);
        REQUIRE(mean[name] < earth * 2.5);
    };
    near("iron", 260.0e9);
    near("copper", 5.0e9);
    near("aluminium", 65.0e9 * 0.24);
    near("phosphate_rock", 300.0e9);
}

TEST_CASE("worldgen: richness scales tonnage and moves nothing", "[worldgen]") {
    WorldSpec spec = planet(5);
    const WorldAtlas plain = generate(spec);
    spec.resources.richness = 3.0;
    const WorldAtlas rich = generate(spec);
    REQUIRE(rich.deposits.latitude_deg == plain.deposits.latitude_deg);
    REQUIRE(rich.deposits.type == plain.deposits.type);
    REQUIRE(rich.deposits.grade == plain.deposits.grade);
    REQUIRE(rich.physical.elevation_m == plain.physical.elevation_m);
    for (std::size_t i = 0; i < plain.deposits.size(); i += 101)
        REQUIRE_THAT(rich.deposits.ore_tonnes[i],
                     WithinRel(3.0 * plain.deposits.ore_tonnes[i], 1e-12));
}

TEST_CASE("worldgen: a game can bring its own deposit types", "[worldgen]") {
    const WorldAtlas plain = made(planet(6));
    std::vector<DepositType> types = default_deposit_types();
    DepositType star = type_named("gold_quartz");
    star.key = "star_iron_vein";
    star.name = "Star iron";
    star.commodity = "star_iron";
    types.insert(types.begin(), star);  // moves every other type down the list
    const WorldAtlas more = generate(planet(6), types);

    std::map<std::string, Found> a = by_commodity(plain), b = by_commodity(more);
    REQUIRE(b.at("star_iron").count > 0);
    b.erase("star_iron");
    REQUIRE(a.size() == b.size());
    for (const auto& [name, found] : a) {
        CAPTURE(name);
        REQUIRE(b.at(name).count == found.count);
        REQUIRE(b.at(name).tonnes == found.tonnes);
    }
}

TEST_CASE("worldgen: the list of deposit types is read strictly", "[worldgen]") {
    const std::string good = deposit_types_to_csv(default_deposit_types());
    REQUIRE(deposit_types_to_csv(deposit_types_from_csv(good)) == good);

    const std::string header = good.substr(0, good.find('\n') + 1);
    const std::string fine =
        "ruby,Ruby,ruby,,old_belt,folded,land,none,0,,0,10,1,0.5,0.1,0.2,0,100\n";
    REQUIRE(deposit_types_from_csv(header + fine).size() == 1);
    REQUIRE_THROWS_AS(deposit_types_from_csv(""), WorldGenError);
    REQUIRE_THROWS_AS(deposit_types_from_csv(fine), WorldGenError);                  // no header
    REQUIRE_THROWS_AS(deposit_types_from_csv(header + fine + fine), WorldGenError);  // twice
    REQUIRE_THROWS_AS(deposit_types_from_csv(header + "ruby,Ruby\n"), WorldGenError);
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string line = fine;
        return header + line.replace(line.find(from), from.size(), to);
    };
    REQUIRE_THROWS_AS(deposit_types_from_csv(with("old_belt", "finance_hub")), WorldGenError);
    REQUIRE_THROWS_AS(deposit_types_from_csv(with("folded", "cheese")), WorldGenError);
    REQUIRE_THROWS_AS(deposit_types_from_csv(with("none", "dragons")), WorldGenError);
    REQUIRE_THROWS_AS(deposit_types_from_csv(with("0.1,", "140,")), WorldGenError);
}
