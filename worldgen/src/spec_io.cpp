#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <vector>

#include "worldgen/world_spec.h"

namespace worldgen {

using nlohmann::json;

namespace {

[[noreturn]] void refuse(const std::vector<std::string>& problems) {
    std::string text = "world spec refused:";
    for (const std::string& p : problems)
        text += "\n  - " + p;
    throw WorldGenError(text);
}

// Reads the keys of one JSON object and reports every key nobody asked for.
class Reader {
   public:
    Reader(const json& object, std::string prefix, std::vector<std::string>& problems)
        : object_(object), prefix_(std::move(prefix)), problems_(problems) {
        if (!object_.is_object())
            problems_.push_back((prefix_.empty() ? "the file" : prefix_) + " must be an object");
    }

    void number(const char* key, double& out) {
        if (const json* v = find(key)) {
            if (v->is_number())
                out = v->get<double>();
            else
                problems_.push_back(name(key) + " must be a number");
        }
    }
    template <typename Int>
    void whole(const char* key, Int& out) {
        if (const json* v = find(key)) {
            if (v->is_number_unsigned() &&
                v->get<uint64_t>() <= static_cast<uint64_t>(std::numeric_limits<Int>::max()))
                out = static_cast<Int>(v->get<uint64_t>());
            else
                problems_.push_back(name(key) + " must be a whole number, 0 or more");
        }
    }
    const json* find(const char* key) {
        known_.insert(key);
        if (!object_.is_object())
            return nullptr;
        const auto it = object_.find(key);
        return it == object_.end() ? nullptr : &*it;
    }
    void finish() {
        if (!object_.is_object())
            return;
        for (const auto& [key, value] : object_.items()) {
            if (known_.count(key) == 0)
                problems_.push_back("unknown setting " + name(key.c_str()));
        }
    }

   private:
    std::string name(const char* key) const {
        return prefix_.empty() ? std::string(key) : prefix_ + "." + key;
    }
    const json& object_;
    std::string prefix_;
    std::vector<std::string>& problems_;
    std::set<std::string> known_;
};

std::vector<std::string> problems_with(const WorldSpec& spec) {
    std::vector<std::string> out;
    const auto range = [&](const char* what, double value, double low, double high) {
        if (!(value >= low && value <= high)) {
            out.push_back(std::string(what) + " must be between " + json(low).dump() + " and " +
                          json(high).dump());
        }
    };
    if (spec.schema_version != kSpecSchemaVersion)
        out.push_back("schema_version must be " + std::to_string(kSpecSchemaVersion));
    // Coarser cells cannot hold a mountain belt; finer ones do not fit a whole
    // planet in memory and belong to refinement.
    range("base_resolution", spec.base_resolution, 2, 5);
    // The relief model assumes a rocky body with moving plates and an ocean.
    range("planet.radius_km", spec.planet.radius_km, 2000.0, 12000.0);
    range("planet.surface_gravity_ms2", spec.planet.surface_gravity_ms2, 2.0, 30.0);
    range("planet.axial_tilt_degrees", spec.planet.axial_tilt_degrees, 0.0, 90.0);
    // As far as the climate models reach that the winds are scaled by. On longer days the
    // night side freezes, which months cannot show; on shorter ones the planet bulges.
    range("planet.day_hours", spec.planet.day_hours, 6.0, 240.0);
    range("planet.air_bar", spec.planet.air_bar, 0.25, 4.0);
    range("planet.solar_distance_au", spec.planet.solar_distance_au, 0.01, 100.0);
    range("planet.star_luminosity_solar", spec.planet.star_luminosity_solar, 0.0001, 1000.0);
    range("planet.impact_rate", spec.planet.impact_rate, 0.0, 100.0);
    range("surface.land_fraction", spec.surface.land_fraction, 0.02, 0.95);
    if (spec.surface.plate_count != 0)
        range("surface.plate_count", spec.surface.plate_count, 2, 100);
    range("life.photosynthesis_myr_ago", spec.life.photosynthesis_myr_ago, 0.0, 4500.0);
    // Both need the oxygen that photosynthesis makes.
    range("life.sea_life_myr_ago", spec.life.sea_life_myr_ago, 0.0,
          spec.life.photosynthesis_myr_ago);
    range("life.land_plants_myr_ago", spec.life.land_plants_myr_ago, 0.0,
          spec.life.photosynthesis_myr_ago);
    range("resources.richness", spec.resources.richness, 0.01, 100.0);
    return out;
}

}  // namespace

void validate(const WorldSpec& spec) {
    const std::vector<std::string> problems = problems_with(spec);
    if (!problems.empty())
        refuse(problems);
}

WorldSpec spec_from_json(const std::string& text) {
    std::vector<std::string> problems;
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded())
        refuse({"the file is not valid JSON"});

