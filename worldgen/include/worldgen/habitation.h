#pragma once

// People: where they farm, and the villages, towns and cities that grow there.
//
// A layer on top of a finished planet. It reads the atlas and changes nothing in
// it, so one planet can be peopled in any period. There is no money here: towns
// live on the food that farmers can spare and carriers can bring.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "worldgen/magic.h"
#include "worldgen/terrain.h"
#include "worldgen/world_atlas.h"

namespace worldgen {

// One line of data/periods.csv, which explains the fields.
struct Period {
    std::string key;
    std::string name;
    int year = 0;
    double cropped_share = 0.0;
    double net_yield = 0.0;
    double km2_per_worker = 0.0;
    double land_haul_km = 0.0;
    double river_haul_km = 0.0;
    double sea_haul_km = 0.0;
    double walk_km = 0.0;
    double commute_km = 0.0;
    double town_density = 0.0;
    double street_order = 0.0;
    double mine_depth_m = 0.0;
    double ore_per_miner = 0.0;
    double main_road_km = 0.0;  // these three for every million people
    double motorway_km = 0.0;
    double railway_km = 0.0;
    double bridge_m = 0.0;
    std::vector<std::string> sought;  // commodities
};

const std::vector<Period>& default_periods();
// Throws WorldGenError and names every problem.
std::vector<Period> periods_from_csv(const std::string& text);
const Period& period_named(const std::vector<Period>& periods, const std::string& key);

// A farm worker or miner with the children, old and others in the household who
// don't work full time.
inline constexpr double kPeoplePerWorker = 2.3;

// People in every cell of the atlas; the columns run in step with its cells.
struct Habitation {
    Period period;
    std::shared_ptr<const Magic> magic;  // none in a world without it
    std::vector<float> land_quality;     // 0 to 1: how good for farming, in any period
    std::vector<float> farmland_share;   // of the cell's area
    std::vector<float> forest_share;     // of the cell's area, where no one has cleared it
    std::vector<float> farmers;          // farm workers and their families
    std::vector<float> local_people;     // in market towns, villages and mines, not farming
    std::vector<float> city_people;      // in the cell's largest town, if it serves others
    double population = 0.0;
    double fed = 0.0;            // people that the whole harvest could feed
    double good_land_km2 = 0.0;  // fit for farming, in any period
};

Habitation settle(const WorldAtlas& atlas, const Period& period,
                  std::shared_ptr<const Magic> magic = nullptr);

struct Place {
    enum class Kind : uint8_t { village, market_town, mine, city };
    uint64_t id = 0;  // the same place has the same id in every period
    Kind kind = Kind::village;
    std::string name;
    double latitude_deg = 0.0;
    double longitude_deg = 0.0;
    double population = 0.0;
    double radius_km = 0.0;  // of the built-up ground
    uint32_t cell = 0;
    uint32_t deposit = kNowhere;  // for a mine: position in WorldAtlas::deposits
};

// Single places, found for one cell at a time when they are asked for. What a cell
// holds depends on that cell alone, so the order of asking changes nothing. Not
// safe to share between threads, since it remembers the cells it has done.
class Places {
   public:
    // Keeps references: the terrain must outlive this object.
    Places(const Terrain& terrain, Habitation habitation);

    const Habitation& habitation() const { return people_; }
    const Terrain& terrain() const { return *terrain_; }

    // The largest town of a cell, or the best spot for one where nobody lives.
    const Place& city(uint32_t cell);
    // All places in a cell, the city first and the villages last.
    const std::vector<Place>& in_cell(uint32_t cell);
    // The largest cities of the planet, largest first.
    std::vector<Place> cities(std::size_t most);

    // Cities with a built radius over `radius_km` in some cells, and those elsewhere
    // that are so wide that they can reach into them.
    std::vector<Place> cities_wider_than(double radius_km, const std::vector<uint32_t>& cells);

   private:
    Place find_city(uint32_t cell) const;
    const Terrain* terrain_;
    Habitation people_;
    std::unordered_map<uint32_t, std::vector<Place>> done_;
    std::unordered_map<uint32_t, Place> cities_;
    std::vector<std::vector<uint32_t>> mines_;  // per cell: deposits people can use
};

std::string place_name(uint64_t seed, uint64_t id, double x, double y, double z);

}  // namespace worldgen
