#include "worldgen/terrain.h"

#include <h3api.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

#include "air.h"
#include "craters.h"
#include "grid.h"
#include "growth.h"
#include "ice.h"
#include "meanders.h"
#include "random.h"
#include "stages.h"
#include "streams.h"
#include "worldgen/geology.h"

namespace worldgen {

namespace {

// The noise swings by about this much, root mean square, over half a wave.
constexpr double kNoiseSwing = 0.38;
// From ridge to valley, hills are this many times their root mean square.
constexpr double kRidgeToValley = 2.8;
// Even plains roll by some tens of metres from one cell to the next.
constexpr double kPlainsRoughnessM = 35.0;
constexpr int kMostOctaves = 16;

// Shapes smaller than this are stones and hummocks, which soften every slope
// but do not make it steeper.
constexpr double kSlopeOverKm = 0.1;
// The share of all height differences that lies in one octave, when each is lower than the
// one above as `hill_height` says.
const double kPart = std::sqrt(1.0 - std::pow(2.0, -2.0 * kWideHills));
// How much the small valleys lower the land on average, next to its roughness: measured
// on cells of every kind, 0.6 to 0.7 throughout.
constexpr double kValleysTake = 0.65;
// Valleys begin to show when they are this many pixels wide.
constexpr double kFade = 1.25;

// Flat layers of rock: hard ones stand as cliffs, soft ones as slopes. Single layers are
// some tens of metres to two hundred thick, as in the walls of the Grand Canyon, where
// cliffs are about six times as steep as the slopes between them.
constexpr double kThinLayerM = 30.0, kThickLayerM = 200.0;
constexpr double kCliffSteeper = 6.0;
constexpr uint64_t kLayers = 24;  // alternately soft and hard; the pile repeats below itself
// Layers bend gently up and down over long distances.
constexpr double kLayersBendM = 500.0, kLayersBendKm = 1200.0;
// Soil and plants hide the steps where rain keeps them growing. At this much rain a year
// they hide half: dry woodland begins there.
constexpr double kSoilRainMm = 700.0;
// Above the water the steps take this much height to appear: rubble lies at the foot.
constexpr double kRubbleM = 120.0;
constexpr double kStepsOverKm = 1.0;  // the sides of valleys wider than this have steps

// Rivers bend at every size, by this share of the length of each bend.
constexpr double kRiversBend = 0.125;
// A wide river cuts off the bends that are too small for it. Those as long as this many of its
// widths are half as strong: as long as the windings it makes of its own, some eleven widths
// (Leopold and Wolman 1960).
constexpr double kBendWidths = 11.0;
constexpr int kRiverPieces = 8;
// The head of a trough, as a share of the way through its first cell: some ten kilometres, as
// far as the peaks reach that feed a glacier from both sides.
constexpr double kTroughHead = 0.3;
// The floor of a river's valley on flat land, and how it narrows where hills crowd in.
constexpr double kFloorWidths = 1300.0, kFloorHillsM = 50.0;
constexpr double kWidestFloor = 0.12;  // of a cell
// Steeper than this times flow^-0.44 a river splits around bars instead of winding (Leopold
// and Wolman 1957, for the flow that fills its banks, here some three times the mean).
constexpr double kBraidSlope = 0.012, kBankfull = 3.0;
// Roots hold banks together: under a full cover of plants the limit is this much higher
// (Millar 2000: with the friction angle of the bank, 40 to 80 degrees, to the power of 1.75).
constexpr double kRootsHold = 3.4;
// Over this last share of its way a river straightens to meet another, a delta or the sea.
constexpr double kStraightens = 0.3;
// From farther off than this, in km and in widths of the river, its bends don't show.
constexpr double kBendsShowKm = 2.0, kBendsShow = 20.0;
constexpr double kJoinsOver = 0.06;    // share of the way over which it takes up another's water
constexpr double kNotchM = 10.0;       // a gorge less deep than this is none yet
constexpr double kTurnsToRiver = 4.0;  // streams do so within the outer quarter of its valley
// A crater's rim wanders by about this share of its radius, and the hills in its middle are as
// uneven as this.
constexpr double kUnevenRim = 0.06, kUnevenHills = 1.5;
// A crater wipes out the valleys of streams less than half its width apart: those it has now have
// run since it was made.
constexpr double kStreamsInCrater = 2.0;
// Over this height above a wide lake, mud beside a trough comes to its full height.
constexpr double kBanksGrowM = 10.0;
// Land is worn down by this much a year for each km between its ridges and valleys (Ahnert
// 1970, for basins of middle latitudes), in m.
constexpr double kWearsPerKm = 1.535e-4;
// Ground stays frozen in patches where the year is below the first on average, and everywhere
// below the second.
constexpr double kFrozenInPatchesC = -2.0, kFrozenC = -8.0;
// How fast the shore of a wide lake or the sea rises next to the ground that it stands on, and
// up to which share of a dry cell it reaches.
// (Its floor falls away as many times faster than the height between the cells does, until it
// comes to that.)
constexpr double kShoreRises = 0.05, kShoreShare = 0.1, kShoreFalls = 3.0;
constexpr double kDrownsOver = 0.05;   // of a river's way through a cell, from its end on
constexpr double kFarBelowM = 1000.0;  // below all that a stream cuts
constexpr double kDropOffM = 60.0;     // a river's floor ends over this much depth of still water

// How high the beach stands behind the shore of still water, where the ground would lie lower:
// storm waves throw it up by a few metres at most.
constexpr double kBeachM = 3.0;
static double beach_m(double over_m) {
    return -kBeachM * std::expm1(-kShoreRises * over_m / kBeachM);
}

// The rim of a gorge lies at most this share of a cell away, since a river runs up to half
// a cell from the centre and only the cells around a point are asked.
constexpr double kWidestGorge = 0.27;
constexpr double kUnevenTrough = 0.6;
constexpr double kWornSidesM = 300.0;
constexpr double kFloodFallsM = 400.0;
constexpr double kFloodShowsM = 10.0;  // water shallower than this fills up less beside it
constexpr double kGorgeBankKm = 0.02;
// The bank around a small lake, in distances from its middle to its shore.
// Their shores are as ragged as coasts are, and ice makes them so many times longer than wide.
constexpr double kRaggedShore = 0.5, kRaggedFiner = 0.65, kLong = 1.8;
constexpr uint64_t kShoreSizes = 6;
constexpr double kLipFalls = 8.0;  // times its depth, over the distance to its shore
// Banks of old beaches on Hudson Bay lie some 45 years of uplift apart (Fairbridge and
// Hillaire-Marcel 1977). They stand this share of that height above the line between them, and
// not on ground steeper than this.
constexpr double kStormYears = 45.0, kBankStands = 0.3, kGravelHolds = 0.05;
constexpr double kBankTop = 1.3, kBanksEnd = 2.0;
// The land of a delta shows where this much of the cells around a point is built, and the
// banks of its channels stand this high over the water.
constexpr double kDeltaShows = 0.25;
constexpr double kDeltaBankM = 0.7;
constexpr double kDeltaBeachKm = 0.6;

Vec3 vec(const std::array<float, 3>& a) {
    return {static_cast<double>(a[0]), static_cast<double>(a[1]), static_cast<double>(a[2])};
}
std::array<float, 3> packed(const Vec3& a) {
    return {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)};
}
double smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

}  // namespace

// Where a smooth slope's height ends up once hard layers have steepened and soft ones
// have worn back, and how much steeper the slope is there.
struct Stepped {
    double height_m, steeper;
};
Stepped step_slope(const std::vector<double>& layers, double height_m) {
    double pile = 0.0;
    for (const double m : layers)
        pile += m;
    double base = pile * std::floor(height_m / pile);
    // A soft layer and the hard one above it keep their height together.
    for (std::size_t k = 0; k + 1 < layers.size(); k += 2) {
        const double soft = layers[k], hard = layers[k + 1];
        const double at = height_m - base;
        if (at > soft + hard) {
            base += soft + hard;
            continue;
        }
        const double gentle = (soft + hard / kCliffSteeper) / (soft + hard);
        const double turn = soft / gentle;  // where the slope meets the cliff
        if (at < turn)
            return {base + at * gentle, gentle};
        return {base + soft + (at - turn) * gentle * kCliffSteeper, gentle * kCliffSteeper};
    }
    return {height_m, 1.0};
}

struct Terrain::Built {
    double share = 0.0, height_m = 0.0;  // of the land, 0 to 1
    double shore_km = 0.0;               // about how far inland
    // The nearest channel, if its bank is near: how far its middle is.
    double distance_km = 1.0e9, width_km = 0.0, flow_m3s = 0.0, level_m = 0.0;
    Vec3 beside;        // from there to here
    uint32_t cell = 0;  // of its river
};

// A river's way through a cell, with what changes along it. Values at its start, middle and end
// are bent between them like the way itself.
struct Course {
    std::array<Vec3, 4> way{};  // the corners of a smooth curve
    uint32_t from = 0;          // the cell that a lesser river comes from
    std::array<double, 3> level{}, gorge{}, side{}, keeps_up{}, trough{}, form{}, bed{};
    std::array<double, 3> floor{}, winds{};  // the valley floor in widths, and how far it winds
    double ends = 1.0;    // where it comes to still water or a delta, as a share of the way
    double meets = 0.0;   // how high the water stands there
    bool on = false;      // in a lake, from which it runs on
    double beyond = 0.0;  // the water where it ends
    double flow_a = 0.0, flow_b = 0.0;
    bool spring = false;  // begins here
    bool stops = false;   // ends in another river, a delta or the sea
    // How many of its widths the river has come, from some place upstream.
    std::array<double, kRiverPieces + 1> come{};
    std::array<Vec3, kRiverPieces + 1> corners{};  // places on the curve
    struct Joins {
        double at, flow;
    };
    std::array<Joins, 6> joins{};
    std::size_t joining = 0;

    static double between(const std::array<double, 3>& of, double t) {
        return of[0] * ((1.0 - t) * (1.0 - t)) + of[1] * (2.0 * t * (1.0 - t)) + of[2] * (t * t);
    }
    Vec3 at(double t) const {
        const double u = 1.0 - t;
        return way[0] * (u * u * u) + way[1] * (3.0 * u * u * t) + way[2] * (3.0 * u * t * t) +
               way[3] * (t * t * t);
    }
    Vec3 ahead(double t) const {
        const double u = 1.0 - t;
        return (way[1] - way[0]) * (3.0 * u * u) + (way[2] - way[1]) * (6.0 * u * t) +
               (way[3] - way[2]) * (3.0 * t * t);
    }
    // Without the steps where others join, for what has to change slowly.
    double even_flow(double t) const { return flow_a + (flow_b - flow_a) * t; }
    double flow(double t) const {
        double out = even_flow(t);
        for (std::size_t j = 0; j < joining; ++j)
            out += joins[j].flow * (smooth((t - joins[j].at) / kJoinsOver) - t);
        return std::max(0.0, out);
    }
    double widths(double t) const {
        const double piece = std::clamp(t, 0.0, 1.0) * kRiverPieces;
        const auto k = std::min(static_cast<std::size_t>(piece), come.size() - 2);
        return come[k] + (come[k + 1] - come[k]) * (piece - static_cast<double>(k));
    }
    double wound(double t) const {
        return between(winds, t) *
               (stops ? smooth((ends - t) / std::max(1.0e-9, std::min(ends, kStraightens))) : 1.0);
    }
    // The level of the river, which comes down to that of the water where it ends.
    double level_m(double t) const {
        const double runs = between(level, t);
        if (ends >= 1.0 || (ends <= 0.0 && on))
            return runs;
        if (t >= ends)
            return meets;
        // All the way from its spring to still water it falls the more the less water it has, as
        // the inverse root of its flow (Hack 1957).
        if (spring && !on) {
            const double last = std::sqrt(even_flow(ends));
            return meets + (level[0] - meets) * (last - std::sqrt(even_flow(t))) /
                               std::max(1.0e-9, last - std::sqrt(flow_a));
        }
        return runs + (meets - between(level, ends)) * (t / ends);
    }
    void measure(double begins, double radius_km) {
        come[0] = begins;
        for (std::size_t k = 0; k < corners.size(); ++k)
            corners[k] = at(static_cast<double>(k) / kRiverPieces);
        for (std::size_t k = 0; k + 1 < come.size(); ++k) {
            const double a = static_cast<double>(k) / kRiverPieces, b = a + 1.0 / kRiverPieces;
            come[k + 1] = come[k] + radius_km * length(at(b) - at(a)) /
                                        river_width_km(std::max(1.0e-3, even_flow(0.5 * (a + b))));
        }
    }
};

