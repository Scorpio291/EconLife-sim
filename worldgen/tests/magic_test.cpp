#include "worldgen/magic.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <memory>

#include "worldgen/generator.h"
#include "worldgen/habitation.h"
#include "worldgen/map_image.h"
#include "worldgen/network.h"

using namespace worldgen;

namespace {

WorldSpec planet(uint64_t seed) {
    WorldSpec spec;
    spec.seed = seed;
    spec.base_resolution = 3;
    return spec;
}

Habitation medieval(const WorldAtlas& atlas, std::shared_ptr<const Magic> magic = nullptr) {
    return settle(atlas, period_named(default_periods(), "medieval"), std::move(magic));
}

std::array<double, 3> direction(double latitude_deg, double longitude_deg) {
    const double lat = latitude_deg * 3.14159265358979 / 180.0;
    const double lng = longitude_deg * 3.14159265358979 / 180.0;
    return {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
}

const std::string kFields =
    "key,name,sources,falloff_km,patch_km,patchiness,food_yield,travel_effort,color\n";
const std::string kZones =
    "key,name,field,min_strength,settings,where,per_million_km2,min_km,max_km,food_yield,"
    "travel_effort,tags,color\n";

}  // namespace

TEST_CASE("worldgen: magic without effects changes nothing", "[worldgen][magic]") {
    const WorldAtlas atlas = generate(planet(1));
    const uint64_t before = content_hash(atlas);
    MagicRules rules = default_magic_rules();
    for (MagicField& f : rules.fields)
        f.full = {};
    for (MagicZoneKind& z : rules.zones)
        z.inside = {};
    const auto magic = std::make_shared<Magic>(enchant(atlas, rules));
    REQUIRE(magic->zones().size() > 50);
    REQUIRE(content_hash(atlas) == before);

    const Habitation plain = medieval(atlas), same = medieval(atlas, magic);
    REQUIRE(same.farmers == plain.farmers);
    REQUIRE(same.city_people == plain.city_people);
    const Network a = connect(atlas, plain), b = connect(atlas, same);
    REQUIRE(a.legs.size() == b.legs.size());
    REQUIRE(
        std::equal(a.legs.begin(), a.legs.end(), b.legs.begin(), [](const Leg& x, const Leg& y) {
            return x.a == y.a && x.b == y.b && x.road == y.road && x.travel == y.travel;
        }));
}

TEST_CASE("worldgen: fields and zones follow their rules", "[worldgen][magic]") {
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const WorldAtlas atlas = generate(planet(seed));
        const Magic magic = enchant(atlas);
        const MagicRules& rules = magic.rules();
        std::map<std::size_t, std::size_t> count;
        std::size_t wrong = 0, misplaced = 0;
        for (uint32_t k = 0; k < magic.zones().size(); ++k) {
            const MagicZone& z = magic.zones()[k];
            const MagicZoneKind& kind = rules.zones[z.kind];
            ++count[z.kind];
            const bool sea = atlas.physical.surface[z.cell] == static_cast<uint8_t>(Surface::ocean);
            wrong += kind.where == MagicZoneKind::Where::land && sea;
            wrong += kind.settings != 0 && (atlas.physical.setting[z.cell] & kind.settings) == 0;
            wrong += kind.field != kNowhere &&
                     static_cast<double>(magic.strength()[kind.field][z.cell]) < kind.min_strength;
            wrong += 2.0 * z.radius_km < kind.min_km || 2.0 * z.radius_km > kind.max_km;
            const auto at = direction(z.latitude_deg, z.longitude_deg);
            misplaced += magic.zone_at(at[0], at[1], at[2], z.cell) == kNowhere;
        }
        CAPTURE(seed);
        REQUIRE(wrong == 0);
        REQUIRE(misplaced == 0);
        REQUIRE(count.size() == rules.zones.size());
        for (const std::vector<float>& field : magic.strength()) {
            const auto [low, high] = std::minmax_element(field.begin(), field.end());
            REQUIRE(*low >= 0.0f);
            REQUIRE(*high <= 1.0f);
            REQUIRE(*high > 0.5f);
        }
    }
}

TEST_CASE("worldgen: nobody farms a dead zone, and roads go round it", "[worldgen][magic]") {
    const WorldAtlas atlas = generate(planet(1));
    const Terrain terrain(atlas);
    // One kind of zone alone, and large, so that whole cells lie inside.
    const MagicRules rules =
        magic_rules_from_csv(kFields + "calm,Calm,everywhere:0,100,1000,0,1,1,ffffff\n",
                             kZones + "dead,Dead,,0,,land,3,500,700,0,5,,000000\n");
    const auto magic = std::make_shared<Magic>(enchant(atlas, rules));
    const Habitation plain = medieval(atlas);
    Places places(terrain, medieval(atlas, magic));
    const Habitation& h = places.habitation();

    std::size_t dead = 0, missed = 0, villages = 0, lost = 0;
    for (uint32_t i = 0; i < atlas.cell_count(); ++i) {
        const double food = magic->over(i).food_yield;
        if (food == 0.0) {
            dead += plain.farmers[i] > 1.0f;
            missed += h.farmers[i] > 0.0f || h.city_people[i] > 0.0f;
        } else if (food < 1.0 && h.farmers[i] > 1.0f && villages < 1500) {
            for (const Place& p : places.in_cell(i)) {
                const auto at = direction(p.latitude_deg, p.longitude_deg);
                if (p.kind == Place::Kind::mine)  // the ore is where it is, and food is sent in
                    continue;
                ++villages;
                lost += magic->at(at[0], at[1], at[2], i).food_yield == 0.0;
            }
        }
    }
    REQUIRE(dead > 50);
    REQUIRE(missed == 0);
    REQUIRE(villages > 300);
    REQUIRE(lost == 0);

    const auto crossing = [&](const Habitation& people) {
        double inside = 0.0, all = 0.0;
        for (const Leg& leg : connect(atlas, people).legs) {
            const bool in =
                magic->over(leg.a).food_yield == 0.0 && magic->over(leg.b).food_yield == 0.0;
            (in ? inside : all) += 1.0;
        }
        return inside / (inside + all);
    };
    REQUIRE(crossing(h) < 0.2 * crossing(plain));
}

