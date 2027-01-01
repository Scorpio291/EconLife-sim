// Reads and writes the list of deposit types.

#include <limits>
#include <sstream>
#include <utility>

#include "csv.h"
#include "worldgen/geology.h"
#include "worldgen/world_spec.h"

namespace worldgen {

namespace {

const char* const kBuiltIn =
#include "deposit_types.inc"
    ;

constexpr const char* kHeader =
    "key,name,commodity,by_products,settings,rocks,where,life,min_age_myr,max_age_myr,"
    "min_sediment_km,per_million_km2,median_mt,tonnes_spread,grade_pct,grade_spread,"
    "min_depth_m,max_depth_m";

const std::vector<std::string>& where_names() {
    static const std::vector<std::string> names = {"land", "shelf", "any"};
    return names;
}
const std::vector<std::string>& life_names() {
    static const std::vector<std::string> names = {"none", "photosynthesis", "sea_life",
                                                   "land_plants"};
    return names;
}

std::string joined(unsigned bits, const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if ((bits >> i & 1u) != 0u)
            out += (out.empty() ? "" : "|") + names[i];
    }
    return out;
}

}  // namespace

const std::vector<std::string>& setting_names() {
    static const std::vector<std::string> names = {
        "volcanic_arc", "mountain_belt", "old_belt",        "rift",     "stable_interior",
        "margin",       "foreland",      "spreading_ridge", "deep_sea", "hot_spot",
        "weathered",    "salt_basin",    "river_gravel",    "bog"};
    return names;
}

const std::vector<std::string>& rock_names() {
    static const std::vector<std::string> names = {"sea_floor", "shield",    "folded",
                                                   "volcanic",  "sandstone", "limestone"};
    return names;
}

const std::vector<DepositType>& default_deposit_types() {
    static const std::vector<DepositType> types = deposit_types_from_csv(kBuiltIn);
    return types;
}

std::vector<DepositType> deposit_types_from_csv(const std::string& text) {
    constexpr double kMost = 1.0e9;
    std::vector<DepositType> types;
    read_table(text, "deposit types", kHeader, [&](const TableLine& line) {
        DepositType t;
        t.key = line.word(0, "key");
        t.name = line.text(1);
        t.commodity = line.word(2, "commodity");
        if (!line.text(3).empty()) {
            for (const std::string& item : split(line.text(3), '|')) {
                const std::size_t colon = item.find(':');
                if (colon == std::string::npos || colon == 0) {
                    line.problem("by_products must look like silver:0.002");
                    continue;
                }
                t.by_products.push_back(
                    {item.substr(0, colon),
                     line.number(item.substr(colon + 1), "by-product grade", 0.0, 100.0) / 100.0});
            }
        }
        t.settings = static_cast<uint16_t>(line.bits(4, "setting", setting_names()));
        t.rocks = static_cast<uint8_t>(line.bits(5, "rock", rock_names()));
        t.where =
            static_cast<DepositType::Where>(line.choice(line.text(6), "place", where_names()));
        t.life = static_cast<DepositType::Life>(line.choice(line.text(7), "life", life_names()));
        t.min_age_myr = line.number(8, "min_age_myr", 0.0, kMost);
        t.max_age_myr =
            line.text(9).empty() ? kMost : line.number(9, "max_age_myr", t.min_age_myr, kMost);
        t.min_sediment_km = line.number(10, "min_sediment_km", 0.0, 100.0);
        t.per_million_km2 = line.number(11, "per_million_km2", 0.0, 10000.0);
        t.median_mt = line.number(12, "median_mt", 0.0, kMost);
        t.tonnes_spread = line.number(13, "tonnes_spread", 0.0, 3.0);
        t.grade = line.number(14, "grade_pct", 0.0, 100.0) / 100.0;
        t.grade_spread = line.number(15, "grade_spread", 0.0, 3.0);
        t.min_depth_m = line.number(16, "min_depth_m", 0.0, 20000.0);
        t.max_depth_m = line.number(17, "max_depth_m", t.min_depth_m, 20000.0);
        types.push_back(std::move(t));
    });
    if (types.size() > std::numeric_limits<uint16_t>::max())
        throw WorldGenError("too many deposit types");
    return types;
}

std::string deposit_types_to_csv(const std::vector<DepositType>& types) {
    std::ostringstream out;
    out.precision(10);
    out << kHeader << '\n';
    for (const DepositType& t : types) {
        out << t.key << ',' << t.name << ',' << t.commodity << ',';
        const char* mark = "";
        for (const ByProduct& b : t.by_products) {
            out << mark << b.commodity << ':' << b.grade * 100.0;
            mark = "|";
        }
        out << ',' << joined(t.settings, setting_names()) << ',' << joined(t.rocks, rock_names())
            << ',' << where_names()[static_cast<std::size_t>(t.where)] << ','
            << life_names()[static_cast<std::size_t>(t.life)] << ',' << t.min_age_myr << ','
            << t.max_age_myr << ',' << t.min_sediment_km << ',' << t.per_million_km2 << ','
            << t.median_mt << ',' << t.tonnes_spread << ',' << t.grade * 100.0 << ','
            << t.grade_spread << ',' << t.min_depth_m << ',' << t.max_depth_m << '\n';
    }
    return out.str();
}

}  // namespace worldgen
