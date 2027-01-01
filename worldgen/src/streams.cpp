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
constexpr double kOffCentre = 0.32;    // of the distance between points
constexpr double kJoins = 0.35;        // a point this near to a coarser stream lies on it
constexpr double kValleyReach = 0.55;

// The depth of a valley is a share of the drop across it.
constexpr double kDepth = 0.21;
constexpr double kWidestKm = 14.0;
// Soil creep and vegetation blunt small ones more than large ones.
constexpr double kBlunting = 0.33;
// Steeper ground than this slides, so valleys stop growing with the slope.
constexpr double kSteepest = 0.7;

constexpr std::size_t kKeptPoints = 4096, kKeptHomes = 1024;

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
};
struct Link {
    H3Index cell = 0;
    H3Index down = 0;  // 0 where water gathers
    Vec3 at;
    double bed_m = 0.0;
};
struct Home {
    H3Index cell = 0;
    std::vector<Stretch> stretches;
};

struct KeptLevel {
    std::vector<Place> places = std::vector<Place>(kKeptPoints);
    std::vector<Point> points = std::vector<Point>(kKeptPoints);
    std::vector<Link> links = std::vector<Link>(kKeptPoints);
    std::vector<Home> homes = std::vector<Home>(kKeptHomes);
    H3Index last = 0;
};

// Works out one level, keeping what the next pixel will ask for again.
class Finder {
   public:
    Finder(KeptLevel& kept, const StreamLevel& level, std::size_t index, uint64_t seed,
           double radius_km, uint32_t near, const Streams::Ground& ground)
        : kept_(kept),
          level_(level),
          index_(index),
          seed_(seed),
          radius_km_(radius_km),
          near_(near),
          ground_(ground) {}

    const Home& home(const Vec3& at) {
        const H3Index cell = cell_at(at);
        Home& out = kept_.homes[mix(cell) % kKeptHomes];
        if (out.cell == cell)
            return out;
        out.cell = 0;
        out.stretches.clear();
        const Vec3 centre = place(cell).centre;
        // A stretch whose valley reaches into the cell starts at most three rings away.
        std::array<H3Index, 37> ring{};
        if (gridDisk(cell, 3, ring.data()) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::sort(ring.begin(), ring.end());
        const double within = (0.85 * level_.apart_km + level_.reach_km) / radius_km_;
        for (const H3Index c : ring) {
            if (c == 0)
                continue;
            const Link from = link(c);
            if (from.down == 0)
                continue;
            const Link to = link(from.down);
            const Vec3 line = to.at - from.at;
            const double part = std::clamp(
                dot(centre - from.at, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            const Vec3 gap = centre - (from.at + line * part);
            if (dot(gap, gap) < within * within)
                out.stretches.push_back({from.at, to.at, from.bed_m, to.bed_m});
        }
        out.cell = cell;
        return out;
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
        Place& out = kept_.places[mix(cell) % kKeptPoints];
        if (out.cell == cell)
            return out;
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
        return out;
    }

    Point point(H3Index cell) {
        Point& kept = kept_.points[mix(cell) % kKeptPoints];
        if (kept.cell == cell)
            return kept;
        Point out;
        out.cell = cell;
        const Vec3 centre = place(cell).centre;
        const Vec3 shift = random_direction(seed_, Stage::streams, cell);
        out.at = normalized(centre + (shift - centre * dot(shift, centre)) *
                                         (kOffCentre * level_.apart_km / radius_km_));
        StreamGround g = ground_(out.at, index_, near_);
        if (g.by_stream && g.stream_km < kJoins * level_.apart_km) {
            out.at = normalized(g.stream);
            g = ground_(out.at, index_, g.cell);
        }
        near_ = g.cell;
        out.height_m = g.height_m;
        kept = out;
        return out;
    }

    Link link(H3Index cell) {
        Link& kept = kept_.links[mix(cell) % kKeptPoints];
        if (kept.cell == cell)
            return kept;
        const Point here = point(cell);
        Link out;
        out.cell = cell;
        out.at = here.at;
        double lowest = here.height_m, drop = 0.0, count = 0.0;
        const std::array<H3Index, 6> around = place(cell).around;
        for (const H3Index c : around) {
            if (c == 0)
                continue;
            const Point there = point(c);
            drop += std::abs(there.height_m - here.height_m);
            count += 1.0;
            if (there.height_m < lowest) {
                lowest = there.height_m;
                out.down = c;
            }
        }
        if (here.height_m <= 0.0) {  // the sea
            out.down = 0;
            out.bed_m = here.height_m;
        } else {
            const double fall = drop / count / (level_.apart_km * 1000.0);
            const double felt = fall / std::sqrt(1.0 + (fall / kSteepest) * (fall / kSteepest));
            const double depth = kDepth * std::pow(level_.apart_km / kWidestKm, kBlunting) * felt *
                                 level_.apart_km * 1000.0;
            // No stream cuts below the sea that it runs to.
            out.bed_m = std::max(std::min(here.height_m, 0.5), here.height_m - depth);
        }
        kept = out;
        return out;
    }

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

Streams::Streams(uint64_t seed, double radius_km, int cell_resolution)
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
        levels_.push_back({r, apart, kValleyReach * apart});
    }
}

Streams::Kept& Streams::kept() const {
    thread_local Kept kept;
    if (kept.id != id_) {
        kept.id = id_;
        kept.levels.clear();
        kept.levels.resize(levels_.size());
    }
    return kept;
}

const std::vector<Stretch>& Streams::near(const Vec3& at, std::size_t level, uint32_t cell,
                                          const Ground& ground) const {
    return Finder(kept().levels[level], levels_[level], level, seed_, radius_km_, cell, ground)
        .home(at)
        .stretches;
}

}  // namespace worldgen
