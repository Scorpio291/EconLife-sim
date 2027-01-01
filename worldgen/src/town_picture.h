#pragma once

// How fields, streets and houses look from above. Part of the picture: a game gets
// the places themselves from worldgen/habitation.h.

#include <array>
#include <cstdint>
#include <vector>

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
    // which squares lie within a radius of a point, as first and last column and row.
    struct Range {
        int left = 0, right = -1, top = 0, bottom = -1;
    };
    template <typename Where>
    void sort_over(int columns, int rows, const Where& where) {
        columns_ = columns;
        squares_.assign(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows), {});
        for (uint32_t k = 0; k < spots_.size(); ++k) {
            const Range r = where(spots_[k].at, spots_[k].reach_km);
            for (int y = r.top; y <= r.bottom; ++y) {
                for (int x = r.left; x <= r.right; ++x)
                    squares_[square(x, y)].push_back(k);
            }
        }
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
    std::size_t square(int x, int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(columns_) +
               static_cast<std::size_t>(x);
    }
    const Terrain* terrain_;
    const Habitation* people_;
    uint64_t seed_;
    double radius_km_;
    std::vector<Spot> spots_;
    int columns_ = 0;
    std::vector<std::vector<uint32_t>> squares_;
};

}  // namespace worldgen
