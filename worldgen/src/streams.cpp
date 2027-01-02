#include "streams.h"

#include <h3api.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#include "random.h"
#include "worldgen/world_spec.h"

namespace worldgen {

namespace {

constexpr double kNarrowestKm = 0.12;  // below this, slopes are smooth soil
// Ravines closer than this carry water only after rain.
constexpr double kBrooksKm = 0.8;
// Of the distance between points. As far as a cell's own border, or valleys would repeat at
// the spacing of the grid.
constexpr double kOffCentre = 0.5;
constexpr double kNearly = 0.05;
constexpr int kTries = 8;
constexpr int kLooksByDelta = 16;
constexpr double kFarther = 1.5;  // as distances on the bent map are only nearly true
constexpr double kJoins = 0.35;   // a point this near to a coarser stream lies on it
constexpr double kValleyReach = 0.5;
// Small streams wind by this share of the distance between them.
constexpr double kStreamBends = 0.14;
// How deep a stream that drains only its own surroundings cuts, next to the relief there.
constexpr double kHeadwater = 0.4;
// How much lower the ground lies on the weakest rock than on the hardest, next to the same.
constexpr double kUneven = 1.2;
// How far up the land that a stream drains is counted.
constexpr int kStepsUp = 3;

// A stream takes this much land to gather. What is smaller only gullies the slopes
// (Montgomery and Dietrich 1988 find 0.01 to 1 km2, the most in dry country).
constexpr double kSmallestStreamKm2 = 1.0;

// How steep the sides of one size of valley may become. Valleys of several sizes add up to
// cliffs, as in real mountains.
constexpr double kSteepest = 0.7;

// Ice has worn this much off the land that it covered, over all ice ages (Bell and Laine 1985:
// 120 m under the North American one), and unlike a river it digs below its way out: deeper
// where the rock is weaker, in patches of every size.
constexpr double kIceDigsM = 120.0;
// Ground that is frozen for good sinks by about so much where the ice in it melts.
constexpr double kThawSinksM = 3.0;
constexpr double kPondReach = 0.6;     // of the distance between points
constexpr double kPondKeepsOff = 0.8;  // of the way to the nearest stream that runs past
constexpr double kPondSides = 2.5;     // how far its banks go, in reaches
constexpr double kLeavesBy = 0.9;      // the shore lies within this share of the way to the next
constexpr int kFollows = 12;           // steps down the way out, to see that it leads away

constexpr std::size_t kKeptPoints = 8192, kKeptHomes = 2048;

Vec3 centre_of(H3Index cell) {
    LatLng at;
    if (cellToLatLng(cell, &at) != E_SUCCESS)
        throw WorldGenError("H3 failed: cellToLatLng");
    return {std::cos(at.lat) * std::cos(at.lng), std::cos(at.lat) * std::sin(at.lng),
            std::sin(at.lat)};
}

struct Place {
    H3Index cell = 0;
    Vec3 centre;
    std::array<H3Index, 6> around{};
    std::array<Vec3, 6> around_centre{};
};
struct Point {
    H3Index cell = 0;
    Vec3 at;
    double height_m = 0.0;
    double relief_m = 0.0, above_m = 0.0;
    double late_m = 0.0, late_rise_m = 0.0, wall_m_km = 0.0, wall_km = 0.0;
    bool joined = false;  // lies on a coarser stream or a river
    bool by_delta = false;
    double dug_m = 0.0;   // by ice, below that height, or sunk in where frozen ground thawed
    double most_m = 0.0;  // that either can do
    double mud_m = 0.0, evaporates = 0.0;
    Vec3 ice_way;
    Vec3 from_stream;  // from the nearest of those to here
    double stream_km = 1.0e9;
};
struct Link {
    H3Index cell = 0;
    H3Index down = 0;  // 0 where water gathers
    Vec3 at;
    bool joined = false;
    // Where it comes to a coarser stream on the way there and ends.
    bool meets = false;
    Point end;
};
struct Bed {
    H3Index cell = 0;
    double height_m = 0.0;
    double late_m = 0.0;  // the depth of its gorge below that
    double cells = 1.0;   // how many cells' land it drains, counted some steps up
};
struct Hollow {
    H3Index cell = 0;
    bool holds = false;
    Pond pond;
    H3Index out = 0;     // the next point on the way out; 0 if the lake has none
    double cells = 0.0;  // that drain to it
};
struct Home {
    H3Index cell = 0;
    std::vector<Stretch> stretches;
    std::vector<Pond> ponds;
};

// Keeps what was asked for lately, by cell. What does not fit takes the place of the
// oldest of four, so it changes the speed and never the result.
template <typename T, std::size_t kSize>
class Lately {
   public:
    const T* find(H3Index cell) const {
        const std::size_t set = mix(cell) % (kSize / 4) * 4;
        for (std::size_t k = set; k < set + 4; ++k)
            if (held_[k].cell == cell)
                return &held_[k];
        return nullptr;
    }
    const T& keep(T&& what) {
        const std::size_t set = mix(what.cell) % (kSize / 4);
        T& slot = held_[set * 4 + oldest_[set]];
        oldest_[set] = static_cast<uint8_t>((oldest_[set] + 1) % 4);
        slot = std::move(what);
        return slot;
    }

