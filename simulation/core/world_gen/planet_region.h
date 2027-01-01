#pragma once

// The part of a planet from worldgen/ that a game is played on.
//
// A planet is made without any game in mind: it has land, climate, rivers, rock,
// deposits, and room for people. This reads what EconLife needs from one, province
// by province, and changes nothing on it. One province is one cell at H3
// resolution 4, so the planet must be made at that resolution.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/world_state/geography.h"
#include "worldgen/habitation.h"
#include "worldgen/terrain.h"
#include "worldgen/world_atlas.h"

namespace econlife {

inline constexpr uint32_t kPlanetResolution = 4;

// What the planet says about one province. The units are the planet's own unless a
// name says otherwise; turning them into the game's climate zones, ports and markets
// is the world generator's work.
struct PlanetProvince {
    H3Index cell = 0;
    float latitude_deg = 0.0f;
    float longitude_deg = 0.0f;
    float area_km2 = 0.0f;
    float elevation_m = 0.0f;
    float roughness = 0.0f;  // 0 flat to 1 alpine
    float coast_km = 0.0f;   // 0 inland
    float sea_distance_km = 0.0f;

    float temperature_c = 0.0f;
    float precipitation_mm = 0.0f;

    float river_m3s = 0.0f;
    float river_access = 0.0f;    // 0 no river to speak of, 1 one of the largest
    bool closed_basin = false;    // its rivers never reach the sea
    bool river_mouth = false;     // its river runs into the sea here
    float snow_share = 0.0f;      // of what falls here, how much lies as snow for long
    float snow_fed_share = 0.0f;  // the same for everything upstream of here

    TectonicContext tectonic_context = TectonicContext::CratonInterior;
    RockType rock_type = RockType::Mixed;
    GeologyType geology_type = GeologyType::GraniteShield;
    float tectonic_stress = 0.0f;
    float plate_age = 1.0f;  // the game's index: 1 young, 4.5 ancient
    bool karst = false;

    float land_quality = 0.0f;  // 0 to 1: how good for farming
    float forest_share = 0.0f;
    float people = 0.0f;
    float city_people = 0.0f;  // of them, in a town that serves more than its own surroundings

    // Ids count from 0 in every province.
    std::vector<ResourceDeposit> deposits;
};

class PlanetRegion {
   public:
    // `province_count` cells of connected dry land. They lie around `start` (latitude,
    // longitude), or the land nearest to it. Without a start they lie where the ground
    // holds the most different resources, among regions with at least a tenth as many
    // country people as the fullest; of equals, the one with the most people.
    // `era_key` picks the period that people live in; a key the planet generator does not
    // know is a later one, and gets its latest period.
    // Keeps no reference to the planet. Throws std::invalid_argument if the planet has
    // another resolution or no land that large.
    PlanetRegion(const worldgen::WorldAtlas& planet, uint32_t province_count,
                 const std::optional<std::pair<double, double>>& start, const std::string& era_key);

    // Sorted by cell, as the game keeps its provinces.
    const std::vector<PlanetProvince>& provinces() const { return provinces_; }

   private:
    std::vector<PlanetProvince> provinces_;
};

}  // namespace econlife
