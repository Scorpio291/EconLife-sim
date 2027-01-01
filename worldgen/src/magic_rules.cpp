#include <algorithm>
#include <utility>

#include "csv.h"
#include "worldgen/geology.h"
#include "worldgen/magic.h"

namespace worldgen {

namespace {

const char* const kFields =
#include "magic_fields.inc"
    ;
const char* const kZones =
#include "magic_zones.inc"
    ;
constexpr const char* kFieldHeader =
    "key,name,sources,falloff_km,patch_km,patchiness,food_yield,travel_effort,color";
constexpr const char* kZoneHeader =
    "key,name,field,min_strength,settings,where,per_million_km2,min_km,max_km,food_yield,"
    "travel_effort,tags,color";

std::array<uint8_t, 3> color(const TableLine& line, std::size_t i) {
    const std::string& text = line.text(i);
    std::array<uint8_t, 3> out{};
    if (text.size() != 6 || text.find_first_not_of("0123456789abcdef") != std::string::npos) {
        line.problem("color must look like 7c6cff");
        return out;
    }
    for (std::size_t c = 0; c < 3; ++c)
        out[c] = static_cast<uint8_t>(std::stoul(text.substr(2 * c, 2), nullptr, 16));
    return out;
}

MagicEffect effect(const TableLine& line, std::size_t i) {
    // Travel can be made easier, but never free: every road would run through.
    return {line.number(i, "food_yield", 0.0, 10.0), line.number(i + 1, "travel_effort", 0.1, 1e3)};
}

uint32_t field_named(const std::vector<MagicField>& fields, const std::string& key) {
    for (uint32_t i = 0; i < fields.size(); ++i) {
        if (fields[i].key == key)
            return i;
    }
    return kNowhere;
}

MagicField::Source source(const TableLine& line, const std::string& text,
                          const std::vector<MagicField>& above) {
    using Kind = MagicField::Source::Kind;
    MagicField::Source out;
    const std::size_t colon = text.find(':');
    if (colon == std::string::npos) {
        line.problem("sources must look like boundary:0.8");
        return out;
    }
    out.name = text.substr(0, colon);
    out.strength = line.number(text.substr(colon + 1), "strength of a source", 0.0, 1.0);
    if (out.name == "everywhere") {
        out.kind = Kind::everywhere;
    } else if (out.name == "boundary") {
        out.kind = Kind::boundary;
    } else if (out.name.rfind("deposit.", 0) == 0) {
        out.kind = Kind::deposit;
        out.name = out.name.substr(8);
    } else if (out.name.rfind("field.", 0) == 0) {
        out.kind = Kind::field;
        out.name = out.name.substr(6);
        out.what = field_named(above, out.name);
        if (out.what == kNowhere)
            line.problem("no field '" + out.name + "' is listed above this one");
    } else {
        out.kind = Kind::setting;
        out.what = 1u << line.choice(out.name, "source", setting_names());
    }
    return out;
}

}  // namespace

const MagicRules& default_magic_rules() {
    static const MagicRules rules = magic_rules_from_csv(kFields, kZones);
    return rules;
}

MagicRules magic_rules_from_csv(const std::string& fields, const std::string& zones) {
    MagicRules out;
    read_table(fields, "magic fields", kFieldHeader, [&](const TableLine& line) {
        MagicField f;
        f.key = line.word(0, "key");
        f.name = line.text(1);
        for (const std::string& text : split(line.text(2), '|'))
            f.sources.push_back(source(line, text, out.fields));
        f.falloff_km = line.number(3, "falloff_km", 1.0, 1.0e5);
        f.patch_km = line.number(4, "patch_km", 10.0, 1.0e5);
        f.patchiness = line.number(5, "patchiness", 0.0, 1.0);
        f.full = effect(line, 6);
        f.color = color(line, 8);
        out.fields.push_back(std::move(f));
    });
    read_table(zones, "magic zones", kZoneHeader, [&](const TableLine& line) {
        MagicZoneKind z;
        z.key = line.word(0, "key");
        z.name = line.text(1);
        if (!line.text(2).empty()) {
            z.field = field_named(out.fields, line.text(2));
            if (z.field == kNowhere)
                line.problem("unknown field '" + line.text(2) + "'");
        }
        z.min_strength = line.number(3, "min_strength", 0.0, 1.0);
        z.settings = static_cast<uint16_t>(line.bits(4, "setting", setting_names()));
        z.where = static_cast<MagicZoneKind::Where>(
            line.choice(line.text(5), "place", {"land", "sea", "any"}));
        z.per_million_km2 = line.number(6, "per_million_km2", 0.0, 100.0);
        z.min_km = line.number(7, "min_km", 0.1, 3000.0);
        z.max_km = line.number(8, "max_km", z.min_km, 3000.0);
        z.inside = effect(line, 9);
        if (!line.text(11).empty())
            z.tags = split(line.text(11), '|');
        z.color = color(line, 12);
        out.zones.push_back(std::move(z));
    });
    return out;
}

}  // namespace worldgen