// All rivers of a cell: the main one and those that meet it there.
struct Terrain::Courses {
    uint64_t planet = 0;
    uint32_t cell = 0;
    Course main;
    std::array<Course, 6> sides;
    std::size_t side_count = 0;
};

struct Terrain::Shaped {
    GroundPoint ground;
    StreamGround streams;
};

struct Terrain::KnownPlace {
    std::atomic<double> land_m{std::numeric_limits<double>::quiet_NaN()}, water_m{0.0};
};

// How far the blast has levelled the hills, `x` radii from the middle of a crater. As it wears
// down, new ones are cut.
static double levels_out(double left, double x) {
    return std::sqrt(left) * smooth(2.0 * (1.2 - x));
}

struct Terrain::Pit {
    double height_m = 0.0;  // above the land around, which is `land_m` as far as it is `level`
    double land_m = 0.0, level = 0.0;
    double buried = 0.0;  // how little streams have cut since, 0 to 1
    Vec3 slope;
    bool inside = false, in_sea = false;
    bool by_cells = false;  // so wide that the cells know its water
    double water_m = -1.0e9, ends_m = 0.0;
};

// Leopold and Maddock's relations (1953) with common coefficients.
double river_width_km(double discharge_m3s) {
    return 0.005 * std::sqrt(discharge_m3s);
}
double river_nearness(double distance_km, double width_km) {
    const double off_km = distance_km - 0.5 * width_km;
    return off_km / (0.15 + 3.0 * width_km);
}
double river_reach_km(double width_km) {
    return 0.5 * width_km + 2.0 * (0.15 + 3.0 * width_km);
}
double river_depth_m(double discharge_m3s) {
    return 0.3 * std::pow(discharge_m3s, 0.4);
}

Terrain::Terrain(const WorldAtlas& atlas) : atlas_(&atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = atlas.cell_count();
    const double radius = atlas.spec.planet.radius_km;
    lapse_c_per_m_ = lapse_k_per_km(atlas.spec.planet) / 1000.0;
    center_.assign(n, {0.0, 0.0, 0.0});
    around_.assign(n, {});
    slope_.assign(n, {0.0, 0.0, 0.0});
    ice_slope_.resize(n);
    reach_.resize(n);
    roughness_m_.resize(n);
    can_flood_.assign(n, 0);
    layered_.assign(n, 0.0F);
    keeps_up_.assign(n, 0.0F);
    ground_m_ = p.elevation_m;
    for (std::size_t i = 0; i < n; ++i)
        ground_m_[i] -= p.crater_m[i];
    for (uint64_t k = 0; k < kLayers; ++k)
        layers_m_.push_back(kThinLayerM * std::pow(kThickLayerM / kThinLayerM,
                                                   random_unit(atlas.spec.seed, Stage::strata, k)));
    // What a cell adds to its river, over its area.
    std::vector<double> adds(p.discharge_m3s.begin(), p.discharge_m3s.end());
    for (std::size_t i = 0; i < n; ++i)
        if (p.downstream[i] != kNowhere)
            adds[p.downstream[i]] -= static_cast<double>(p.discharge_m3s[i]);
    runoff_m3s_km2_.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        runoff_m3s_km2_[i] = static_cast<float>(std::max(0.0, adds[i]) / p.area_km2[i]);
    for (std::size_t i = 0; i < n; ++i) {
        const double lat = static_cast<double>(p.latitude_deg[i]) * kPi / 180.0;
        const double lng = static_cast<double>(p.longitude_deg[i]) * kPi / 180.0;
        center_[i] =
            packed({std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)});
        // Neighbouring hexagons of area A have centres sqrt(2 A / sqrt 3) apart.
        const double spacing = std::sqrt(2.0 * p.area_km2[i] / std::sqrt(3.0));
        spacing_km_ += spacing / static_cast<double>(n);
        // Short of the second ring, so cells outside the ring never matter.
        reach_[i] = static_cast<float>(1.15 * spacing / radius);

        around_[i].fill(kNoCell);
        around_[i][0] = static_cast<uint32_t>(i);
        H3Index disk[7] = {};
        if (gridDisk(p.cell[i], 1, disk) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::size_t next = 1;
        for (const H3Index c : disk) {
            if (c != 0 && c != p.cell[i])
                around_[i][next++] = find_cell(p.cell, c);
        }
        // The river went down by the depth of its gorge in the time of its cutting, and a
        // stream cuts as slope times the root of its flow. Dry land has none that keep up.
        const double down_a_year = static_cast<double>(p.gorge_depth_m[i]) /
                                   (static_cast<double>(kGorgeSteps) * kGorgeStepMyr * 1.0e6);
        const double flow_m2 = static_cast<double>(runoff_m3s_km2_[i]) * 3.156e7;
        if (down_a_year > 0.0)
            keeps_up_[i] = static_cast<float>(
                1000.0 * down_a_year /
                (kCutPerYear * strength_of(static_cast<Rock>(p.rock[i])).cut * std::sqrt(flow_m2) +
                 down_a_year));
        // Layers lie flat where no mountain belt has folded them; lava flows do too.
        const auto rock = static_cast<Rock>(p.rock[i]);
        const bool layers =
            rock == Rock::sandstone || rock == Rock::limestone || rock == Rock::volcanic;
        const bool folded = (p.setting[i] & (kMountainBelt | kOldBelt)) != 0;
        const double rain = static_cast<double>(p.precipitation_mm[i]) / kSoilRainMm;
        layered_[i] = layers && !folded ? static_cast<float>(1.0 / (1.0 + rain * rain)) : 0.0F;
    }
    streams_ = std::make_shared<const Streams>(atlas.spec.seed, radius, spacing_km_,
                                               getResolution(p.cell.front()));
    for (std::size_t i = 0; i < n; ++i) {
        // The slope through the neighbours. They stand evenly around the cell, so
        // the least-squares plane is a plain sum.
        const Vec3 here = vec(center_[i]);
        Vec3 sum;
        double square = 0.0, height_square = 0.0;
        int count = 0;
        for (std::size_t k = 1; k < 7; ++k) {
            const uint32_t c = around_[i][k];
            if (c == kNoCell)
                continue;
            const Vec3 step = vec(center_[c]) - here;
            const double rise =
                static_cast<double>(ground_m_[c]) - static_cast<double>(ground_m_[i]);
            sum = sum + step * rise;
            square += dot(step, step);
            height_square += rise * rise;
            ++count;
            if (p.surface[c] == static_cast<uint8_t>(Surface::ocean))
                can_flood_[i] = 1;
        }
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean))
            can_flood_[i] = 1;
        if (p.surface[i] == static_cast<uint8_t>(Surface::basin))
            can_flood_[i] = 0;
        sum = sum * (2.0 / square);
        slope_[i] = packed(sum);
        roughness_m_[i] =
            static_cast<float>(std::hypot(kPlainsRoughnessM, std::sqrt(height_square / count)));
        Vec3 ice_slope;
        for (std::size_t k = 1; k < 7; ++k) {
            const uint32_t c = around_[i][k];
            if (c != kNoCell)
                ice_slope = ice_slope + (vec(center_[c]) - here) *
                                            static_cast<double>(p.ice_age_ice_m[c] + ground_m_[c] -
                                                                p.ice_age_ice_m[i] - ground_m_[i]);
        }
        ice_slope_[i] = packed(ice_slope);
    }
    rivers_changed();
    meanders_ = std::make_shared<const Meanders>(atlas.meanders);
    largest_.assign(n, kNoCell);
    for (std::size_t i = 0; i < n; ++i) {
        const uint32_t to = p.downstream[i];
        if (carries(static_cast<uint32_t>(i)) &&
            (largest_[to] == kNoCell || p.discharge_m3s[i] > p.discharge_m3s[largest_[to]]))
            largest_[to] = static_cast<uint32_t>(i);
    }
    // Every river goes on with its windings where the cell above has left them.
    come_.assign(n, 0.0);
    const std::vector<uint32_t> upwards = from_the_mouths_up(p);
    for (std::size_t k = upwards.size(); k-- > 0;) {
        const uint32_t i = upwards[k];
        if (!carries(i))
            continue;
        const double from =
            largest_[i] != kNoCell
                ? come_[largest_[i]]
                : kMeanderLength * random_unit(atlas.spec.seed, Stage::meanders, 1, p.cell[i]);
        come_[i] = std::fmod(main_course(i, from).come.back(), kMeanderLength);
    }
    const DeltaLayer& d = atlas.deltas;
    std::vector<std::vector<uint32_t>> reached(d.size() > 0 ? n : 0);
    first_channel_.assign(d.height_m.size() + 1, 0);
    std::vector<std::pair<uint32_t, uint32_t>> beside;  // a point and a channel near it
    for (std::size_t k = 0; k < d.size(); ++k) {
        const double lat = d.latitude_deg[k] * kPi / 180.0, lng = d.longitude_deg[k] * kPi / 180.0;
        const double to = d.seaward_deg[k] * kPi / 180.0;
        const Vec3 origin{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        const Vec3 north{-std::sin(lat) * std::cos(lng), -std::sin(lat) * std::sin(lng),
                         std::cos(lat)};
        const Vec3 ahead =
            north * std::cos(to) + Vec3{-std::sin(lng), std::cos(lng), 0.0} * std::sin(to);
        const Vec3 left = cross(origin, ahead);
        flats_.push_back({{origin.x, origin.y, origin.z},
                          {ahead.x, ahead.y, ahead.z},
                          {left.x, left.y, left.z}});
        // All cells that it may reach, from its own outwards.
        const double grain = static_cast<double>(d.spacing_km[k]);
        const double reach =
            grain *
                (2.0 +
                 std::hypot(std::max(std::abs(d.left[k]), std::abs(d.left[k] + d.wide[k])),
                            std::max(std::abs(d.bottom[k]), std::abs(d.bottom[k] + d.tall[k])))) +
            1.2 * spacing_km_;
        std::vector<uint32_t> row{d.cell[k]};
        reached[d.cell[k]].push_back(static_cast<uint32_t>(k));
        for (std::size_t i = 0; i < row.size(); ++i) {
            for (const uint32_t c : around_[row[i]]) {
                if (c == kNoCell || (!reached[c].empty() && reached[c].back() == k) ||
                    radius * length(vec(center_[c]) - origin) > reach)
                    continue;
                reached[c].push_back(static_cast<uint32_t>(k));
                row.push_back(c);
            }
        }
        const uint32_t last =
            k + 1 < d.size() ? d.first_channel[k + 1] : static_cast<uint32_t>(d.flow_m3s.size());
        for (uint32_t c = d.first_channel[k]; c < last; ++c) {
            const int beyond =
                1 + static_cast<int>(
                        river_reach_km(river_width_km(static_cast<double>(d.flow_m3s[c]))) / grain);
            const auto range = [&](float a, float b, int from, int count) {
                const double low = static_cast<double>(std::min(a, b)) / grain - from;
                const double high = static_cast<double>(std::max(a, b)) / grain - from;
                return std::pair(std::max(0, static_cast<int>(std::floor(low)) - beyond),
                                 std::min(count - 1, static_cast<int>(std::ceil(high)) + beyond));
            };
            const auto [x0, x1] = range(d.from_x_km[c], d.to_x_km[c], d.left[k], d.wide[k]);
            const auto [y0, y1] = range(d.from_y_km[c], d.to_y_km[c], d.bottom[k], d.tall[k]);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    beside.emplace_back(
                        d.first_ground[k] + static_cast<uint32_t>(y * d.wide[k] + x), c);
        }
    }
    std::sort(beside.begin(), beside.end());
    for (const auto& [point, c] : beside) {
        ++first_channel_[point + 1];
        channel_.push_back(c);
    }
    for (std::size_t i = 1; i < first_channel_.size(); ++i)
        first_channel_[i] += first_channel_[i - 1];
    first_delta_.assign(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!reached.empty())
            delta_.insert(delta_.end(), reached[i].begin(), reached[i].end());
        first_delta_[i + 1] = static_cast<uint32_t>(delta_.size());
    }
    // No stream cuts below the place where its water ends: the sea, or the bottom of a
    // basin without a way out.
    lowest_m_.assign(n, 0.0F);
    std::vector<uint8_t> known(n, 0);
    std::vector<uint32_t> way;
    for (std::size_t i = 0; i < n; ++i) {
        auto c = static_cast<uint32_t>(i);
        way.clear();
        while (known[c] == 0 && p.downstream[c] != kNowhere) {
            way.push_back(c);
            c = p.downstream[c];
        }
        if (known[c] == 0) {
            known[c] = 1;
            lowest_m_[c] =
                can_flood_[c] != 0 ? 0.0F : std::max(p.elevation_m[c], p.water_level_m[c]);
        }
        for (const uint32_t up : way) {
            known[up] = 1;
            lowest_m_[up] = lowest_m_[c];
        }
    }
    const CraterLayer& holes = atlas.craters;
    crater_places_ = std::make_shared<std::vector<KnownPlace>>(holes.size());
    std::vector<std::vector<uint32_t>> reaches(holes.size() > 0 ? n : 0);
    for (std::size_t k = 0; k < holes.size(); ++k) {
        const double lat = holes.latitude_deg[k] * kPi / 180.0;
        const double lng = holes.longitude_deg[k] * kPi / 180.0;
        const Vec3 middle{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
        crater_at_.push_back({middle.x, middle.y, middle.z});
        const double reach = reach_km(hole(k)) + 1.2 * spacing_km_;
        std::vector<uint32_t> row{holes.cell[k]};
        reaches[holes.cell[k]].push_back(static_cast<uint32_t>(k));
        for (std::size_t i = 0; i < row.size(); ++i) {
            for (const uint32_t c : around_[row[i]]) {
                if (c == kNoCell || (!reaches[c].empty() && reaches[c].back() == k) ||
                    radius * length(vec(center_[c]) - middle) > reach)
                    continue;
                reaches[c].push_back(static_cast<uint32_t>(k));
                row.push_back(c);
            }
        }
    }
    first_crater_.assign(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!reaches.empty()) {
            std::stable_sort(reaches[i].begin(), reaches[i].end(), [&](uint32_t a, uint32_t b) {
                return holes.age_myr[a] > holes.age_myr[b];
            });
            crater_.insert(crater_.end(), reaches[i].begin(), reaches[i].end());
        }
        first_crater_[i + 1] = static_cast<uint32_t>(crater_.size());
    }
}

