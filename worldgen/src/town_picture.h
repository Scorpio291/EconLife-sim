#pragma once

// How fields, streets and houses look from above. Part of the picture: a game gets
// the places themselves from worldgen/habitation.h.

#include <array>
#include <cstdint>
#include <vector>

#include "squares.h"
#include "vec3.h"
#include "worldgen/habitation.h"

namespace worldgen {

using Color = std::array<double, 3>;

struct Cover {
    Color color{};
    double share = 0.0;  // of the pixel that people have made over
    double woods = 1.0;  // part of the trees left standing
};

class TownPicture {
   public:
    // `cells` are those in the picture. Places too small for its pixels are left out.
    TownPicture(Places& places, const std::vector<uint32_t>& cells, double pixel_km);

    // Sorts the places over a picture of `columns` x `rows` squares; `where` tells
    // which squares lie within a radius of a point.
    template <typename Where>
    void sort_over(int columns, int rows, const Where& where) {
        squares_.clear(columns, rows);
        for (uint32_t k = 0; k < spots_.size(); ++k)
            squares_.put(where(spots_[k].at, spots_[k].reach_km), k);
    }

    Cover at(const Vec3& point, const GroundPoint& ground, double pixel_km, int column,
             int row) const;

   private:
    struct Spot {
        Vec3 at, east, north;  // the frame its streets follow
        double radius_km = 0.0;
        double reach_km = 0.0;  // how far it matters to the picture
        bool village = false;
        uint64_t id = 0;
    };
    const Terrain* terrain_;
    const Habitation* people_;
    uint64_t seed_;
    double radius_km_;
    std::vector<Spot> spots_;
    Squares squares_;
};

}  // namespace worldgen
