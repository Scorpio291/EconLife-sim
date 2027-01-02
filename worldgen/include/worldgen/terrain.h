#pragma once

// Ground at any point and any level of detail, from an atlas.
//
// The atlas holds one height for each cell, tens of kilometres wide. Terrain
// draws a smooth surface through those and adds what is smaller than a cell:
// river valleys along the atlas's own rivers, fractal hills, and small
// valleys that branch and run together into those rivers. The detail depends only on
// the seed, the place and the atlas, so any region can be looked at alone, in
// any order, and always comes out the same.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "worldgen/world_atlas.h"

namespace worldgen {

class Meanders;
class Streams;
struct Hole;
struct Course;
struct Vec3;

enum class Water : uint8_t { none, sea, lake, river };

struct GroundPoint {
    double elevation_m = 0.0;    // of the ground or the bed, relative to sea level
    double water_level_m = 0.0;  // where there is water
    Water water = Water::none;
    uint32_t cell = 0;             // position in the atlas columns
    double temperature_c = 0.0;    // yearly mean
    double warmest_month_c = 0.0;  // mean of that month
    double precipitation_mm = 0.0;
    double slope = 0.0;     // metres a metre, over some tens of metres
    double near_sea = 0.0;  // 1 at the coast, 0 from about a cell inland
    // 1 on the crest of a bank that waves threw up before the land rose out of the sea.
    double old_beach = 0.0;
    // The nearest river: how far its middle is, how wide it is and how much it
    // carries. discharge 0 means that none is near.
    double river_distance_km = 0.0;
    double river_width_km = 0.0;
    double river_discharge_m3s = 0.0;
    double river_low_flow = 1.0;  // in its lowest month, as a share of that; 0 is a dry bed
    // The same for the nearest small stream, too small for the atlas's rivers.
    double stream_distance_km = 0.0;
    double stream_width_km = 0.0;
    double stream_discharge_m3s = 0.0;
};

class Terrain {
   public:
    // Keeps a reference: the atlas must outlive the terrain and stay unchanged.
    explicit Terrain(const WorldAtlas& atlas);
    // To be told when the ends of rivers in the atlas have changed since.
    void rivers_changed();

    // The ground at a point. Shapes smaller than about twice `spacing_km`, the
    // distance between the points asked for, are left out: sampled so far apart
    // they would only be noise. `near_cell` is any cell to start looking from;
    // a close one is faster.
    GroundPoint at(double latitude_deg, double longitude_deg, double spacing_km,
                   uint32_t near_cell = 0) const;
    // The same for a unit vector: x to 0 N 0 E, z to the north pole.
    GroundPoint at_direction(double x, double y, double z, double spacing_km,
                             uint32_t near_cell = 0) const;

    // The same without the small valleys, which take most of the time.
    // `filled` is false for hollows below the sea as they were before rivers that run through
    // them had filled them.
    GroundPoint without_streams(const Vec3& point, double spacing_km, uint32_t near_cell,
                                bool filled = true) const;

    // Rivers run in smooth curves over a map that is bent a little, which gives them their
    // windings. These give a river's place on that map, from 0, where it comes into a cell
    // from the cell `from` (kNowhere: where it springs), to 1, and lead from a point of the
    // planet to its place there and back. The way back takes some hundred times longer. On
    // flat land the river itself winds to both sides of this way.
    Vec3 river_course(uint32_t cell, uint32_t from, double along) const;
    // The same for a lesser river from the cell `from`, on its way through the next cell.
    Vec3 side_course(uint32_t from, double along) const;
    Vec3 on_course_map(const Vec3& point, double spacing_km) const;
    Vec3 off_course_map(const Vec3& place, double spacing_km) const;

    // The cell whose centre is nearest to a unit vector.
    uint32_t nearest_cell(double x, double y, double z, uint32_t near_cell = 0) const;

    // A value kept per cell, such as a share or a density, without steps between
    // cells. `cell` is the one that holds the point.
    double blend(double x, double y, double z, uint32_t cell,
                 const std::vector<float>& per_cell) const;
    // A cell and its neighbours; kNowhere fills the gap at the twelve pentagons.
    const std::array<uint32_t, 7>& around(uint32_t cell) const { return around_[cell]; }

    const WorldAtlas& atlas() const { return *atlas_; }
    // Where a crater lies: the height of the land around its rim, next to which its own heights
    // are given, and how high water stands in it, or minus infinity. Worked out when first asked.
    struct CraterPlace {
        double land_m, water_m;
    };
    CraterPlace crater_place(uint32_t crater) const;
    double cell_spacing_km() const { return spacing_km_; }

