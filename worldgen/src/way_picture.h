#pragma once

// How roads and railways look from above, true to life or as on a road map.

#include <array>
#include <cstdint>
#include <vector>

#include "squares.h"
#include "town_picture.h"
#include "worldgen/network.h"

namespace worldgen {

class WayPicture {
   public:
    // `cells` are those in the picture; `as_map` draws wide lines in strong colours.
    WayPicture(Ways& ways, const std::vector<uint32_t>& cells, double pixel_km, bool as_map);

    // `where` tells which squares lie within a radius of a point.
    template <typename Where>
    void sort_over(int columns, int rows, const Where& where) {
        squares_.clear(columns, rows);
        for (uint32_t k = 0; k < stretches_.size(); ++k)
            squares_.put(where(stretches_[k].middle, stretches_[k].reach_km), k);
    }

    struct Ink {
        Color color{};
        double share = 0.0;  // of the pixel
    };
    Ink at(const Vec3& point, const GroundPoint& ground, double pixel_km, int column,
           int row) const;

   private:
    enum Kind : std::size_t { village_lane, lane, main_road, railway, motorway, kinds };
    struct Stretch {
        Vec3 a, line, middle;
        double reach_km = 0.0;
        Kind kind = lane;
    };
    void add(const std::vector<Vec3>& points, Kind kind);
    const Period* period_;
    double radius_km_;
    bool as_map_;
    std::array<double, kinds> half_km_{};   // drawn
    std::array<double, kinds> strength_{};  // 0: too small for this picture
    std::vector<Stretch> stretches_;
    Squares squares_;
};

}  // namespace worldgen