static uint64_t next_id() {
    static std::atomic<uint64_t> made{0};
    return ++made;
}

void Terrain::rivers_changed() {
    id_ = next_id();
}

Terrain::CraterPlace Terrain::crater_place(uint32_t k) const {
    constexpr double kNone = -std::numeric_limits<double>::infinity();
    KnownPlace& known = (*crater_places_)[k];
    // Threads that come at once all work out the same.
    CraterPlace out{known.land_m.load(std::memory_order_acquire), 0.0};
    if (!std::isnan(out.land_m)) {
        out.water_m = known.water_m.load(std::memory_order_relaxed);
        return out;
    }
    const CraterLayer& all = atlas_->craters;
    const Vec3 middle{crater_at_[k][0], crater_at_[k][1], crater_at_[k][2]};
    const Hole size = hole(k);
    const auto left = static_cast<double>(all.left[k]);
    const uint32_t cell = all.cell[k];
    if (size.across_km >= kSteersRivers * spacing_km_ ||
        atlas_->physical.surface[cell] == static_cast<uint8_t>(Surface::ocean)) {
        // Cells know the height and water of the former, and the sea hides the hills around
        // the latter.
        out = {smooth_land(middle, cell), static_cast<double>(all.water_m[k])};
    } else {
        // It fell on the land that wider valleys and the larger craters had made.
        const std::vector<StreamLevel>& levels = streams_->levels();
        std::size_t wider = 0;
        while (wider < levels.size() && kStreamsInCrater * levels[wider].apart_km > size.across_km)
            ++wider;
        const Vec3 east = normalized(cross({0.0, 0.0, 1.0}, middle));
        const Vec3 north = cross(middle, east);
        constexpr std::size_t kLooks = 16;
        std::array<double, kLooks> rim{};
        for (std::size_t q = 0; q < kLooks; ++q) {
            const double turn = 2.0 * kPi * static_cast<double>(q) / kLooks;
            const Vec3 side = east * std::cos(turn) + north * std::sin(turn);
            const Vec3 at =
                normalized(middle + side * (0.5 * size.across_km / atlas_->spec.planet.radius_km));
            rim[q] = shape(at, size.across_km / 8.0, cell, wider, true, k).ground.elevation_m;
        }
        std::sort(rim.begin(), rim.end());
        // The middle one: a narrow gorge counts little.
        out.land_m = rim[kLooks / 2];
        // Water spills over the lowest place of the rim.
        const double level = levels_out(left, 1.0);
        out.water_m = std::min(static_cast<double>(all.water_m[k]),
                               (rim[0] - out.land_m) * (1.0 - level) + left * size.rim_m);
        if (out.water_m <=
            std::max(static_cast<double>(all.mud_m[k]), left * (size.rim_m - size.depth_m)))
            out.water_m = kNone;
    }
    known.water_m.store(out.water_m, std::memory_order_relaxed);
    known.land_m.store(out.land_m, std::memory_order_release);
    return out;
}

Hole Terrain::hole(std::size_t k) const {
    const CraterLayer& c = atlas_->craters;
    return {static_cast<double>(c.across_km[k]), static_cast<double>(c.depth_m[k]),
            static_cast<double>(c.rim_m[k])};
}

double Terrain::smooth_land(const Vec3& point, uint32_t cell) const {
    double weight = 0.0, height = 0.0;
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        weight += t * t * t;
        height += t * t * t * (static_cast<double>(ground_m_[c]) + dot(vec(slope_[c]), step));
    }
    return height / weight;
}

Terrain::Pit Terrain::pit_at(const Vec3& point, double spacing_km, uint32_t cell, double from_km,
                             double to_km, bool faded, uint32_t before_crater) const {
    const CraterLayer& all = atlas_->craters;
    const double radius = atlas_->spec.planet.radius_km;
    const double gravity = atlas_->spec.planet.surface_gravity_ms2;
    Pit out;
    // The oldest first: each digs into what the ones before it left.
    for (uint32_t i = first_crater_[cell]; i < first_crater_[cell + 1]; ++i) {
        const uint32_t k = crater_[i];
        const Hole size = hole(k);
        if (size.across_km < from_km || size.across_km >= to_km)
            continue;
        // (Smaller ones count little for the land on which another fell.)
        if (before_crater != kNowhere &&
            (size.across_km <= static_cast<double>(all.across_km[before_crater]) ||
             all.age_myr[k] <= all.age_myr[before_crater]))
            continue;
        const double shown =
            faded ? std::clamp(size.across_km / (2.0 * spacing_km) - 1.0, 0.0, 1.0) : 1.0;
        if (shown <= 0.0)
            continue;
        const Vec3 off = point - Vec3{crater_at_[k][0], crater_at_[k][1], crater_at_[k][2]};
        double away_km = radius * length(off);
        if (away_km > 1.1 * reach_km(size))
            continue;
        // Rims are not quite round, as rock breaks along old cracks.
        double uneven = 0.0;
        for (uint64_t o = 0; o < 3; ++o) {
            const double wave = size.across_km / static_cast<double>(2U << o);
            if (wave > 2.0 * spacing_km)
                uneven += octave_noise(atlas_->spec.seed, Stage::crater_shape, o,
                                       point * (radius / wave)) /
                          static_cast<double>(1U << o);
        }
        away_km *= 1.0 + kUnevenRim * uneven;
        const double x = 2.0 * away_km / size.across_km;
        const double left = static_cast<double>(all.left[k]);
        // The hills in its middle are broken rock, higher here and lower there.
        double broken = 0.0;
        for (uint64_t o = 3; o < 6 && x < 0.8; ++o) {
            const double wave = size.across_km / static_cast<double>(1U << o);
            if (wave > 2.0 * spacing_km)
                broken += octave_noise(atlas_->spec.seed, Stage::crater_shape, o,
                                       point * (radius / wave)) /
                          static_cast<double>(1U << (o - 3));
        }
        const double hills = std::max(0.0, 1.0 + kUnevenHills * broken);
        const Lift lift = lift_of(size, away_km, gravity, hills);
        double height = left * lift.height_m;
        Vec3 slope = normalized(off) * (left * lift.rise_m_km * radius);
        const auto mud = static_cast<double>(all.mud_m[k]);
        if (x < 1.0 && height < mud) {
            height = mud;
            slope = {};
        }
        const double level = shown * levels_out(left, x);
        const CraterPlace place = crater_place(k);
        out.height_m = out.height_m * (1.0 - level) + shown * height;
        out.slope = out.slope * (1.0 - level) + slope * shown;
        out.land_m = out.land_m * (1.0 - level) + place.land_m * level;
        out.level = 1.0 - (1.0 - out.level) * (1.0 - level);
        out.buried = std::max(out.buried, shown * std::sqrt(left) / std::max(1.0, x * x * x));
        if (x < 1.0 && shown >= 1.0) {
            out.inside = true;
            out.by_cells = size.across_km >= kSteersRivers * spacing_km_;
            out.in_sea =
                atlas_->physical.surface[all.cell[k]] == static_cast<uint8_t>(Surface::ocean);
            out.water_m = place.land_m + place.water_m;
            // Without a lake streams end at the lowest place.
            out.ends_m =
                place.land_m + std::max({left * (size.rim_m - size.depth_m), mud, place.water_m});
        }
    }
    return out;
}

GroundPoint Terrain::at(double latitude_deg, double longitude_deg, double spacing_km,
                        uint32_t near_cell) const {
    const double lat = latitude_deg * kPi / 180.0, lng = longitude_deg * kPi / 180.0;
    return at_direction(std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat),
                        spacing_km, near_cell);
}

uint32_t Terrain::nearest_cell(double x, double y, double z, uint32_t near_cell) const {
    const Vec3 point{x, y, z};
    // Walk to the nearest centre, always to the closest neighbour.
    uint32_t cell = near_cell;
    double best = dot(point, vec(center_[cell]));
    for (bool moved = true; moved;) {
        moved = false;
        for (const uint32_t c : around_[cell]) {
            if (c != kNoCell && dot(point, vec(center_[c])) > best) {
                best = dot(point, vec(center_[c]));
                cell = c;
                moved = true;
                break;
            }
        }
    }
    return cell;
}

double Terrain::blend(double x, double y, double z, uint32_t cell,
                      const std::vector<float>& per_cell) const {
    double weight = 0.0, sum = 0.0;
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = Vec3{x, y, z} - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        weight += t * t;
        sum += t * t * static_cast<double>(per_cell[c]);
    }
    return weight > 0.0 ? sum / weight : static_cast<double>(per_cell[cell]);
}

GroundPoint Terrain::at_direction(double x, double y, double z, double spacing_km,
                                  uint32_t near_cell) const {
    return shape({x, y, z}, spacing_km, near_cell, streams_->levels().size(), false).ground;
}

GroundPoint Terrain::without_streams(const Vec3& point, double spacing_km, uint32_t near_cell,
                                     bool filled) const {
    return shape(point, spacing_km, near_cell, 0, false, 0xffffffffU, filled).ground;
}

struct Terrain::Bent {
    Vec3 at;
    std::array<Vec3, 3> grows{};  // how fast x, y and z of `at` change along the planet

    // How much longer a short step is on the map than on the planet, and which way on the
    // planet leads straight along `to` on the map.
    Vec3 step(const Vec3& to, const Vec3& up) const {
        const Vec3 all = grows[0] * to.x + grows[1] * to.y + grows[2] * to.z;
        return all - up * dot(all, up);
    }
};