   private:
    struct Shaped;  // a point of ground, and the streams beside it
    Shaped shape(const Vec3& point, double spacing_km, uint32_t near_cell,
                 std::size_t stream_levels, bool for_points, uint32_t before_crater = 0xffffffffU,
                 bool filled = true) const;

    // A point's place on the map of rivers, and how the map is stretched there.
    struct Bent;
    Bent bent(const Vec3& point, double spacing_km, uint32_t near_cell) const;
    Hole hole(std::size_t crater) const;
    // The mean height of the land at a point, without its hills, valleys and craters.
    double smooth_land(const Vec3& point, uint32_t cell) const;
    // What craters make of a point.
    struct Pit;
    // Of those as wide as `from_km` and less than `to_km`, and wider than `before_crater`.
    Pit pit_at(const Vec3& point, double spacing_km, uint32_t cell, double from_km, double to_km,
               bool faded, uint32_t before_crater) const;
    bool carries(uint32_t cell) const;  // whether a river runs from it
    // Whether the river ends in the next cell: in the sea, or at the bottom of a basin.
    bool last(uint32_t cell) const;
    double level_of(uint32_t cell) const;
    double leaves_at_m(uint32_t cell) const;   // the level where its river comes to the next cell
    double floor_widths(uint32_t cell) const;  // of the river's valley, in widths of the river
    double winds(uint32_t cell) const;         // how far the river's bends can grow, 0 to 1
    Course main_course(uint32_t cell, double come) const;
    bool drowned(uint32_t cell) const;  // in the sea, with a river's old valley in it
    Course drowned_course(uint32_t cell) const;
    struct Courses;
    const Courses& courses(uint32_t cell) const;  // good until the thread asks again
    // The deltas around a point of that map: the land they have built, and their channels.
    struct Built;
    Built built(const Vec3& point, const Bent& map, uint32_t cell) const;

    const WorldAtlas* atlas_;
    std::shared_ptr<const Streams> streams_;
    std::shared_ptr<const Meanders> meanders_;
    uint64_t id_ = 0;                // tells planets apart in what each thread keeps
    std::vector<uint32_t> largest_;  // the cell that sends each its largest river
    std::vector<double> come_;       // where a cell's river leaves it along the pattern of meanders
    double spacing_km_ = 0.0;
    double lapse_c_per_m_ = 0.0;
    // Per cell: its centre, itself and its neighbours, the slope through them,
    // how far its influence reaches and how rough the land around it is.
    std::vector<std::array<float, 3>> center_;
    std::vector<std::array<uint32_t, 7>> around_;
    std::vector<std::array<float, 3>> slope_;
    std::vector<std::array<float, 3>> ice_slope_;  // of the ice's surface, in its direction only
    std::vector<float> reach_;
    std::vector<float> roughness_m_;
    std::vector<float> runoff_m3s_km2_;
    std::vector<float> lowest_m_;  // where the cell's water ends
    // Lists of the deltas that reach each cell and of the channels near each point of a delta.
    std::vector<uint32_t> first_delta_, delta_, first_channel_, channel_;
    struct Flat {  // the plane on which a delta lies
        std::array<double, 3> origin{}, ahead{}, left{};
    };
    std::vector<Flat> flats_;
    std::vector<uint8_t> can_flood_;
    // Heights of the cells without their craters, the craters that reach each cell, and for
    // each crater its middle and its place, once known.
    std::vector<float> ground_m_;
    std::vector<uint32_t> first_crater_, crater_;
    std::vector<std::array<double, 3>> crater_at_;
    struct KnownPlace;
    std::shared_ptr<std::vector<KnownPlace>> crater_places_;
    // How steep a stream of 1 km2 must run, in m per km, to cut as fast as the cell's river.
    std::vector<float> keeps_up_;
    std::vector<float> layered_;    // how far flat layers of rock show as steps, 0 to 1
    std::vector<double> layers_m_;  // how thick they are, soft and hard by turns, upwards
};

// What a river of this mean flow looks like in soft ground.
double river_width_km(double discharge_m3s);
double river_depth_m(double discharge_m3s);
// How far off a river is, next to how far its wet banks reach: 0 at the edge of its water. Of
// several rivers the one with the least counts as the nearest.
double river_nearness(double distance_km, double width_km);
double river_reach_km(double width_km);  // where that is 2, and nothing of it shows any more

}  // namespace worldgen
