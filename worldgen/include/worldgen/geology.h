#pragma once

// Rock, and the ore, fuel and salt that form in it.
//
// Which kinds of deposit exist is data: see data/deposit_types.csv. A game can
// add its own kinds or use another list. Deposits follow from the ground alone,
// so a setting about people or money can never move one.

#include <cstdint>
#include <string>
#include <vector>

namespace worldgen {

// Stored values: append new ones at the end, never renumber.
enum class Rock : uint8_t {
    sea_floor = 0,  // basalt of the ocean crust
    shield = 1,     // ancient granite and gneiss, worn flat
    folded = 2,     // squeezed and heated in a mountain belt, now or long ago
    volcanic = 3,   // lava, ash and the granite under volcanoes
    sandstone = 4,  // sand and mud laid down in layers
    limestone = 5,  // laid down in warm, shallow sea
};

// What has shaped the ground of a cell. Bits, since several can hold at once.
enum Setting : uint16_t {
    kVolcanicArc = 1u << 0,     // above a diving plate
    kMountainBelt = 1u << 1,    // being squeezed now
    kOldBelt = 1u << 2,         // squeezed long ago, worn down since
    kRift = 1u << 3,            // stretched
    kStableInterior = 1u << 4,  // none of these, for a very long time
    kMargin = 1u << 5,          // quiet edge of a continent
    kForeland = 1u << 6,        // sunk beside a mountain belt
    kSpreadingRidge = 1u << 7,  // new sea floor
    kDeepSea = 1u << 8,         // old, deep sea floor
    kHotSpot = 1u << 9,         // built by a mantle plume
    kWeathered = 1u << 10,      // rotted deep by warmth and rain
    kSaltBasin = 1u << 11,      // dry, and its rivers never reach the sea
    kRiverGravel = 1u << 12,    // washed down from a mountain belt
    kBog = 1u << 13,            // flat, cool and wet
};

struct ByProduct {
    std::string commodity;
    double grade = 0.0;  // mass fraction of the ore
};

// One line of the list; data/deposit_types.csv explains the fields.
struct DepositType {
    enum class Where : uint8_t { land, shelf, any };
    enum class Life : uint8_t { none, photosynthesis, sea_life, land_plants };

    std::string key;
    std::string name;
    std::string commodity;
    std::vector<ByProduct> by_products;
    uint16_t settings = 0;  // Setting bits; 0 = any
    uint8_t rocks = 0;      // bit 1 << Rock; 0 = any
    Where where = Where::land;
    Life life = Life::none;
    double min_age_myr = 0.0;
    double max_age_myr = 1.0e9;
    double min_sediment_km = 0.0;
    double per_million_km2 = 0.0;
    double median_mt = 0.0;
    double tonnes_spread = 0.0;
    double grade = 0.0;  // mass fraction
    double grade_spread = 0.0;
    double min_depth_m = 0.0;
    double max_depth_m = 0.0;
};

// The list in data/deposit_types.csv, which is built into the library.
const std::vector<DepositType>& default_deposit_types();
// Reads a list in the same form. Throws WorldGenError and names every problem.
std::vector<DepositType> deposit_types_from_csv(const std::string& text);
std::string deposit_types_to_csv(const std::vector<DepositType>& types);

// "volcanic_arc" and so on: the names used in the list and in atlas files.
const std::vector<std::string>& setting_names();
const std::vector<std::string>& rock_names();

}  // namespace worldgen