Terrain::Bent Terrain::bent(const Vec3& point, double spacing_km, uint32_t near_cell) const {
    const double radius = atlas_->spec.planet.radius_km;
    const uint64_t seed = atlas_->spec.seed;
    Bent here;
    here.at = point;
    here.grows = {Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};
    double wave = 0.8 * spacing_km_;
    // How wide the rivers around are, and how fast that changes along the planet.
    double weight = 0.0, width_km = 0.0;
    Vec3 weight_grows, width_grows;
    for (const uint32_t c : around_[near_cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        const double wide =
            carries(c) ? river_width_km(static_cast<double>(atlas_->physical.discharge_m3s[c]))
                       : 0.0;
        const Vec3 grows = step * (-4.0 * t / (reach * reach));
        weight += t * t;
        width_km += t * t * wide;
        weight_grows = weight_grows + grows;
        width_grows = width_grows + grows * wide;
    }
    width_km /= weight;
    width_grows = (width_grows - weight_grows * width_km) * (1.0 / weight);
    // Each size of bend bends the map that the larger ones have bent. No size is strong enough
    // to fold the map over itself, and so neither are all of them together.
    for (uint64_t o = 0; o < 7 && wave > 4.0 * spacing_km; ++o) {
        const Vec3 q = here.at * (radius / wave);
        const std::array<Vec3, 3> before = here.grows;
        std::array<double, 3> moved{};
        const double wide = kBendWidths * width_km / wave;
        const double strong = kRiversBend / (1.0 + wide * wide);
        const Vec3 strong_grows =
            width_grows * (-2.0 * strong * wide / (1.0 + wide * wide) * kBendWidths / wave);
        for (uint64_t axis = 0; axis < 3; ++axis) {
            const NoiseSlope noise = octave_noise_slope(seed, Stage::river_course, 3 * o + axis, q);
            moved[axis] = noise.value * strong * wave / radius;
            here.grows[axis] = here.grows[axis] +
                               (before[0] * noise.slope.x + before[1] * noise.slope.y +
                                before[2] * noise.slope.z) *
                                   strong +
                               strong_grows * (noise.value * wave / radius);
        }
        here.at = here.at + Vec3{moved[0], moved[1], moved[2]};
        wave *= 0.5;
    }
    const Vec3 out = here.at - point;
    here.at = point + out - point * dot(out, point);  // along the ground
    return here;
}

bool Terrain::carries(uint32_t cell) const {
    return static_cast<double>(atlas_->physical.discharge_m3s[cell]) > kSmallestRiverM3s &&
           atlas_->physical.downstream[cell] != kNowhere;
}

bool Terrain::last(uint32_t cell) const {
    const PhysicalLayer& p = atlas_->physical;
    const uint32_t to = p.downstream[cell];
    return p.surface[to] == static_cast<uint8_t>(Surface::ocean) || p.downstream[to] == kNowhere;
}

Course Terrain::main_course(uint32_t c, double come) const {
    const PhysicalLayer& p = atlas_->physical;
    const uint32_t from = largest_[c], to = p.downstream[c];
    const bool mouth = last(c);
    const Vec3 middle = vec(center_[c]);
    const auto through = [&](const auto& of) {
        const double here = of(c);
        return std::array<double, 3>{from == kNoCell ? here : 0.5 * (of(from) + here), here,
                                     mouth ? 0.0 : 0.5 * (of(to) + here)};
    };
    const auto column = [&](const std::vector<float>& values) {
        return through([&](uint32_t i) { return static_cast<double>(values[i]); });
    };
    Course out;
    const Vec3 a = from == kNoCell ? middle : (vec(center_[from]) + middle) * 0.5;
    const Vec3 b = mouth ? vec(center_[to]) : (vec(center_[to]) + middle) * 0.5;
    // (From a spring it runs straight, as it comes from nowhere.)
    const Vec3 over = from == kNoCell ? (a + b) * 0.5 : middle;
    out.way = {a, (a + over * 2.0) * (1.0 / 3.0), (b + over * 2.0) * (1.0 / 3.0), b};
    out.level = {from == kNoCell ? level_of(c) : leaves_at_m(from), level_of(c),
                 mouth ? 0.0 : leaves_at_m(c)};
    if (mouth && p.surface[to] != static_cast<uint8_t>(Surface::ocean))
        out.level[2] = level_of(to);
    out.gorge = column(p.gorge_depth_m);
    out.side = column(p.gorge_side_km);
    out.keeps_up = column(keeps_up_);
    out.trough = column(p.trough_depth_m);
    out.form = through([&](uint32_t i) { return trough_form(static_cast<Rock>(p.rock[i])); });
    out.bed = column(p.trough_bed_m);
    out.floor = through([&](uint32_t i) { return floor_widths(i); });
    out.spring = from == kNoCell;
    if (mouth) {
        out.floor[2] = out.floor[1];
        out.form[2] = out.form[1];
        out.trough[2] = out.trough[1];  // as wide as before, while its bed rises to a sill
    }
    out.winds = through([&](uint32_t i) { return winds(i); });
    // Before the deltas are made no cell has an end of its river.
    if (!p.river_ends.empty()) {
        out.ends = static_cast<double>(p.river_ends[c]);
        out.meets = static_cast<double>(p.river_meets_m[c]);
        out.on = p.through_lake[c] != 0;
    }
    out.beyond = mouth ? 0.0 : static_cast<double>(p.trough_water_m[c]);
    out.flow_a = from == kNoCell ? kSmallestRiverM3s : static_cast<double>(p.discharge_m3s[from]);
    out.flow_b = static_cast<double>(p.discharge_m3s[c]);
    out.stops = mouth || out.ends < 1.0;
    out.measure(come, atlas_->spec.planet.radius_km);
    return out;
}

bool Terrain::drowned(uint32_t cell) const {
    const PhysicalLayer& p = atlas_->physical;
    return !p.drowned_to.empty() && p.drowned_to[cell] != kNowhere;
}

Course Terrain::drowned_course(uint32_t c) const {
    const PhysicalLayer& p = atlas_->physical;
    Course out;
    const Vec3 a = vec(center_[c]), b = vec(center_[p.drowned_to[c]]);
    out.way = {a, (a * 2.0 + b) * (1.0 / 3.0), (a + b * 2.0) * (1.0 / 3.0), b};
    const double form = trough_form(static_cast<Rock>(p.rock[c])), floor = floor_widths(c);
    out.form = {form, form, form};
    out.floor = {floor, floor, floor};
    out.flow_a = out.flow_b = static_cast<double>(p.drowned_m3s[c]);
    out.ends = 0.0;
    out.stops = true;
    out.measure(0.0, atlas_->spec.planet.radius_km);
    return out;
}

double Terrain::level_of(uint32_t cell) const {
    return std::max(0.0, static_cast<double>(atlas_->physical.water_level_m[cell]));
}

double Terrain::leaves_at_m(uint32_t cell) const {
    const PhysicalLayer& p = atlas_->physical;
    // A lake stands level as far as it reaches, and its river falls from there on.
    if (can_flood_[cell] == 0 && p.water_level_m[cell] > p.elevation_m[cell])
        return level_of(cell);
    return 0.5 * (level_of(cell) + level_of(p.downstream[cell]));
}

double Terrain::floor_widths(uint32_t cell) const {
    // Bigger rivers have wider floors; steep land leaves them no room.
    return kFloorWidths / (static_cast<double>(roughness_m_[cell]) + kFloorHillsM);
}

double Terrain::winds(uint32_t cell) const {
    const PhysicalLayer& p = atlas_->physical;
    const uint32_t to = p.downstream[cell];
    if (meanders_->empty() || !carries(cell))
        return 0.0;
    const auto flow = static_cast<double>(p.discharge_m3s[cell]);
    double room_km =
        std::min(floor_widths(cell) * river_width_km(flow), kWidestFloor * spacing_km_);
    if (largest_[cell] != kNoCell) {
        // Where the valley turns sharply, the bends on both sides of the turn share its inside.
        const Vec3 in = vec(center_[largest_[cell]]) - vec(center_[cell]);
        const Vec3 on = vec(center_[to]) - vec(center_[cell]);
        const double across = length(on - in);  // the curve of main_course, at its middle
        const double turns =
            0.25 * across * across * across / std::max(1.0e-12, length(cross(on - in, on + in)));
        room_km = std::min(room_km, 0.5 * turns * atlas_->spec.planet.radius_km);
    }
    const double room = room_km / river_width_km(flow);
    const double run_m =
        1000.0 * atlas_->spec.planet.radius_km * length(vec(center_[to]) - vec(center_[cell]));
    const double fall = std::max(0.0, level_of(cell) - level_of(to)) / run_m;
    const double rain = static_cast<double>(p.precipitation_mm[cell]);
    const double cover =
        atlas_->spec.life.land_plants_myr_ago > 0.0 && p.warmest_month_c[cell] > 5.0F
            ? rain / (rain + kSoilRainMm)
            : 0.0;
    const double steep = fall / (kBraidSlope * std::pow(kBankfull * flow, -0.44) *
                                 (1.0 + (kRootsHold - 1.0) * cover));
    return std::min(1.0, room / kMeanderReach) / (1.0 + steep * steep);
}

const Terrain::Courses& Terrain::courses(uint32_t c) const {
    thread_local std::vector<Courses> kept(256);
    Courses& out = kept[c % kept.size()];
    if (out.planet == id_ && out.cell == c)
        return out;
    const PhysicalLayer& p = atlas_->physical;
    const double radius = atlas_->spec.planet.radius_km;
    out.planet = id_;
    out.cell = c;
    out.side_count = 0;
    const auto start = [&](uint32_t i) {
        return largest_[i] != kNoCell
                   ? come_[largest_[i]]
                   : kMeanderLength * random_unit(atlas_->spec.seed, Stage::meanders, 1, p.cell[i]);
    };
    Course& main = out.main;
    if (drowned(c)) {
        main = drowned_course(c);
        return out;
    }
    main = main_course(c, start(c));
    for (const uint32_t from : around_[c]) {
        if (from == kNoCell || from == c || from == largest_[c] || p.downstream[from] != c ||
            !carries(from))
            continue;
        // A lesser one takes the short way to it and meets it a little downstream, at the
        // outside of a bend if there is one: the river moves towards it there.
        Course& side = out.sides[out.side_count++];
        side = Course{};
        side.from = from;
        if (!p.side_ends.empty()) {
            side.ends = static_cast<double>(p.side_ends[from]);
            side.meets = static_cast<double>(p.side_meets_m[from]);
        }
        const Vec3 a = (vec(center_[from]) + vec(center_[c])) * 0.5;
        double least = 1.0e9, t = 0.0;
        for (int k = 1; k < kRiverPieces; ++k) {
            const double here_t = static_cast<double>(k) / kRiverPieces;
            const Vec3 gap = a - main.at(here_t);
            if (dot(gap, gap) < least) {
                least = dot(gap, gap);
                t = here_t + 0.12;
            }
        }
        t = std::min(t, 1.0);
        const Vec3 down = normalized(main.ahead(t)), up = normalized(main.at(t));
        const Vec3 left = normalized(cross(up, down));
        const double width = river_width_km(main.even_flow(t));
        Vec3 b = main.at(t);
        const double wound = main.wound(t);
        if (wound > 0.0) {
            const double here = main.widths(t);
            const Meanders::Offset tip =
                meanders_->bend(here, wound, dot(a - b, left) > 0.0 ? 1.0 : -1.0);
            b = b + (down * (tip.s - here) + left * tip.d) * (width / radius);
        }
        const double reach = length(b - a) / 3.0;
        const Vec3 straight = normalized(b - a);
        const Vec3 begins = normalized(vec(center_[c]) - vec(center_[from]));
        side.way = {a, a + begins * reach, b - normalized(straight + down) * reach, b};
        const auto flow = static_cast<double>(p.discharge_m3s[from]);
        main.joins[main.joining++] = {t, flow};
        const auto down_to = [&](const auto& of, const std::array<double, 3>& there) {
            const double first = 0.5 * (of(from) + of(c));
            const double last = Course::between(there, t);
            return std::array<double, 3>{first, 0.5 * (first + last), last};
        };
        // Less ice carves less, and a lesser trough ends high on the wall of the main one.
        const auto hangs = [&](const std::vector<float>& values) {
            const auto own = static_cast<double>(values[from]);
            const double first = 0.5 * (own + static_cast<double>(values[c]));
            const double last = std::min(first, own);
            return std::array<double, 3>{first, 0.5 * (first + last), last};
        };
        const auto of = [&](const std::vector<float>& values) {
            return [&values](uint32_t i) { return static_cast<double>(values[i]); };
        };
        side.level[0] = leaves_at_m(from);
        side.level[2] = main.level_m(t);
        side.level[1] = 0.5 * (side.level[0] + side.level[2]);
        side.gorge = down_to(of(p.gorge_depth_m), main.gorge);
        side.side = down_to(of(p.gorge_side_km), main.side);
        side.keeps_up = down_to(of(keeps_up_), main.keeps_up);
        side.trough = hangs(p.trough_depth_m);
        side.form = down_to([&](uint32_t i) { return trough_form(static_cast<Rock>(p.rock[i])); },
                            main.form);
        side.bed = hangs(p.trough_bed_m);
        side.floor = down_to([&](uint32_t i) { return floor_widths(i); }, main.floor);
        const double bends = 0.5 * (winds(from) + winds(c));
        side.winds = {bends, bends, bends};
        side.beyond = std::max(main.beyond, highest_bed(main.level, main.gorge, main.bed, t));
        side.flow_a = side.flow_b = flow;
        side.stops = true;
        side.measure(come_[from], radius);
    }
    return out;
}

Vec3 Terrain::river_course(uint32_t cell, uint32_t from, double along) const {
    const PhysicalLayer& p = atlas_->physical;
    const Vec3 middle = vec(center_[cell]);
    const uint32_t to = p.downstream[cell];
    const bool mouth = last(cell);
    const Vec3 a = from == kNowhere ? middle : (vec(center_[from]) + middle) * 0.5;
    const Vec3 b = mouth ? vec(center_[to]) : (vec(center_[to]) + middle) * 0.5;
    const Vec3 over = from == kNowhere ? (a + b) * 0.5 : middle;
    const double left = 1.0 - along;
    return a * (left * left) + over * (2.0 * along * left) + b * (along * along);
}

Vec3 Terrain::side_course(uint32_t from, double along) const {
    const Courses& all = courses(atlas_->physical.downstream[from]);
    for (std::size_t k = 0; k < all.side_count; ++k)
        if (all.sides[k].from == from)
            return all.sides[k].at(along);
    throw WorldGenError("no lesser river comes from this cell");
}

Vec3 Terrain::on_course_map(const Vec3& point, double spacing_km) const {
    const double degrees = 180.0 / kPi;
    return bent(point, spacing_km,
                nearest_cell(point.x, point.y, point.z,
                             static_cast<uint32_t>(atlas_->index_at(
                                 std::asin(std::clamp(point.z, -1.0, 1.0)) * degrees,
                                 std::atan2(point.y, point.x) * degrees))))
        .at;
}

Vec3 Terrain::off_course_map(const Vec3& place, double spacing_km) const {
    const double radius = atlas_->spec.planet.radius_km;
    const Vec3 up = normalized(place);
    const Vec3 side =
        normalized(cross(up, std::abs(up.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}));
    const Vec3 other = cross(up, side);
    Vec3 best = up;
    const double degrees = 180.0 / kPi;
    auto cell = static_cast<uint32_t>(
        atlas_->index_at(std::asin(up.z) * degrees, std::atan2(up.y, up.x) * degrees));
    // Mostly a few steps do: each goes on by as much as the last one missed.
    for (int k = 0; k < 8; ++k) {
        cell = nearest_cell(best.x, best.y, best.z, cell);
        const Vec3 miss = bent(best, spacing_km, cell).at - place;
        const Vec3 level = miss - up * dot(miss, up);
        if (length(level) * radius < 0.05 * spacing_km)
            return best;
        best = normalized(best - level);
    }
    best = up;
    // But the map can fold over itself in a sharp bend, where they go astray. Then this looks at
    // a square of points, and at ever smaller ones around the best.
    for (double wide = 0.25 * spacing_km_ / radius;; wide *= 0.4) {
        constexpr int kHalf = 3;
        const Vec3 middle = best;
        double least = 1.0e9;
        for (int b = -kHalf; b <= kHalf; ++b) {
            for (int a = -kHalf; a <= kHalf; ++a) {
                const Vec3 point =
                    normalized(middle + side * (wide * a / kHalf) + other * (wide * b / kHalf));
                cell = nearest_cell(point.x, point.y, point.z, cell);
                const Vec3 straight = bent(point, spacing_km, cell).at - place;
                const double far = length(straight - up * dot(straight, up));
                if (far < least) {
                    least = far;
                    best = point;
                }
            }
        }
        if (wide * radius < 0.1 * spacing_km)
            return best;
    }
}

Terrain::Built Terrain::built(const Vec3& point, const Bent& map, uint32_t cell) const {
    const Vec3& place = map.at;
    const DeltaLayer& d = atlas_->deltas;
    const double radius = atlas_->spec.planet.radius_km;
    Built out;
    for (uint32_t k = first_delta_[cell]; k < first_delta_[cell + 1]; ++k) {
        const uint32_t i = delta_[k];
        const auto across = [&](const std::array<double, 3>& axis) {
            return radius * ((place.x - flats_[i].origin[0]) * axis[0] +
                             (place.y - flats_[i].origin[1]) * axis[1] +
                             (place.z - flats_[i].origin[2]) * axis[2]);
        };
        const double x = across(flats_[i].ahead), y = across(flats_[i].left);
        const auto grain = static_cast<double>(d.spacing_km[i]);
        const auto base_m = static_cast<double>(d.water_level_m[i]);
        const double u = x / grain - d.left[i], v = y / grain - d.bottom[i];
        if (u < -1.5 || v < -1.5 || u > d.wide[i] + 0.5 || v > d.tall[i] + 0.5)
            continue;
        const int a = static_cast<int>(std::lround(u)), b = static_cast<int>(std::lround(v));
        // Smooth weights over three cells by three.
        const auto weights = [](double t) {
            return std::array<double, 3>{0.5 * (0.5 - t) * (0.5 - t), 0.75 - t * t,
                                         0.5 * (0.5 + t) * (0.5 + t)};
        };
        const std::array<double, 3> wx = weights(u - a), wy = weights(v - b);
        double share = 0.0, height = 0.0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (a + dx < 0 || b + dy < 0 || a + dx >= d.wide[i] || b + dy >= d.tall[i])
                    continue;
                const double h = static_cast<double>(
                    d.height_m[d.first_ground[i] +
                               static_cast<std::size_t>((b + dy) * d.wide[i] + a + dx)]);
                if (h > 0.0) {
                    const double w =
                        wx[static_cast<std::size_t>(dx + 1)] * wy[static_cast<std::size_t>(dy + 1)];
                    share += w;
                    height += w * h;
                }
            }
        }
        if (share > out.share) {
            out.share = share;
            out.height_m = base_m + height / share;
            out.shore_km = (share - kDeltaShows) * grain;
        }
        if (a < 0 || b < 0 || a >= d.wide[i] || b >= d.tall[i])
            continue;
        const std::size_t spot = d.first_ground[i] + static_cast<std::size_t>(b * d.wide[i] + a);
        for (uint32_t e = first_channel_[spot]; e < first_channel_[spot + 1]; ++e) {
            const uint32_t c = channel_[e];
            const auto x0 = static_cast<double>(d.from_x_km[c]),
                       y0 = static_cast<double>(d.from_y_km[c]);
            const double dx = static_cast<double>(d.to_x_km[c]) - x0;
            const double dy = static_cast<double>(d.to_y_km[c]) - y0;
            const double t = std::clamp(
                ((x - x0) * dx + (y - y0) * dy) / std::max(1.0e-12, dx * dx + dy * dy), 0.0, 1.0);
            const double off_x = x - x0 - t * dx, off_y = y - y0 - t * dy;
            const auto part = [&](std::size_t axis) {
                return (off_x * flats_[i].ahead[axis] + off_y * flats_[i].left[axis]) / radius;
            };
            const Vec3 off{part(0), part(1), part(2)};
            // As far as it is on the planet, where the map stretches or narrows the land.
            const double on_map = length(off);
            const Vec3 away = map.step(off * (1.0 / std::max(1.0e-12, on_map)), point);
            const double stretch = std::max(0.3, length(away));
            const double far = radius * on_map / stretch;
            const auto flow = static_cast<double>(d.flow_m3s[c]);
            const double width = river_width_km(flow);
            if (far - 0.5 * width < out.distance_km - 0.5 * out.width_km) {
                out.distance_km = far;
                out.beside = away * (on_map / (stretch * stretch));
                out.width_km = width;
                out.flow_m3s = flow;
                if (out.share <= 0.0)
                    out.height_m = base_m;
                out.level_m = base_m + static_cast<double>(d.from_level_m[c]) * (1.0 - t) +
                              static_cast<double>(d.to_level_m[c]) * t;
                out.cell = d.cell[i];
            }
        }
    }
    return out;
}

