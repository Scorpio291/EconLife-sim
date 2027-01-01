#pragma once

// Magic fields and anomalous zones: an optional layer for games that want them.
//
// It reads a finished planet and changes nothing in it, so the natural world can
// always be seen beneath. Where magic comes from is a rule of the setting, kept in
// data. What follows is not: a zone where nothing grows has no farms, so nobody
// builds a town on it, and roads go round it.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/world_atlas.h"

namespace worldgen {

// What magic can change. 1 leaves it as nature made it.
struct MagicEffect {
    double food_yield = 1.0;
    double travel_effort = 1.0;
};

// One line of data/magic_fields.csv, which explains the fields.
struct MagicField {
    struct Source {
        enum class Kind : uint8_t { everywhere, boundary, setting, deposit, field };
        Kind kind = Kind::everywhere;
        std::string name;   // of the setting, commodity or field
        uint32_t what = 0;  // setting bit, or position of the field
        double strength = 0.0;
    };
    std::string key;
    std::string name;
    std::vector<Source> sources;
    double falloff_km = 0.0;
    double patch_km = 0.0;
    double patchiness = 0.0;
    MagicEffect full;  // at strength 1
    std::array<uint8_t, 3> color{};
};

// One line of data/magic_zones.csv.
struct MagicZoneKind {
    enum class Where : uint8_t { land, sea, any };
    std::string key;
    std::string name;
    uint32_t field = kNowhere;  // position in the list of fields, or any
    double min_strength = 0.0;
    uint16_t settings = 0;
    Where where = Where::any;
    double per_million_km2 = 0.0;
    double min_km = 0.0;
    double max_km = 0.0;
    MagicEffect inside;
    std::vector<std::string> tags;
    std::array<uint8_t, 3> color{};
};

struct MagicRules {
    std::vector<MagicField> fields;
    std::vector<MagicZoneKind> zones;
};

// The examples in data/.
const MagicRules& default_magic_rules();
// Throws WorldGenError and names every problem. A field may use only fields above it.
MagicRules magic_rules_from_csv(const std::string& fields, const std::string& zones);

struct MagicZone {
    uint64_t id = 0;
    uint16_t kind = 0;  // position in MagicRules::zones
    std::string name;
    double latitude_deg = 0.0;
    double longitude_deg = 0.0;
    double radius_km = 0.0;  // on average; the edge is uneven
    uint32_t cell = 0;
};

class Magic {
   public:
    const MagicRules& rules() const { return rules_; }
    // Strength of each field, 0 to 1, in step with the atlas's cells.
    const std::vector<std::vector<float>>& strength() const { return strength_; }
    const std::vector<MagicZone>& zones() const { return zones_; }

    std::size_t cell_count() const { return over_.size(); }

    // On average over a cell.
    const MagicEffect& over(uint32_t cell) const { return over_[cell]; }
    // At a point, a unit vector as in terrain.h, inside `cell`.
    MagicEffect at(double x, double y, double z, uint32_t cell) const;
    // The zone that holds a point, as a position in zones(), or kNowhere.
    uint32_t zone_at(double x, double y, double z, uint32_t cell) const;

   private:
    friend Magic enchant(const WorldAtlas& atlas, const MagicRules& rules);
    MagicRules rules_;
    uint64_t seed_ = 0;
    double radius_km_ = 0.0;
    std::vector<std::vector<float>> strength_;
    std::vector<MagicZone> zones_;
    std::vector<MagicEffect> fields_over_, over_;
    std::vector<std::vector<uint32_t>> near_;  // per cell: zones that may reach into it
};

Magic enchant(const WorldAtlas& atlas, const MagicRules& rules = default_magic_rules());

}  // namespace worldgen