   private:
    std::vector<T> held_ = std::vector<T>(kSize);
    std::vector<uint8_t> oldest_ = std::vector<uint8_t>(kSize / 4, 0);
};

struct KeptLevel {
    Lately<Place, kKeptPoints> places;
    Lately<Point, kKeptPoints> points;
    Lately<Link, kKeptPoints> links;
    Lately<Bed, kKeptPoints> beds;
    Lately<Hollow, kKeptHomes> hollows;
    Lately<Home, kKeptHomes> homes;
    H3Index last = 0;
};

// Works out one level, keeping what the next pixel will ask for again.
class Finder {
   public:
    Finder(const Streams& streams, KeptLevel& kept, const StreamLevel& level, std::size_t index,
           uint64_t seed, double radius_km, uint32_t near, const Streams::Ground& ground)
        : streams_(streams),
          kept_(kept),
          level_(level),
          index_(index),
          seed_(seed),
          radius_km_(radius_km),
          near_(near),
          ground_(ground) {}

    const Home& home(const Vec3& at) {
        const H3Index cell = cell_at(at);
        if (const Home* const known = kept_.homes.find(cell))
            return *known;
        Home out;
        out.cell = cell;
        const Vec3 centre = place(cell).centre;
        // Looking two rings out finds all stretches whose valleys reach into the cell but for
        // a rare few that only touch its corner; the tests hold the steps they leave.
        std::array<H3Index, 19> ring{};
        if (gridDisk(cell, 2, ring.data()) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::sort(ring.begin(), ring.end());
        const double within = (0.75 * level_.apart_km + level_.reach_km) / radius_km_;
        for (const H3Index c : ring) {
            if (c == 0)
                continue;
            Link from = link(c);
            double leaves_km = 0.0;
            const double own = std::sqrt(0.75) * level_.apart_km * level_.apart_km;
            if (from.down == 0) {
                const Hollow lake = hollow(c);
                if (!lake.holds)
                    continue;
                if (radius_km_ * length(centre - from.at) <
                    0.75 * level_.apart_km + kPondSides * lake.pond.shore_km) {
                    out.ponds.push_back(lake.pond);
                    out.ponds.back().at = streams_.bent(from.at, index_, 0.0);
                }
                from.down = lake.out;
                leaves_km = lake.pond.shore_km;
                if (from.down == 0)
                    continue;
            }
            const Vec3 ends = from.meets ? from.end.at : link(from.down).at;
            const Vec3 line = ends - from.at;
            const double part = std::clamp(
                dot(centre - from.at, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            const Vec3 gap = centre - (from.at + line * part);
            if (dot(gap, gap) < within * within) {
                const Bed high = bed(c);
                const Bed low = from.meets ? cut(from.end, high.cells) : bed(from.down);
                // Streams lie in their own bends, and have to end where those of others are.
                Stretch s{streams_.bent(from.at, index_, 0.0),
                          streams_.bent(ends, index_, 0.0),
                          high.height_m,
                          std::min(low.height_m, high.height_m),
                          high.late_m,
                          low.late_m,
                          0.0,
                          0.0};
                if (!from.joined && level_.apart_km > kBrooksKm) {
                    s.from_km2 = (high.cells - 0.7) * own;  // it starts inside its own land
                    s.to_km2 = high.cells * own;
                }
                if (leaves_km > 0.0) {
                    // Out of a lake, the way falls from its shore on.
                    const double whole_km = radius_km_ * length(line);
                    Stretch over = s;
                    over.to = streams_.bent(
                        from.at + line * std::min(kLeavesBy, leaves_km / whole_km), index_, 0.0);
                    over.from_m = over.to_m = s.from_m = high.height_m;
                    over.to_km2 = s.from_km2 = s.to_km2;
                    s.from = over.to;
                    out.stretches.push_back(over);
                }
                out.stretches.push_back(s);
            }
        }
        return kept_.homes.keep(std::move(out));
    }

   private:
    H3Index cell_at(const Vec3& at) {
        H3Index cell = kept_.last;
        const double far = 30.0 * level_.apart_km / radius_km_;
        if (cell != 0) {
            const Vec3 gap = at - place(cell).centre;
            if (dot(gap, gap) > far * far)
                cell = 0;
        }
        if (cell == 0) {
            const LatLng where{std::asin(std::clamp(at.z, -1.0, 1.0)), std::atan2(at.y, at.x)};
            if (latLngToCell(&where, level_.resolution, &cell) != E_SUCCESS)
                throw WorldGenError("H3 failed: latLngToCell");
        }
        // Walk to the nearest centre.
        for (bool moved = true; moved;) {
            moved = false;
            const Place& here = place(cell);
            double best = dot(at, here.centre);
            H3Index next = cell;
            for (std::size_t k = 0; k < 6; ++k) {
                if (here.around[k] != 0 && dot(at, here.around_centre[k]) > best) {
                    best = dot(at, here.around_centre[k]);
                    next = here.around[k];
                    moved = true;
                }
            }
            cell = next;
        }
        kept_.last = cell;
        return cell;
    }

    const Place& place(H3Index cell) {
        if (const Place* const known = kept_.places.find(cell))
            return *known;
        Place out;
        out.cell = cell;
        out.centre = centre_of(cell);
        H3Index disk[7] = {};
        if (gridDisk(cell, 1, disk) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::sort(disk, disk + 7);
        out.around.fill(0);
        std::size_t next = 0;
        for (const H3Index c : disk) {
            if (c == 0 || c == cell)
                continue;
            out.around[next] = c;
            out.around_centre[next++] = centre_of(c);
        }
        return kept_.places.keep(std::move(out));
    }

    Point point(H3Index cell) {
        if (const Point* const known = kept_.points.find(cell))
            return *known;
        Point out;
        out.cell = cell;
        const Vec3 centre = place(cell).centre;
        const Vec3 shift = random_direction(seed_, Stage::streams, cell);
        out.at = normalized(centre + (shift - centre * dot(shift, centre)) *
                                         (kOffCentre * level_.apart_km / radius_km_));
        StreamGround g = ground_(out.at, index_, near_);
        if (g.by_stream && g.stream_km < kJoins * level_.apart_km)
            join(out, g);
        describe(out, g);
        // Rock is uneven: where it is weak the ground lies lower, and streams gather there
        // instead of running side by side.
        if (out.above_m > 0.0 && !out.joined) {
            const double weak = 0.5 + 0.5 * shift.z;
            const double lower = out.above_m * -std::expm1(-kUneven * weak * level_.relief *
                                                           out.relief_m / out.above_m);
            out.height_m -= lower;
            out.above_m -= lower;
            const double u = random_unit(seed_, Stage::lakes, cell);
            if (u < g.iced)
                out.most_m = kIceDigsM;
            else if (u < g.iced + (1.0 - g.iced) * g.thawed)
                out.most_m = kThawSinksM;
            out.dug_m = out.most_m * weak * (out.most_m == kIceDigsM ? level_.relief : 1.0);
        }
        return kept_.points.keep(std::move(out));
    }

    // Moves a point to the stream beside it.
    void join(Point& out, StreamGround& g) {
        // From afar the way there is a guess where the stream bends; from closer by a better one,
        // and from very near it needs no other look.
        const Vec3 from = out.at;
        const StreamGround before = g;
        for (int k = 0; k < kTries; ++k) {
            out.at = normalized(g.stream);
            // Led ever farther away, it would end beyond where anybody looks for it.
            if (radius_km_ * length(out.at - from) > kFarther * kJoins * level_.apart_km)
                break;
            if (g.stream_km <= kNearly * level_.apart_km) {
                g.stream_km = 0.0;
                out.joined = true;
                return;
            }
            g = ground_(out.at, index_, g.cell);
            if (!g.by_stream)
                break;
        }
        out.at = from;
        g = before;
    }
    void describe(Point& out, const StreamGround& g) {
        near_ = g.cell;
        out.height_m = g.height_m - std::min(0.0, g.above_m);
        out.relief_m = g.relief_m;
        // Of ground under water only the water counts.
        out.above_m = std::max(0.0, g.above_m);
        out.late_m = g.late_m;
        out.late_rise_m = g.late_rise_m;
        out.wall_m_km = g.wall_m_km;
        out.wall_km = g.wall_km;
        out.by_delta = g.by_delta;
        out.mud_m = g.mud_m;
        out.evaporates = g.evaporates;
        out.ice_way = g.ice_way;
        if (g.by_stream) {
            out.from_stream = out.at - g.stream;
            out.stream_km = g.stream_km;
        }
    }

    // Where the way from one point to the next crosses a coarser stream, it ends there.
    void meet(Link& out, const Point& here, const Point& there) {
        if (here.joined)
            return;
        // A stream that the way crosses is no farther from either end than the other end is. Only
        // the channels of a delta don't show from there.
        const bool by_delta = here.by_delta || there.by_delta;
        const double far_km = kFarther * radius_km_ * length(there.at - here.at);
        if (!by_delta && (here.stream_km > far_km || there.stream_km > far_km))
            return;
        struct Look {
            Vec3 at, off;  // `off` leads here from the nearest point of a stream
            double stream_km;
        };
        const auto crosses = [&](const Look& a, const Look& b, const Look& seen) {
            const Vec3 way = b.at - a.at;
            if (seen.stream_km > radius_km_ * length(way))
                return false;
            // If the way changes sides at the stream, these are the shares of it on each.
            const double before = dot(a.at - seen.at + seen.off, seen.off);
            const double after = dot(b.at - seen.at + seen.off, seen.off);
            if (before * after >= 0.0)
                return false;
            const Vec3 near = normalized(a.at + way * (before / (before - after)));
            StreamGround g = ground_(near, index_, near_);
            if (!g.by_stream || g.stream_km > kJoins * level_.apart_km)
                return false;
            out.end.at = near;
            join(out.end, g);
            out.meets = out.end.joined;
            if (out.meets)
                describe(out.end, g);
            return out.meets;
        };
        // On the way another one can be nearer. Not for the small ones, which show no water.
        int looks = 1;
        if (level_.apart_km > kBrooksKm)
            looks = by_delta ? kLooksByDelta : 2;
        const Look last{there.at, there.from_stream, there.stream_km};
        Look a{here.at, here.from_stream, here.stream_km};
        for (int k = 1; k <= looks; ++k) {
            Look b = last;
            if (k < looks) {
                const double part = static_cast<double>(k) / looks;
                b.at = normalized(here.at + (there.at - here.at) * part);
                const StreamGround g = ground_(b.at, index_, near_);
                b.off = b.at - g.stream;
                b.stream_km = g.by_stream ? g.stream_km : 1.0e9;
            }
            if (crosses(a, b, a) || (k < looks && crosses(a, b, b)))
                return;
            a = b;
        }
    }

    Link link(H3Index cell) {
        if (const Link* const known = kept_.links.find(cell))
            return *known;
        const Point here = point(cell);
        Link out;
        out.cell = cell;
        out.at = here.at;
        out.joined = here.joined;
        double lowest = here.height_m - here.dug_m;
        const std::array<H3Index, 6> around = place(cell).around;
        for (const H3Index c : around) {
            if (c == 0)
                continue;
            const Point there = point(c);
            // Water that has come to a river stays in it.
            const double height_m = there.height_m - there.dug_m;
            if (height_m < lowest && (there.joined || !here.joined)) {
                lowest = height_m;
                out.down = c;
            }
        }
        if (here.above_m <= 0.0)
            out.down = 0;  // the sea, or the bottom of a basin
        if (out.down != 0)
            meet(out, here, point(out.down));
        return kept_.links.keep(std::move(out));
    }

    // The lake in a place where water gathers.
    Hollow hollow(H3Index cell) {
        if (const Hollow* const known = kept_.hollows.find(cell))
            return *known;
        Hollow out;
        out.cell = cell;
        fill(out, point(cell));
        return kept_.hollows.keep(std::move(out));
    }
    void fill(Hollow& out, const Point& here) {
        // Rivers have long since filled hollows or cut them open, but for those of the ice age.
        if (here.dug_m <= 0.0 || here.by_delta || here.above_m <= 0.0)
            return;
        // Water leaves over the lowest place from which it does not come back.
        double brim = 0.0;
        for (const H3Index c : place(here.cell).around) {
            if (c == 0)
                continue;
            const Point there = point(c);
            if ((out.out != 0 && there.height_m >= brim) || !leads_away(c, here.cell))
                continue;
            // Where a stream runs between, this is a side of its valley.
            Link way;
            meet(way, here, there);
            if (way.meets)
                continue;
            out.out = c;
            brim = there.height_m;
        }
        if (out.out == 0)
            return;
        const double bottom = here.height_m - here.dug_m;
        double deep = brim - bottom;
        if (deep > here.most_m) {
            if (here.most_m > kThawSinksM)
                return;
            deep = here.most_m;
            out.out = 0;  // the water seeps away through the thawed ground
        }
        if (deep <= 0.0)
            return;
        // It keeps clear of streams that run past.
        double shore = kPondReach * level_.apart_km;
        if (here.stream_km < 1.0e9)
            shore = std::min(shore, kPondKeepsOff * here.stream_km);
        std::array<H3Index, 19> ring{};
        if (gridDisk(here.cell, 2, ring.data()) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        for (const H3Index c : ring) {
            if (c == 0 || c == here.cell)
                continue;
            const Link from = link(c);
            if (from.down == 0 || (from.down == here.cell && !from.meets))
                continue;
            const Vec3 line = (from.meets ? from.end.at : link(from.down).at) - from.at;
            const double part = std::clamp(
                dot(here.at - from.at, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            shore = std::min(
                shore, kPondKeepsOff * radius_km_ * length(here.at - (from.at + line * part)));
        }
        // What the land around has shed since lies on its floor, and in dry country it loses
        // more to the air than comes in. A hollow is a bowl: its water is half its surface
        // times its depth, and the surface shrinks with the depth.
        out.cells = drained(here.cell, kStepsUp);
        const double land_km2 = out.cells * std::sqrt(0.75) * level_.apart_km * level_.apart_km;
        const double lake_km2 = kPi * shore * shore;
        const double mud = 2.0 * here.mud_m * land_km2 / lake_km2;
        const double full = land_km2 / (here.evaporates * lake_km2);
        if (full < 1.0) {
            deep *= full;
            out.out = 0;
        }
        if (mud >= deep)
            return;  // a bog, or a dry flat
        out.holds = true;
        out.pond = {here.at,
                    bottom + deep,
                    deep,
                    here.dug_m,
                    bottom + mud,
                    shore,
                    here.most_m > kThawSinksM ? here.ice_way : Vec3{}};
    }
    bool leads_away(H3Index from, H3Index cell) {
        for (int k = 0; k < kFollows; ++k) {
            const Link way = link(from);
            if (way.down == cell)
                return way.meets;
            if (way.joined || way.meets || way.down == 0)
                return k > 0 || way.joined || way.meets;
            from = way.down;
        }
        return true;
    }

    // How many cells drain through this one, itself included, counted `steps` cells up.
    double drained(H3Index cell, int steps) {
        double cells = 1.0;
        if (steps == 0)
            return cells;
        const std::array<H3Index, 6> around = place(cell).around;
        for (const H3Index c : around) {
            if (c == 0)
                continue;
            const Link from = link(c);
            if (from.down == cell && !from.meets)
                cells += drained(c, steps - 1);
        }
        return cells;
    }

    // How far a stream has followed its river down into a gorge.
    double followed(const Point& here, double cells) const {
        const double km2 = cells * std::sqrt(0.75) * level_.apart_km * level_.apart_km;
        if (km2 < kSmallestStreamKm2)
            return 0.0;
        const double rise = here.late_rise_m / std::sqrt(km2);
        return std::max(0.0, std::min(here.late_m, here.above_m) - rise);
    }

    // How deep a stream would cut here if it ran nowhere.
    Bed cut(H3Index cell) { return cut(point(cell), drained(cell, kStepsUp)); }
    Bed cut(const Point& here, double cells) const {
        Bed out;
        out.cell = here.cell;
        out.cells = cells;
        if (here.above_m <= 0.0) {
            out.height_m = here.height_m - here.above_m;  // at the level of the water there
            return out;
        }
        // The more land a stream drains, the wider the country it has shaped: depth follows
        // the width of its basin just as the height of hills follows their width.
        const double sides = kSteepest * level_.reach_km * 1000.0;
        // On the wall of a gorge the ground falls by far more over the same width, if the
        // valley is narrow enough to fit on it.
        const double fits = here.wall_km > 0.0 ? level_.apart_km / here.wall_km : 0.0;
        const double relief = std::hypot(here.relief_m * level_.relief,
                                         here.wall_m_km * level_.apart_km / (1.0 + fits * fits));
        const double wanted = relief * kHeadwater *
                              hill_height(level_.apart_km * std::sqrt(out.cells)) /
                              hill_height(level_.apart_km);
        const double depth = wanted / std::hypot(1.0, wanted / sides);
        // No stream cuts below the water it runs to.
        const double room = here.above_m;
        out.height_m = here.height_m + room * std::expm1(-depth / room);
        const double late = followed(here, out.cells);
        out.late_m =
            std::min(late / std::hypot(1.0, late / sides), out.height_m - (here.height_m - room));
        return out;
    }

    // Water does not run uphill: a bed lies no lower than the next one down. So the way down
    // comes first, to where the stream ends, meets a coarser one or is known. It ends, as
    // every point lies lower than the one before.
    Bed bed(H3Index cell) {
        if (const Bed* const known = kept_.beds.find(cell))
            return *known;
        std::vector<Bed> way;
        double next_m = -1.0e9, next_low_m = -1.0e9;
        for (H3Index c = cell; c != 0;) {
            if (const Bed* const known = kept_.beds.find(c)) {
                next_m = known->height_m;
                next_low_m = next_m - known->late_m;
                break;
            }
            way.push_back(cut(c));
            const Link here = link(c);
            if (here.meets) {
                const Bed end = cut(here.end, way.back().cells);
                next_m = end.height_m;
                next_low_m = next_m - end.late_m;
                break;
            }
            if (here.down == 0 && !here.joined) {
                const Hollow lake = hollow(c);
                if (lake.holds)
                    next_m = next_low_m = lake.pond.level_m;
            }
            c = here.joined ? 0 : here.down;
        }
        Bed first;
        for (std::size_t k = way.size(); k-- > 0;) {
            way[k].height_m = std::max(way[k].height_m, next_m);
            next_m = way[k].height_m;
            way[k].late_m = std::min(way[k].late_m, next_m - next_low_m);
            next_low_m = next_m - way[k].late_m;
            first = way[k];
            kept_.beds.keep(Bed(first));
        }
        return first;
    }

    const Streams& streams_;
    KeptLevel& kept_;
    const StreamLevel& level_;
    std::size_t index_;
    uint64_t seed_;
    double radius_km_;
    uint32_t near_;
    const Streams::Ground& ground_;
};

}  // namespace

struct Streams::Kept {
    uint64_t id = 0;
    std::vector<KeptLevel> levels;
};

Streams::Streams(uint64_t seed, double radius_km, double cell_spacing_km, int cell_resolution)
    : seed_(seed), radius_km_(radius_km) {
    static std::atomic<uint64_t> made{0};
    id_ = ++made;
    for (int r = cell_resolution + 1; r <= 15; ++r) {
        int64_t cells = 0;
        if (getNumCells(r, &cells) != E_SUCCESS)
            throw WorldGenError("H3 failed: getNumCells");
        // As many hexagons of this size cover the planet.
        const double area = 4.0 * kPi * radius_km * radius_km / static_cast<double>(cells);
        const double apart = std::sqrt(2.0 * area / std::sqrt(3.0));
        if (apart < kNarrowestKm)
            break;
        levels_.push_back({r, apart, kValleyReach * apart,
                           hill_height(apart) / hill_height(2.0 * cell_spacing_km)});
    }
}

Streams::Kept& Streams::kept() const {
    // For two planets, or a game that compares them would begin anew with every point.
    thread_local std::array<Kept, 2> lately;
    Kept& kept = lately[id_ % 2];
    if (kept.id != id_) {
        kept.id = id_;
        kept.levels.clear();
        kept.levels.resize(levels_.size());
    }
    return kept;
}

Vec3 Streams::bent(const Vec3& at, std::size_t level, double spacing_km) const {
    Vec3 place = at;
    double wave = 0.8 * levels_[level].apart_km, swing = kStreamBends * levels_[level].apart_km;
    // Streams wind at every size; ravines run straighter down their slopes.
    const uint64_t sizes = level < 4 ? 5 - level : 1;
    for (uint64_t o = 0; o < sizes && (o == 0 || wave > 4.0 * spacing_km); ++o) {
        const Vec3 q = place * (radius_km_ / wave);
        const uint64_t field = 3 * (8 * level + o);
        place = place + Vec3{octave_noise(seed_, Stage::stream_bends, field, q),
                             octave_noise(seed_, Stage::stream_bends, field + 1, q),
                             octave_noise(seed_, Stage::stream_bends, field + 2, q)} *
                            (swing / radius_km_);
        wave *= 0.5;
        swing *= 0.5;
    }
    return place;
}

const std::vector<Stretch>& Streams::near(const Vec3& at, std::size_t level, uint32_t cell,
                                          const Ground& ground) const {
    return Finder(*this, kept().levels[level], levels_[level], level, seed_, radius_km_, cell,
                  ground)
        .home(at)
        .stretches;
}

const std::vector<Pond>& Streams::ponds(const Vec3& at, std::size_t level, uint32_t cell,
                                        const Ground& ground) const {
    return Finder(*this, kept().levels[level], levels_[level], level, seed_, radius_km_, cell,
                  ground)
        .home(at)
        .ponds;
}

}  // namespace worldgen