Terrain::Shaped Terrain::shape(const Vec3& point, double spacing_km, uint32_t near_cell,
                               std::size_t stream_levels, bool for_points, uint32_t before_crater,
                               bool filled) const {
    Shaped shaped;
    GroundPoint& out = shaped.ground;
    const uint32_t cell = nearest_cell(point.x, point.y, point.z, near_cell);
    out.cell = cell;

    // Each cell carries its own height and slope; close to a centre that cell
    // counts most. The result has no steps, no kinks and no flat hexagons.
    const PhysicalLayer& p = atlas_->physical;
    double weight = 0.0, height = 0.0, rough = 0.0, open = 0.0, lowest = 0.0;
    double layered = 0.0, runoff = 0.0, warmth = 0.0, summer = 0.0, rain = 0.0, lake = 0.0,
           lake_level = 0.0, lake_deep = 0.0, ice_m = 0.0, still_low = 0.0, old_shore = 0.0;
    Vec3 slope;      // metres per planet radius
    Vec3 ice_falls;  // the way down on the surface of the ice
    for (const uint32_t c : around_[cell]) {
        if (c == kNoCell)
            continue;
        const Vec3 step = point - vec(center_[c]);
        const double reach = static_cast<double>(reach_[c]);
        const double t = 1.0 - dot(step, step) / (reach * reach);
        if (t <= 0.0)
            continue;
        const double w = t * t * t;
        const auto ground = static_cast<double>(ground_m_[c]);
        weight += w;
        height += w * (ground + dot(vec(slope_[c]), step));
        slope = slope + vec(slope_[c]) * w;
        rough += w * static_cast<double>(roughness_m_[c]);
        open += w * can_flood_[c];
        layered += w * static_cast<double>(layered_[c]);
        lowest += w * static_cast<double>(lowest_m_[c]);
        // As it would be at sea level; the point's own height is added below.
        warmth +=
            w * (static_cast<double>(p.temperature_c[c]) + lapse_c_per_m_ * std::max(0.0, ground));
        summer += w * static_cast<double>(p.warmest_month_c[c] - p.temperature_c[c]);
        rain += w * static_cast<double>(p.precipitation_mm[c]);
        runoff += w * static_cast<double>(runoff_m3s_km2_[c]);
        ice_m += w * static_cast<double>(p.ice_age_ice_m[c]);
        still_low += w * static_cast<double>(p.still_low_m[c]);
        old_shore += w * static_cast<double>(p.old_shore_m[c]);
        if (for_points)
            ice_falls = ice_falls - vec(ice_slope_[c]) * w;
        if (can_flood_[c] == 0 && p.water_level_m[c] > p.elevation_m[c]) {
            lake += w;
            lake_level += w * static_cast<double>(p.water_level_m[c]);
            lake_deep += w * std::max(0.0, static_cast<double>(p.water_level_m[c]) - ground);
        }
    }
    height /= weight;
    const double land_m = height;  // without its hills
    slope = slope * (1.0 / weight);
    rough /= weight;
    open /= weight;
    lowest /= weight;
    out.precipitation_mm = rain / weight;
    out.near_sea = open;
    const double radius = atlas_->spec.planet.radius_km;
    const uint64_t seed = atlas_->spec.seed;

    // The nearest rivers. Each runs from the middle of one cell border to the
    // next, bent towards the centres; the noise adds the smaller bends.
    double valley = 0.0, bed_weight = 0.0, river_level = 0.0;
    double ended = 0.0;  // the share of valleys whose river has ended in still water before
    double wet = 0.0;    // and of those that run on through a lake
    double runs = 0.0;   // 1 on the floor of a valley whose river has not come to its end
    double gorge_cut = 0.0, late = 0.0, late_rise = 0.0, wall = 0.0;
    // Water that stands in a trough, how far up it reaches here, and how close by it is.
    struct Flood {
        double water, reaches, near;
    };
    std::vector<Flood> floods;
    double low_water = 0.0, trough_m = 1.0e9, trough_wide = 0.0;
    Vec3 gorge_slope, trough_slope;
    bool any = false;
    for (const uint32_t c : around_[cell])
        any = any || (c != kNoCell && (carries(c) || drowned(c)));
    const bool by_delta = first_delta_[cell] < first_delta_[cell + 1];
    double closest_km = 1.0e9;
    Vec3 beside_river;
    double oxbow_km = 0.0, oxbow_deep_m = 0.0;
    // Streams end where the rivers truly lie, however coarse the ground that they are laid over.
    const double bends_km = for_points ? 0.0 : spacing_km;
    Bent map;
    struct Nearest {
        double near = 1.0e9, distance_km = 0.0, width_km = 0.0, flow = 0.0, low_flow = 1.0;
    };
    Nearest on_land, in_lake;  // the latter past the place where it came to a lake
    if (any || by_delta)
        map = bent(point, bends_km, cell);
    const Vec3& here = map.at;
    if (any) {
        // Ice digs wider where the rock is weak.
        double wider = 0.0, patch = 0.5 * spacing_km_;
        for (uint64_t o = 0; o < 4 && patch > 4.0 * spacing_km; ++o) {
            wider += std::pow(0.7, static_cast<double>(o)) *
                     octave_noise(seed, Stage::weak_rock, 8 + o, point * (radius / patch));
            patch *= 0.5;
        }
        wider = std::exp(kUnevenTrough * wider);
        const auto follow = [&](uint32_t c, const Course& way) {
            const auto along = [&](const std::array<double, 3>& what, double t) {
                return Course::between(what, t);
            };
            // Seen from above: up and down do not count.
            const auto flat = [&](const Vec3& gap) { return gap - point * dot(gap, point); };
            double best_square = 1.0e9, best_t = 0.0;
            for (int k = 1; k <= kRiverPieces; ++k) {
                const Vec3& start = way.corners[static_cast<std::size_t>(k - 1)];
                const Vec3 line = way.corners[static_cast<std::size_t>(k)] - start;
                const double part = std::clamp(
                    dot(here - start, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
                const Vec3 gap = flat(here - (start + line * part));
                if (dot(gap, gap) < best_square) {
                    best_square = dot(gap, gap);
                    best_t = (k - 1 + part) / kRiverPieces;
                }
            }
            // From the corners to the smooth curve itself, or its bends would break there.
            for (int k = 0; k < 3; ++k) {
                const Vec3 ahead = way.ahead(best_t);
                best_t = std::clamp(best_t + dot(flat(here - way.at(best_t)), ahead) /
                                                 std::max(1e-18, dot(ahead, ahead)),
                                    0.0, 1.0);
            }
            const Vec3 gap = flat(here - way.at(best_t));
            const double distance = radius * length(gap);
            // The river itself winds from side to side of its valley floor.
            const double scale_km = river_width_km(way.even_flow(best_t));
            const double flow = way.flow(best_t);
            const double width = river_width_km(flow);
            // Ice gathers on the way down from a spring, so a trough has a head.
            const double gathered = way.spring ? smooth(best_t / kTroughHead) : 1.0;
            const double deep = gathered * along(way.trough, best_t);
            const double half_km = std::min(kWidestGorge * spacing_km_,
                                            deep / (2000.0 * along(way.form, best_t)) * wider) +
                                   1e-6;
            // Where ice has been, the bed can lie lower than farther down, under a lake or an
            // arm of the sea.
            const double depth = along(way.gorge, best_t);
            const double ground =
                along(way.level, best_t) - std::max(depth, gathered * along(way.bed, best_t));
            const bool ice = way.bed[0] + way.bed[1] + way.bed[2] > 0.0 || way.beyond > ground;
            const double water =
                ice ? std::max(
                          {ground, way.beyond, highest_bed(way.level, way.gorge, way.bed, best_t)})
                    : ground;
            // Past its end the valley goes on under the water, but no river.
            const bool past = best_t > way.ends || way.ends <= 0.0;
            const double level_m = way.level_m(best_t);
            const double falls = along(way.level, best_t) - level_m;
            const double low_m = way.ends < 1.0 ? std::max(water - falls, way.meets) : water;
            // Between the walls of a trough there is only so much room for its bends, on the floor
            // or on the water that stands there.
            double wound = way.wound(best_t);
            if (wound > 0.0 && deep > 0.0) {
                const double rim = along(way.level, best_t);
                const double stands = std::max(water, rim - gathered * along(way.bed, best_t));
                const double room_km =
                    half_km * std::sqrt(std::clamp(1.0 - (rim - stands) / deep, 0.0, 1.0));
                const double free = room_km / std::hypot(room_km, wound * kMeanderReach * scale_km);
                wound *= 1.0 + smooth(deep / kNotchM) * (free - 1.0);
            }
            const Vec3 ahead = normalized(flat(way.ahead(best_t)));
            const Vec3 left = cross(point, ahead);
            Vec3 outwards = gap;
            double in_oxbow = 0.0;
            // Its bends matter where it may be the nearest or show its banks.
            const double least_km = distance - wound * (kMeanderReach + 1.0) * scale_km;
            if (wound > 0.0 && least_km < 2.0 * closest_km &&
                (for_points || least_km < kBendsShowKm + kBendsShow * scale_km)) {
                const double come = way.widths(best_t);
                const double s = radius * dot(gap, ahead) / scale_km;
                const double d = radius * dot(gap, left) / scale_km;
                // (Past its ends the next cell's river goes on.)
                Meanders::Offset off;
                if (std::abs(s) < 0.01) {
                    off = meanders_->from_river(come, d, wound);
                    if (wound > 0.5 && std::abs(d) < kMeanderReach + 3.0)
                        in_oxbow =
                            scale_km * meanders_->in_oxbow(come, d, wound, spacing_km / scale_km);
                } else {
                    const Meanders::Offset end = meanders_->at(come, wound);
                    off = {s + come - end.s, d - end.d};
                }
                outwards = (ahead * off.s + left * off.d) * (scale_km / radius);
            }
            // The map of rivers is stretched here and there; their widths are not.
            const double on_map = length(outwards);
            Vec3 away = on_map > 0.0 ? map.step(outwards * (1.0 / on_map), point) : left;
            const double stretched = std::max(0.3, length(away));
            away = away * (1.0 / stretched);
            const double river_km = radius * on_map / stretched;
            const double floor_km =
                std::min(kWidestFloor * spacing_km_, scale_km * along(way.floor, best_t));
            double sides_km = std::min(0.27 * spacing_km_, 1.0 + 0.9 * std::pow(flow, 0.25));
            // A large glacier has worn away the gentle sides that the river had made.
            const double gone = deep * deep / (deep * deep + kWornSidesM * kWornSidesM);
            sides_km += gone * (std::min(sides_km, 0.5 * half_km) - sides_km) + floor_km;
            const double inside = 1.0 - smooth((distance - floor_km) / sides_km);
            const double out_km = std::max(0.0, river_km - 0.5 * width - kGorgeBankKm);
            const double shown = 1.0 - smooth(2.0 * out_km / (kWidestGorge * spacing_km_) - 1.0);
            if (inside > 0.0) {
                valley = std::max(valley, inside);
                ended += past && !way.on ? inside * inside : 0.0;
                wet += past && way.on ? inside * inside : 0.0;
                runs = std::max(runs, past ? 0.0 : inside);
                const double w = inside * inside;
                bed_weight += w;
                // Past the river's end the sea has drowned its valley, as deep as the river was.
                const double deep_m =
                    past && !way.on
                        ? (1.0 + river_depth_m(flow)) *
                              (way.ends > 0.0 ? smooth((best_t - way.ends) / kDrownsOver) : 1.0)
                        : 0.0;
                river_level += w * (level_m - deep_m);
                low_water += w * (level_m * (1.0 - shown) + low_m * shown);
            }
            // The river cut down at a steady pace while the walls wore back at theirs, so
            // the walls rise evenly from its banks to the rim.
            const double side_km =
                std::min(kWidestGorge * spacing_km_, along(way.side, best_t)) + 1e-6;
            const double cut = depth * (1.0 - out_km / side_km);
            if (cut > gorge_cut) {
                gorge_cut = cut;
                gorge_slope = out_km > 0.0 ? away * (depth / side_km * radius) : Vec3{};
            }
            if (deep > 0.0 && half_km > 0.5 * width) {
                // The trough: a parabola with a floor of rubble. Ice stood higher than the old
                // valley floor, so it has cut back the hills on either side as well.
                const double off = distance / half_km;
                const double rim = along(way.level, best_t);
                const double wall_m = rim - deep * (1.0 - off * off);
                const double floor_m = rim - gathered * along(way.bed, best_t);
                if (std::max(wall_m, floor_m) < trough_m) {
                    trough_m = std::max(wall_m, floor_m);
                    trough_slope = wall_m > floor_m
                                       ? normalized(gap) * (2.0 * deep * off / half_km * radius)
                                       : Vec3{};
                    trough_wide = half_km;
                }
            }
            // Lower ground beside the trough is flooded too, less and less farther away.
            const double stands = water - ground - 1.0;   // less is a river
            if (stands > 0.0 && half_km > 0.5 * width) {  // or the river itself fills it
                const double beyond_it = std::max(0.0, distance / half_km - 1.0);
                floods.push_back(
                    {water, water - kFloodFallsM * beyond_it * beyond_it,
                     std::min(1.0, stands / kFloodShowsM) * (1.0 - smooth(0.5 * beyond_it - 0.5))});
            }
            // Its streams follow it down. Each keeps up with the river where it runs steep
            // enough for its flow, so the less water it has, the higher it still is.
            if (shown * depth > late) {
                late = shown * depth;
                late_rise = along(way.keeps_up, best_t) * out_km;
                wall = depth / side_km;
            }
            if (in_oxbow > oxbow_km) {
                oxbow_km = in_oxbow;
                oxbow_deep_m = 4.0 * in_oxbow / scale_km * river_depth_m(flow);
            }
            double to_river_km = river_km;
            if (past && !way.on) {
                if (way.ends <= 0.0)
                    return;
                const Vec3 end = flat(here - way.at(way.ends));
                if (length(end) <= 0.0)
                    return;
                away = map.step(end * (1.0 / length(end)), point);
                const double wide = std::max(0.3, length(away));
                away = away * (1.0 / wide);
                to_river_km = radius * length(end) / wide;
            }
            if (to_river_km < closest_km) {
                closest_km = to_river_km;
                beside_river = away * (to_river_km / radius);
            }
            Nearest& to = past ? in_lake : on_land;
            const double near = river_nearness(to_river_km, width);
            if (near < to.near)
                to = {near, to_river_km, width, flow,
                      static_cast<double>(p.low_flow_m3s[c]) /
                          static_cast<double>(p.discharge_m3s[c])};
        };
        for (const uint32_t c : around_[cell]) {
            if (c == kNoCell || !(carries(c) || drowned(c)))
                continue;
            // A river stays within about half a cell of the centre, and its valley
            // within 0.4 of that.
            const Vec3 off = here - vec(center_[c]);
            if (dot(off, off) * radius * radius > 1.3 * spacing_km_ * spacing_km_)
                continue;
            const Courses& rivers = courses(c);
            follow(c, rivers.main);
            for (std::size_t k = 0; k < rivers.side_count; ++k)
                follow(c, rivers.sides[k]);
        }
        if (bed_weight > 0.0) {
            river_level /= bed_weight;
            low_water /= bed_weight;
            ended /= bed_weight;
            wet /= bed_weight;
            ended *= 1.0 - runs;
            wet *= 1.0 - runs;
        }
    }

    // Hills start at waves as wide as a cell, which the atlas cannot hold.
    double wavelength = 2.0 * spacing_km_;
    const double highest = kPart * rough / kNoiseSwing / hill_height(2.0 * spacing_km_);
    // Bending the pattern makes ridges branch and curve like real ones.
    const Vec3 bent =
        warped(seed, point * (radius / (3.0 * spacing_km_)), 0.1) * (3.0 * spacing_km_ / radius);
    // In steep country the detail is ridges and valleys, in flat country swells.
    const double steep = rough / (rough + 250.0);
    double detail = 0.0;
    double carry = 1.0;
    for (int o = 0; o < kMostOctaves; ++o) {
        wavelength *= 0.5;
        const double amplitude = highest * hill_height(0.5 * wavelength);
        // Waves fade in between four and two sample steps, so nothing pops.
        const double shown = std::clamp(wavelength / (2.0 * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        const double scale = radius / wavelength;
        const NoiseSlope noise =
            octave_noise_slope(seed, Stage::terrain_detail, static_cast<uint64_t>(o), bent * scale);
        const double v = noise.value;
        const double size = std::sqrt(v * v + 0.0025);
        const double crest = 1.0 - std::min(1.0, 2.0 * size);
        // Crests are for whole mountains. Small ground is lumpy, not creased.
        const double sharp = steep * smooth(wavelength / 4.0);
        const double shape = (1.0 - sharp) * v + sharp * (crest * crest - 0.37);
        const double change = (1.0 - sharp) - sharp * 4.0 * crest * v / size;
        const double soft = std::pow(std::min(1.0, wavelength), 0.35);
        const double strength = shown * amplitude * carry * soft;
        detail += strength * shape;
        if (wavelength > kSlopeOverKm)
            slope = slope + noise.slope * (strength * change * scale);
        // Small hills stand on the ridges; valley floors fill up and stay smooth.
        carry = std::pow(carry, 0.7) * std::clamp(0.85 + 1.5 * shape, 0.25, 1.4);
    }

    // The sides of a river valley fall towards the river, which turns the streams
    // to it. Near the water the ground is the river's own flat floor.
    height += detail;
    // A cell's height is the mean of its land, valleys included, so between the small
    // valleys the land stands higher by what they take. Low land has less to lose.
    const double taken = kValleysTake * rough;
    if (height > lowest)
        height += taken * -std::expm1((lowest - height) / taken);
    const double in_valley = valley;
    double under = 0.0;  // 1 well below the sea or a wide lake
    // Nor is ground by the sea lower than that where it is dry.
    if (open > 0.0) {
        const double floods_m = -4000.0 * (1.0 - open) * (1.0 - open);
        under = smooth((floods_m - height) / kDropOffM);
        height = height >= floods_m ? height + std::max(0.0, beach_m(height - floods_m) - height) *
                                                   smooth(open / kShoreShare)
                                    : std::max(height, kShoreFalls * (height - floods_m));
    }
    // A river ends where the sea floor begins to fall away. If it runs on instead, it has filled
    // the hollow that it came to.
    const double ends = filled && bed_weight > 0.0 ? ended + wet : 1.0;
    double in_water = under * ends;
    if (open > 0.0)
        valley *= 1.0 + ends * (std::clamp(1.0 + height / kDropOffM, 0.0, 1.0) - 1.0);
    // The same in a lake: its water has no valley floor of its own.
    double waterline = 0.0;
    if (lake > 0.0) {
        const double shore = 1.0 - lake / weight;
        lake_level /= lake;
        waterline = lake_level - 1500.0 * shore * shore;
        // On dry ground beside the lake its bed no longer counts, only its shore. That is no lower
        // than the water, or the water would stand there as well.
        under = std::max(under, smooth((waterline - height) / kDropOffM));
        in_water = std::max(in_water, smooth((waterline - height) / kDropOffM));
        if (height >= waterline) {
            const double deep = lake_deep / weight, over = height - waterline;
            height += deep * smooth(over / std::max(1.0, deep));
            height += std::max(0.0, lake_level + beach_m(over) - height) *
                      smooth(lake / weight / kShoreShare);
        } else {
            height = std::max(height, lake_level + kShoreFalls * (height - waterline));
        }
        valley *= std::clamp(1.0 + (height - waterline) / kDropOffM, 0.0, 1.0);
    }
    double drained_m = 0.0;  // how much lower the ground is for a valley
    if (valley > 0.0) {
        // What rivers brought has filled the hollows of their valleys, as far up as the land
        // around lies. Where that is under water, so is the valley.
        double floor_m = river_level + 1.0;
        if (height < floor_m)
            floor_m +=
                std::max(in_water, ended) * (std::min(floor_m, std::max(height, land_m)) - floor_m);
        drained_m = std::max(0.0, (height - floor_m) * valley);
        // What fills a deep hollow lies level some way out from the river before it falls away.
        height += (floor_m - height) * (height < floor_m ? valley * (2.0 - valley) : valley);
    }
    slope = slope * (1.0 - valley);
    // No river cuts below the water that it comes to.
    if (open > 0.0)
        gorge_cut = std::min(gorge_cut, std::max(0.0, height));
    height -= gorge_cut;
    slope = slope + gorge_slope;
    // No ground beside the water lies below it, or the water would stand there as well: hollows
    // that the hills leave are full of what came down. By the open coast they are bays.
    const double unfilled = height;
    // Nor is the floor of a wide lake filled where a trough leads into it.
    const double fills =
        (1.0 - open) *
        (lake > 0.0 ? std::clamp((unfilled - waterline) / kBanksGrowM, 0.0, 1.0) : 1.0);
    for (const Flood& f : floods) {
        if (unfilled < f.water + kDropOffM) {
            const double mud_m =
                f.water + kDropOffM * std::exp((unfilled - f.water) / kDropOffM - 1.0);
            height = std::max(height, unfilled + (mud_m - unfilled) * f.near * fills);
        }
    }
    // A river that runs over the floor of a trough, and not into water there, has filled it up to
    // its own level.
    if (trough_m < river_level + 1.0 && valley > 0.0 &&
        std::none_of(floods.begin(), floods.end(),
                     [&](const Flood& f) { return trough_m < f.reaches; }))
        trough_m += valley * (std::max(trough_m, std::min(height, river_level + 1.0)) - trough_m);
    const bool dug = trough_m < height;
    if (dug) {
        height = trough_m;
        slope = trough_slope;
    }
    river_level = low_water;
    // A delta's plain lies over the old sea floor, flat but for its channels.
    double delta_level = 0.0, plain = 0.0, laid = 0.0;
    bool on_delta = false;
    if (by_delta) {
        const Built delta = built(point, map, cell);
        plain = smooth((delta.share - kDeltaShows) / kDeltaShows);
        const double off_km = delta.distance_km - 0.5 * delta.width_km;
        out.near_sea *= 1.0 - plain * smooth(delta.shore_km / kDeltaBeachKm);
        // Its channels have built banks for themselves, through old bays as well.
        const double bank = 1.0 - smooth(off_km / std::max(1e-6, delta.width_km));
        const double low =
            delta.height_m + bank * std::max(0.0, delta.level_m + kDeltaBankM - delta.height_m);
        laid = std::max(plain, bank);
        if (height < low) {
            height += (low - height) * laid;
            slope = slope * (1.0 - laid);
        }
        // Over older land the channel has cut down to its level, with gentle sides.
        if (delta.flow_m3s > 0.0)
            height = std::min(height, delta.level_m + kDeltaBankM +
                                          30.0 * std::max(0.0, off_km - delta.width_km));
        if (delta.flow_m3s > 0.0 && delta.distance_km < closest_km) {
            closest_km = delta.distance_km;
            beside_river = delta.beside;
        }
        // It has buried the way that the river took through the lake before.
        if (plain > 0.5)
            in_lake = {};
        if (in_lake.near < on_land.near)
            on_land = in_lake;
        const double near = river_nearness(delta.distance_km, delta.width_km);
        if (delta.flow_m3s > 0.0 && near < on_land.near) {
            on_delta = true;
            delta_level = delta.level_m;
            on_land = {near, delta.distance_km, delta.width_km, delta.flow_m3s,
                       static_cast<double>(p.low_flow_m3s[delta.cell]) /
                           static_cast<double>(p.discharge_m3s[delta.cell])};
        }
    } else if (in_lake.near < on_land.near) {
        on_land = in_lake;
    }
    if (on_land.flow > 0.0) {
        out.river_distance_km = on_land.distance_km;
        out.river_width_km = on_land.width_km;
        out.river_discharge_m3s = on_land.flow;
        out.river_low_flow = on_land.low_flow;
    }

    shaped.streams.relief_m = kRidgeToValley * kPart * rough * (1.0 - laid);
    shaped.streams.late_m = std::max(0.0, late - gorge_cut) * (1.0 - laid);
    shaped.streams.late_rise_m = late_rise;
    // By a lake or the sea streams cut no deeper than down to its water.
    const auto cut_to = [&](double level_m, double by) {
        const double most = std::max(0.0, height - level_m);
        for (double* cut : {&shaped.streams.relief_m, &shaped.streams.late_m})
            *cut += (std::min(*cut, most) - *cut) * by;
    };
    if (lake > 0.0)
        cut_to(lake_level, smooth(lake / weight / kShoreShare));
    if (open > 0.0)
        cut_to(0.0, smooth(open / kShoreShare));
    if (dug) {
        shaped.streams.wall_m_km = length(trough_slope) / radius;
        shaped.streams.wall_km = trough_wide;
    } else if (gorge_cut > 0.0) {
        shaped.streams.wall_m_km = wall;
        shaped.streams.wall_km = late / wall;
    }
    shaped.streams.above_m = height - lowest;
    if (bed_weight > 0.0) {
        // Streams of its valley run to the river, those outside to the sea.
        double& above = shaped.streams.above_m;
        above +=
            smooth(kTurnsToRiver * in_valley) * (std::min(above, height - river_level) - above);
    }
    if (laid > 0.0) {
        double& above = shaped.streams.above_m;
        above -= laid * std::max(0.0, above);
    }
    for (const Flood& f : floods) {
        double& above = shaped.streams.above_m;
        above += f.near * (std::min(above, std::max(0.0, height - f.water)) - above);
    }
    // They end in the river as in each other.
    shaped.streams.by_delta = by_delta;
    if (closest_km < 1.0e9) {
        shaped.streams.by_stream = true;
        shaped.streams.stream = point - beside_river;
        shaped.streams.stream_km = closest_km;
    }
    // Small valleys, the widest first: each cuts the ground that the next ones see.
    const Streams::Ground ground = [this](const Vec3& at, std::size_t level, uint32_t near) {
        return shape(at, streams_->levels()[level].apart_km, near, level, true).streams;
    };
    const double as_laid = height;
    // Craters lie in the finished land, and only streams finer than themselves cut them anew.
    Pit pit;
    double craters_to = 1.0e9;
    const auto strike = [&](double from_km) {
        if (first_crater_[cell] == first_crater_[cell + 1] || from_km >= craters_to)
            return;
        const Pit one =
            pit_at(point, spacing_km, cell, from_km, craters_to, !for_points, before_crater);
        craters_to = from_km;
        // Deltas are younger than all of them.
        const double keep = 1.0 - laid;
        const double before = height;
        height += keep * (one.land_m - height * one.level + one.height_m);
        slope = slope * (1.0 - keep * one.level) + one.slope * keep;
        // A gorge has gone down through them, and ice through both.
        if (one.level > 0.0 && gorge_cut > 0.0) {
            height -= keep * one.level * gorge_cut;
            slope = slope + gorge_slope * (keep * one.level);
        }
        if (trough_m < height) {
            height = trough_m;
            slope = trough_slope;
        }
        shaped.streams.above_m += height - before;
        shaped.streams.relief_m *= 1.0 - keep * one.buried;
        shaped.streams.late_m *= 1.0 - keep * one.buried;
        if (one.inside && laid < 0.5) {
            pit = one;
            if (!one.by_cells)
                shaped.streams.above_m = height - one.ends_m;
        }
    };
    // The lake of a hollow: its level where the ground is within its shore.
    double pond_level = -1.0e9;
    double lip_m = -1.0e9;  // no stream cuts a lake open above this
    // Nor does any cut below the river, the lake or the sea that it runs to.
    double ends_m = -1.0e9;
    if (valley > 0.0)
        ends_m = river_level - kFarBelowM * (1.0 - smooth(valley / kShoreShare));
    if (open > 0.0)
        ends_m = std::max(ends_m, -kFarBelowM * (1.0 - smooth(open / kShoreShare)));
    if (lake > 0.0)
        ends_m =
            std::max(ends_m, lake_level - kFarBelowM * (1.0 - smooth(lake / weight / kShoreShare)));
    // How deep a fjord, a wide lake or the sea stands here: no bank of a small lake rises out of
    // it.
    double drowned_m = open > 0.0 ? under * std::max(0.0, -height) : 0.0;
    if (open > 0.0 && dug)
        drowned_m = std::max(drowned_m, -height);
    if (lake > 0.0)
        drowned_m = std::max(drowned_m, under * (lake_level - height));
    for (const Flood& f : floods)
        drowned_m = std::max(drowned_m, f.reaches - height);
    bool steps_done = false;
    for (std::size_t l = 0; l < stream_levels; ++l) {
        const StreamLevel& level = streams_->levels()[l];
        // The points of the next level need every level above them whole.
        const double shown =
            for_points ? 1.0 : std::clamp(level.apart_km / (kFade * spacing_km) - 1.0, 0.0, 1.0);
        if (shown <= 0.0)
            break;
        strike(kStreamsInCrater * level.apart_km);
        // Hard and soft layers make steps in the sides of the larger valleys, and the small
        // ones cut notches in those. The steps fade towards the water, so that it still
        // runs downhill.
        if (!steps_done && level.apart_km < kStepsOverKm) {
            steps_done = true;
            const double stepped =
                layered / weight * shown * smooth(shaped.streams.above_m / kRubbleM);
            if (stepped > 0.0) {
                const double bend = kLayersBendM * octave_noise(seed, Stage::strata, 0,
                                                                point * (radius / kLayersBendKm));
                const Stepped step = step_slope(layers_m_, height - bend);
                const double change = stepped * (step.height_m + bend - height);
                height += change;
                shaped.streams.above_m += change;
                slope = slope * (1.0 + stepped * (step.steeper - 1.0));
            }
        }
        const Vec3 place = streams_->bent(point, l, bends_km);
        for (const Pond& pond : streams_->ponds(point, l, cell, ground)) {
            Vec3 off = (place - pond.at) * (radius / pond.shore_km);
            if (length(off) >= kBanksEnd * (1.0 + kRaggedShore))
                continue;
            // Rock gives way along its own cracks and bands, in pieces of every size.
            double wave_km = pond.shore_km, swing = kRaggedShore;
            for (uint64_t o = 0; o < kShoreSizes && wave_km > 4.0 * bends_km; ++o) {
                const Vec3 q = point * (radius / wave_km);
                off = off + Vec3{octave_noise(seed, Stage::lakes, 3 * o + 1, q),
                                 octave_noise(seed, Stage::lakes, 3 * o + 2, q),
                                 octave_noise(seed, Stage::lakes, 3 * o + 3, q)} *
                                swing;
                wave_km *= 0.5;
                swing *= kRaggedFiner;
            }
            // Ice digs longest the way that it goes.
            const double ahead = dot(off, pond.along);
            const double across = length(off - pond.along * ahead);
            const double t =
                dot(pond.along, pond.along) > 0.0 ? std::hypot(ahead, kLong * across) : length(off);
            const double stands = shown * (1.0 - smooth(drowned_m / pond.depth_m));
            if (t >= kBanksEnd || stands <= 0.0)
                continue;
            if (t < 1.0)
                height -= stands * pond.dug_m * (1.0 - t * t);
            // Within, the ground is as uneven as it was but for the mud; towards the shore it rises
            // to the level of the water, and beyond stands a low bank of what the ice has left.
            const double least =
                t < 1.0 ? std::max(pond.floor_m, pond.level_m + 2.0 * pond.depth_m * (t * t - 1.0))
                        : pond.level_m + 0.5 * pond.depth_m * (std::min(t, kBankTop) - 1.0);
            const double holds = stands * (1.0 - smooth((t - kBankTop) / (kBanksEnd - kBankTop)));
            if (height < least) {
                height += holds * (least - height);
                slope = slope * (1.0 - holds);
            }
            const double over = height - pond.level_m;
            double& above = shaped.streams.above_m;
            above += (t < 1.0 ? 1.0 : holds) * (std::min(above, over) - above);
            // From the shore on, its way out cuts ever deeper.
            lip_m =
                std::max(lip_m, pond.level_m - kLipFalls * pond.depth_m * std::max(0.0, t - 1.0));
            if (t < 1.0 && over < (stands - 1.0) * pond.depth_m)
                pond_level = std::max(pond_level, pond.level_m);
        }
        double inside = 0.0, sum = 0.0, bed = 0.0, stream_km = 1.0e9;
        double notch = 0.0, above_notch = 0.0, gorges = 0.0;
        Vec3 beside, notch_slope;
        for (const Stretch& s : streams_->near(point, l, cell, ground)) {
            const Vec3 line = s.to - s.from;
            const double part =
                std::clamp(dot(place - s.from, line) / std::max(1e-18, dot(line, line)), 0.0, 1.0);
            const Vec3 straight = place - (s.from + line * part);
            const Vec3 gap = straight - point * dot(straight, point);
            const double distance = radius * length(gap);
            if (distance < stream_km) {
                stream_km = distance;
                beside = gap;
            }
            const double flow = runoff / weight * (s.from_km2 + (s.to_km2 - s.from_km2) * part);
            const double width = river_width_km(flow);
            // Of streams that cover the point, the largest counts.
            const double off = std::max(distance - 0.5 * width, spacing_km);
            const double other =
                std::max(out.stream_distance_km - 0.5 * out.stream_width_km, spacing_km);
            if (flow > 0.0 && (out.stream_discharge_m3s <= 0.0 || off < other ||
                               (off == other && flow > out.stream_discharge_m3s))) {
                out.stream_distance_km = distance;
                out.stream_width_km = width;
                out.stream_discharge_m3s = flow;
            }
            // Its own gorge has walls as steep as the river's, or steeper where it is narrow.
            const double deep = s.from_late_m + (s.to_late_m - s.from_late_m) * part;
            if (deep > 0.0) {
                const double steep_m = std::max(wall, deep / level.reach_km);
                if (deep - steep_m * distance > notch) {
                    notch = deep - steep_m * distance;
                    above_notch = steep_m * distance;
                    notch_slope = normalized(gap) * (steep_m * radius);
                }
            }
            const double in = 1.0 - distance / level.reach_km;
            if (in <= 0.0)
                continue;
            inside = std::max(inside, in);
            sum += in * in;
            gorges += in * in * deep;
            bed += in * in * (s.from_m + (s.to_m - s.from_m) * part);
        }
        if (stream_km < shaped.streams.stream_km) {
            shaped.streams.stream_km = stream_km;
            shaped.streams.by_stream = true;
            shaped.streams.stream = point - beside;
        }
        // No stream cuts the ground under water, and how deep that lies decides what level the
        // finer ones run to.
        if (inside <= 0.0 || shaped.streams.above_m < 0.0)
            continue;
        const double in_notch = smooth(4.0 * notch / std::max(1e-9, notch + above_notch)) *
                                smooth((notch + above_notch) / kNotchM);
        // (Nor does any cut below the nearest water, which it runs to.)
        const double lower = std::max(bed / sum - height, -shaped.streams.above_m);
        const double cut = shown * inside * std::sqrt(inside);
        double above = shaped.streams.above_m;
        const double uncut = height;
        if (lower < 0.0) {
            height += cut * lower;
            above += cut * lower;
            const double steeper =
                -1.5 * shown * std::sqrt(inside) * lower * radius / level.reach_km;
            slope = slope * (1.0 - cut) + normalized(beside) * steeper;
        } else {
            // The ground falls faster than the stream's bed, which then lies on it. Away from
            // the stream the next water is farther down.
            above *= 1.0 - cut;
        }
        if (notch > 0.0) {
            height -= shown * notch;
            // The stream at its bottom is the nearest water, from a little way below the rim on.
            above -= shown * notch;
            above += in_notch * (std::min(above, above_notch + (1.0 - shown) * notch) - above);
            slope = slope + notch_slope * shown;
            shaped.streams.late_m -= shown * notch;
            const double steep_m = length(notch_slope) / radius;
            if (shown * steep_m > shaped.streams.wall_m_km) {
                shaped.streams.wall_m_km = shown * steep_m;
                shaped.streams.wall_km = (notch + above_notch) / steep_m;
            }
        }
        // Over the water of this stream, at the bottom of its gorge if it has one. Beside a
        // gorge the coarser water lies far below, and the nearer this stream is, the less
        // that counts; elsewhere the two are close and the closest_km in height holds.
        if (lower < 0.0) {
            const double over = height - (bed - shown * gorges) / sum;
            const double gorge = smooth(late / kRubbleM);
            const double least = (1.0 - gorge) * std::min(above, over) + gorge * over;
            above += cut * (least - above);
        }
        // The mean of several beds can lie above the walls of the closest_km.
        if (notch > 0.0)
            above += in_notch *
                     std::max(0.0, std::min(shaped.streams.above_m - shown * notch, above_notch) -
                                       above);
        const double least_m = std::max(lip_m, std::min(uncut, ends_m));
        if (height < least_m) {
            above += least_m - height;
            height = least_m;
            if (least_m > lip_m)
                slope = {};
        }
        shaped.streams.above_m = above;
    }

    strike(for_points && stream_levels < streams_->levels().size()
               ? kStreamsInCrater * streams_->levels()[stream_levels].apart_km
               : 0.0);
    // A river that runs through has cut its valley again.
    if (pit.inside && valley > 0.0 && height > river_level + 1.0 && height > pit.water_m)
        height += (river_level + 1.0 - height) * valley;
    // And it has filled a hollow that lies lower than itself, but for one that holds a wide lake.
    if (pit.inside && runs > 0.0 && height < river_level + 1.0 && pit.water_m < river_level)
        height += (river_level + 1.0 - height) * runs *
                  (lake > 0.0 ? 1.0 - smooth(lake / weight / kShoreShare) : 1.0);
    // A plain at the level of the sea has nothing for them to cut into.
    height += laid * std::max(0.0, as_laid - height);
    // Where land rises out of the sea, every great storm leaves a bank of sand and gravel, and the
    // next one a little lower. They stay where the ground is gentle enough to hold them.
    still_low /= weight;
    if (!for_points && still_low > 0.0 && height > 0.0 && height < old_shore / weight) {
        const double apart_m = (height + still_low) * kStormYears / kGround.back().years;
        const double leans = length(slope - point * dot(slope, point)) / (radius * 1000.0);
        const double apart_km = apart_m / 1000.0 / std::max(1.0e-9, leans);
        const double holds = smooth(apart_km / (3.0 * spacing_km) - 1.0) *
                             (1.0 - smooth(leans / kGravelHolds)) * (1.0 - laid) * (1.0 - valley) *
                             smooth(height / kBanksGrowM) *
                             smooth((old_shore / weight - height) / kBanksGrowM);
        if (holds > 0.0) {
            const double storms =
                std::log1p(height / still_low) * kGround.back().years / kStormYears;
            const double bank = std::sin(2.0 * kPi * storms);
            height += kBankStands * apart_m * bank * holds;
            out.old_beach = holds * smooth(0.5 + 0.5 * bank);
        }
    }
    out.elevation_m = height;
    out.slope = length(slope - point * dot(slope, point)) / (radius * 1000.0);
    const double sink = 1.0 - open;
    // Only ground beside the ocean can be under it. Farther in, low ground stays
    // dry; the limit sinks gradually so that it draws no line of its own.
    // Nor does the sea come over a crater's rim.
    if (pit.inside && !pit.in_sea && !pit.by_cells) {
        if (height < pit.water_m) {
            out.water = Water::lake;
            out.water_level_m = pit.water_m;
        }
    } else if (open > 0.0 && height < -4000.0 * sink * sink * (1.0 - smooth(open / kShoreShare))) {
        out.water = Water::sea;
        out.water_level_m = 0.0;
    } else if (lake > 0.0) {
        // (A valley that leads out of it lies lower than its water, where the land had been
        // higher.)
        const double leads_out = smooth((lake_level - river_level) / kBanksGrowM);
        if (height + leads_out * drained_m <
            waterline + (lake_level - waterline) * smooth(lake / weight / kShoreShare)) {
            out.water = Water::lake;
            out.water_level_m = lake_level;
        }
    }
    if (out.water == Water::none) {
        for (const Flood& f : floods) {
            if (height < f.reaches && (out.water == Water::none || f.water > out.water_level_m)) {
                out.water = f.water > 0.0 ? Water::lake : Water::sea;
                out.water_level_m = f.water;
            }
        }
    }
    // A trough by the coast leads out to the sea, which comes in as far as its floor lies low.
    if (out.water == Water::none && dug && open > 0.0 && height < 0.0 && !pit.inside) {
        out.water = Water::sea;
        out.water_level_m = 0.0;
    }
    if (out.water == Water::none && out.river_discharge_m3s > 0.0) {
        const double half = 0.5 * out.river_width_km;
        const double inside = 1.0 - out.river_distance_km / half;
        if (inside > 0.0) {
            out.water = Water::river;
            // (On the floor of a trough as on other valley floors: a metre below it.)
            out.water_level_m = std::min(height, on_delta            ? delta_level
                                                 : dug && laid < 0.5 ? trough_m - 1.0
                                                                     : river_level);
            out.elevation_m = out.water_level_m -
                              river_depth_m(out.river_discharge_m3s) * std::min(1.0, 2.0 * inside);
        }
    }
    if (out.water == Water::none && !pit.inside && height < pond_level) {
        out.water = Water::lake;
        out.water_level_m = pond_level;
    }
    // Cut off from the river, an oxbow lake lives on the water in the ground.
    if (out.water == Water::none && oxbow_km > 0.0 && valley > 0.9 && runoff > 0.0 && laid <= 0.0) {
        out.water = Water::lake;
        out.water_level_m = std::min(height, river_level);
        out.elevation_m = out.water_level_m - oxbow_deep_m;
    }
    out.temperature_c = warmth / weight - lapse_c_per_m_ * std::max(0.0, out.elevation_m);
    out.warmest_month_c = out.temperature_c + summer / weight;
    shaped.streams.height_m = out.elevation_m;
    shaped.streams.cell = cell;
    if (for_points) {
        // Thin ice lies in the valleys only, as in follow_ice.
        ice_m /= weight;
        shaped.streams.iced = ice_m > 0.0 ? ice_m / (ice_m + rough) : 0.0;
        shaped.streams.thawed =
            smooth((out.temperature_c - kFrozenInPatchesC) / (kFrozenC - kFrozenInPatchesC));
        const Vec3 level_way = ice_falls - point * dot(ice_falls, point);
        if (length(level_way) > 0.0)
            shaped.streams.ice_way = normalized(level_way);
        shaped.streams.mud_m = kWearsPerKm * kRidgeToValley * rough / 1000.0 * kSinceIceYears;
        // Turc's rule gives what runs off from the rain and what could evaporate; here the
        // last of the three is asked for.
        const double falls = out.precipitation_mm;
        const double runoff_mm = runoff / weight * 3.156e4;
        const double dry = 1.0 - std::min(1.0, runoff_mm / std::max(1.0e-9, falls));
        const double thirst =
            dry > 0.0 ? falls / std::sqrt(std::max(1.0e-9, 1.0 / (dry * dry) - 1.0)) : 0.0;
        shaped.streams.evaporates = std::max(0.0, thirst - falls) / std::max(1.0e-9, runoff_mm);
    }
    return shaped;
}

}  // namespace worldgen
