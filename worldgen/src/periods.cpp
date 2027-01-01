#include <utility>

#include "csv.h"
#include "worldgen/habitation.h"

namespace worldgen {

namespace {
const char* const kBuiltIn =
#include "periods.inc"
    ;
constexpr const char* kHeader =
    "key,name,year,cropped_share,net_yield,km2_per_worker,land_haul_km,river_haul_km,"
    "sea_haul_km,walk_km,commute_km,town_density,street_order,mine_depth_m,ore_per_miner,"
    "main_road_km,motorway_km,railway_km,bridge_m,sought";
}  // namespace

const std::vector<Period>& default_periods() {
    static const std::vector<Period> periods = periods_from_csv(kBuiltIn);
    return periods;
}

std::vector<Period> periods_from_csv(const std::string& text) {
    std::vector<Period> out;
    read_table(text, "periods", kHeader, [&](const TableLine& line) {
        Period p;
        p.key = line.word(0, "key");
        p.name = line.text(1);
        p.year = static_cast<int>(line.number(2, "year", -1.0e6, 1.0e6));
        p.cropped_share = line.number(3, "cropped_share", 0.0, 1.0);
        p.net_yield = line.number(4, "net_yield", 1.0, 5000.0);
        p.km2_per_worker = line.number(5, "km2_per_worker", 0.001, 100.0);
        p.land_haul_km = line.number(6, "land_haul_km", 10.0, 1.0e6);
        p.river_haul_km = line.number(7, "river_haul_km", 10.0, 1.0e6);
        p.sea_haul_km = line.number(8, "sea_haul_km", 10.0, 1.0e6);
        p.walk_km = line.number(9, "walk_km", 0.3, 50.0);
        p.commute_km = line.number(10, "commute_km", 0.5, 500.0);
        p.town_density = line.number(11, "town_density", 100.0, 100000.0);
        p.street_order = line.number(12, "street_order", 0.0, 1.0);
        p.mine_depth_m = line.number(13, "mine_depth_m", 0.0, 20000.0);
        p.ore_per_miner = line.number(14, "ore_per_miner", 0.1, 1.0e6);
        p.main_road_km = line.number(15, "main_road_km", 0.0, 1.0e5);
        p.motorway_km = line.number(16, "motorway_km", 0.0, 1.0e5);
        p.railway_km = line.number(17, "railway_km", 0.0, 1.0e5);
        p.bridge_m = line.number(18, "bridge_m", 0.0, 1.0e5);
        if (!line.text(19).empty())
            p.sought = split(line.text(19), '|');
        out.push_back(std::move(p));
    });
    return out;
}

const Period& period_named(const std::vector<Period>& periods, const std::string& key) {
    std::string known;
    for (const Period& p : periods) {
        if (p.key == key)
            return p;
        known += (known.empty() ? "" : ", ") + p.key;
    }
    throw WorldGenError("unknown period '" + key + "'; use " + known);
}

}  // namespace worldgen
