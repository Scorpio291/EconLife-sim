#pragma once

// Roads and railways between the towns of a period.
//
// Another layer that only reads: which towns are joined follows from how many
// people live in them and how hard the ground between them is. How much is built
// comes from the period.

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "worldgen/habitation.h"

namespace worldgen {

enum class Road : uint8_t { none, lane, main_road, motorway };

// A stretch between two neighbouring cells of the atlas, `a` < `b`.
struct Leg {
    uint32_t a = 0, b = 0;
    Road road = Road::none;
    bool railway = false;
    // How busy, against other legs of the same planet and period.
    double travel = 0.0;
};

struct Network {
    std::vector<Leg> legs;  // sorted by a, then b
    // Along the cells. Real routes wind, and are somewhat longer.
    double main_road_km = 0.0;  // motorways included
    double motorway_km = 0.0;
    double railway_km = 0.0;
};

Network connect(const WorldAtlas& atlas, const Habitation& people);

// Where roads and railways run over the ground, found when asked for. What is found
// depends only on the atlas and the period, never on the order of asking. Not safe
// to share between threads.
class Ways {
   public:
    using Point = std::array<double, 3>;  // on the unit sphere
    using Line = std::vector<Point>;

    // Keeps a reference: the places must outlive this object.
    Ways(Places& places, Network network);

    const Network& network() const { return network_; }
    Places& places() const { return *places_; }
    // Positions in network().legs of those that touch a cell.
    const std::vector<uint32_t>& legs_at(uint32_t cell) const { return at_cell_[cell]; }

    // From the site of `a` to that of `b`. A rough line has a point every 2 km or so,
    // a fine one every half.
    const Line& road(uint32_t leg, bool fine);
    const Line& railway(uint32_t leg, bool fine);
    // Lanes that tie the villages, mines and market towns of a cell to its roads.
    const std::vector<Line>& lanes(uint32_t cell);

   private:
    double wander() const;
    enum class Build : uint8_t { road, railway };
    const Line& line(uint32_t leg, Build build, bool fine);
    Places* places_;
    Network network_;
    std::vector<std::vector<uint32_t>> at_cell_;
    std::unordered_map<uint64_t, Line> lines_;
    std::unordered_map<uint32_t, std::vector<Line>> lanes_;
};

}  // namespace worldgen