    WorldSpec spec;
    Reader top(root, "", problems);
    if (root.is_object() && !root.contains("schema_version"))
        problems.push_back("schema_version is missing");
    top.whole("schema_version", spec.schema_version);
    top.whole("seed", spec.seed);
    top.whole("base_resolution", spec.base_resolution);
    if (const json* planet = top.find("planet")) {
        Reader r(*planet, "planet", problems);
        r.number("radius_km", spec.planet.radius_km);
        r.number("surface_gravity_ms2", spec.planet.surface_gravity_ms2);
        r.number("axial_tilt_degrees", spec.planet.axial_tilt_degrees);
        r.number("day_hours", spec.planet.day_hours);
        r.number("air_bar", spec.planet.air_bar);
        r.number("solar_distance_au", spec.planet.solar_distance_au);
        r.number("star_luminosity_solar", spec.planet.star_luminosity_solar);
        r.number("impact_rate", spec.planet.impact_rate);
        r.finish();
    }
    if (const json* surface = top.find("surface")) {
        Reader r(*surface, "surface", problems);
        r.whole("plate_count", spec.surface.plate_count);
        r.number("land_fraction", spec.surface.land_fraction);
        r.finish();
    }
    if (const json* life = top.find("life")) {
        Reader r(*life, "life", problems);
        r.number("photosynthesis_myr_ago", spec.life.photosynthesis_myr_ago);
        r.number("sea_life_myr_ago", spec.life.sea_life_myr_ago);
        r.number("land_plants_myr_ago", spec.life.land_plants_myr_ago);
        r.finish();
    }
    if (const json* resources = top.find("resources")) {
        Reader r(*resources, "resources", problems);
        r.number("richness", spec.resources.richness);
        r.finish();
    }
    top.finish();
    for (const std::string& p : problems_with(spec))
        problems.push_back(p);
    if (!problems.empty())
        refuse(problems);
    return spec;
}

std::string spec_to_json(const WorldSpec& spec) {
    const json out = {
        {"schema_version", spec.schema_version},
        {"seed", spec.seed},
        {"base_resolution", spec.base_resolution},
        {"planet",
         {{"radius_km", spec.planet.radius_km},
          {"surface_gravity_ms2", spec.planet.surface_gravity_ms2},
          {"axial_tilt_degrees", spec.planet.axial_tilt_degrees},
          {"day_hours", spec.planet.day_hours},
          {"air_bar", spec.planet.air_bar},
          {"solar_distance_au", spec.planet.solar_distance_au},
          {"star_luminosity_solar", spec.planet.star_luminosity_solar},
          {"impact_rate", spec.planet.impact_rate}}},
        {"surface",
         {{"plate_count", spec.surface.plate_count},
          {"land_fraction", spec.surface.land_fraction}}},
        {"life",
         {{"photosynthesis_myr_ago", spec.life.photosynthesis_myr_ago},
          {"sea_life_myr_ago", spec.life.sea_life_myr_ago},
          {"land_plants_myr_ago", spec.life.land_plants_myr_ago}}},
        {"resources", {{"richness", spec.resources.richness}}},
    };
    return out.dump(2) + "\n";
}

}  // namespace worldgen
