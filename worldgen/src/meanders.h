#pragma once

// Meanders: the windings that a river gives itself on soft, flat ground.
//
// Water presses on the outer bank of a bend and carries that push on downstream, so bends
// grow, lean over and travel. Where two of them meet, the river cuts through and leaves an
// oxbow lake. The model is that of Howard and Knutson (1984). It knows no lengths but the
// river's own width, so one long stretch, grown once, serves rivers of every size.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "worldgen/world_atlas.h"

namespace worldgen {

inline constexpr double kMeanderLength = 600.0;  // widths, after which the pattern repeats
// Nearly all of the river lies this close to the middle of its floor, in widths.
inline constexpr double kMeanderReach = 13.0;

// Uses only operations that give the same result on every machine: in 3000 steps of growth
// the smallest difference would become another river.
MeanderLayer grow_meanders(uint64_t seed);

// Looks up places along such a river. All in widths: `s` down the valley and `d` to the left
// of its middle. `wound` tells how far the bends have grown, from 0, where the river runs
// straight, to 1.
class Meanders {
   public:
    explicit Meanders(const MeanderLayer& layer);
    bool empty() const { return river_.empty(); }

    struct Offset {
        double s = 0.0, d = 0.0;
    };
    // From the nearest point of the river to the place asked for.
    Offset from_river(double s, double d, double wound) const;
    // Where the river lies when it has come as far as `s`.
    Offset at(double s, double wound) const;
    // The tip of the nearest bend to the left (side 1) or right (-1).
    Offset bend(double s, double wound, double side) const;
    // The least radius of a bend, in widths of the river.
    double sharpest(double wound) const;
    // How far inside an oxbow lake, or 0. Leaves out those narrower than `least`.
    double in_oxbow(double s, double d, double wound, double least) const;

   private:
    // Places are kept as the middle of the bends around and the way out from there.
    struct Point {
        double middle, out_s, d;
        int cut_off = 0;  // bends grown this many parts of kGrown or less have lost it
    };
    // The points repeat without end; `i` may be below 0.
    Offset placed(std::ptrdiff_t i, double wound) const;
    bool lost(std::ptrdiff_t i, double wound) const;
    void shape_bends();
    std::ptrdiff_t index(double s) const;

    static constexpr int kGrown = 20;
    std::vector<Point> river_;
    std::vector<Offset> shape_;          // from the middle, for bends grown 0 to kGrown parts
    std::vector<std::ptrdiff_t> first_;  // points of the river by widths down the valley
    double far_s_ = 0.0;                 // the most of out_s
    struct Bow {
        uint32_t first, last;
        double middle, low_s, high_s, age;
    };
    std::vector<Point> bow_points_;
    std::vector<Bow> bows_;
};

}  // namespace worldgen