TEST_CASE("worldgen: adding a zone kind moves no other kind", "[worldgen][magic]") {
    const WorldAtlas atlas = generate(planet(2));
    MagicRules rules = default_magic_rules();
    const Magic all = enchant(atlas, rules);
    rules.zones.erase(rules.zones.begin() + 1);
    const Magic fewer = enchant(atlas, rules);
    std::size_t kept = 0, moved = 0;
    for (const MagicZone& z : fewer.zones()) {
        ++kept;
        moved += std::none_of(all.zones().begin(), all.zones().end(), [&](const MagicZone& o) {
            return o.id == z.id && o.latitude_deg == z.latitude_deg && o.radius_km == z.radius_km &&
                   o.name == z.name;
        });
    }
    REQUIRE(kept > 100);
    REQUIRE(moved == 0);
}

TEST_CASE("worldgen: magic rules are read strictly", "[worldgen][magic]") {
    const std::string aether = "aether,Aether,boundary:0.8,200,900,0.5,1,1,7c6cff\n";
    const std::string rift = "rift,Rift,aether,0.5,,any,1,3,20,1,3,time_loop,ffe27a\n";
    REQUIRE(magic_rules_from_csv(kFields + aether, kZones + rift).zones.at(0).field == 0);
    const auto refused = [&](const std::string& fields, const std::string& zones) {
        try {
            magic_rules_from_csv(fields, zones);
        } catch (const WorldGenError& e) {
            return std::string(e.what());
        }
        return std::string();
    };
    // A field can only be fed by one that is finished before it.
    const std::string loop = "glow,Glow,field.aether:1,200,900,0.5,1,1,7c6cff\n";
    REQUIRE(refused(kFields + aether + loop, kZones).empty());
    REQUIRE(refused(kFields + loop + aether, kZones).find("above this one") != std::string::npos);
    REQUIRE(!refused(kFields + "a,A,cheese:1,200,900,0.5,1,1,7c6cff\n", kZones).empty());
    REQUIRE(!refused(kFields + "a,A,boundary:1,200,900,0.5,1,1,purple\n", kZones).empty());
    REQUIRE(!refused(kFields + "a,A,boundary:1,200,900,0.5,1,0,7c6cff\n", kZones).empty());
    REQUIRE(!refused(kFields, kZones + rift).empty());  // its field is missing
    REQUIRE(!refused(aether, kZones).empty());          // no header
}

TEST_CASE("worldgen: a picture with magic made in strips is the same picture",
          "[worldgen][magic]") {
    const WorldAtlas atlas = generate(planet(1));
    const Terrain terrain(atlas);
    const Magic magic = enchant(atlas);
    const auto widest = std::max_element(
        magic.zones().begin(), magic.zones().end(),
        [](const MagicZone& a, const MagicZone& b) { return a.radius_km < b.radius_km; });
    View view;
    view.latitude_deg = widest->latitude_deg;
    view.longitude_deg = widest->longitude_deg;
    view.half_width = 1.5 * widest->radius_km / 6371.0;
    view.width = view.height = 90;
    const Layers on{nullptr, nullptr, &magic};
    for (const MapLayer layer : {MapLayer::natural, MapLayer::magic}) {
        view.top = view.rows = 0;
        const MapImage whole = render_view(terrain, layer, view, on);
        std::vector<uint8_t> joined;
        for (view.top = 0, view.rows = 30; view.top < 90; view.top += 30) {
            const MapImage strip = render_view(terrain, layer, view, on);
            joined.insert(joined.end(), strip.rgb.begin(), strip.rgb.end());
        }
        REQUIRE(joined == whole.rgb);
        view.top = view.rows = 0;
        // Other layers are drawn as if there were no magic.
        REQUIRE(render_view(terrain, MapLayer::temperature, view, on).rgb ==
                render_view(terrain, MapLayer::temperature, view).rgb);
    }
    REQUIRE(render_view(terrain, MapLayer::natural, view, on).rgb !=
            render_view(terrain, MapLayer::natural, view).rgb);
    REQUIRE_THROWS_AS(render_view(terrain, MapLayer::magic, view), WorldGenError);
}
