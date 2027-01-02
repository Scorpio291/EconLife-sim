// Ice ages.
//
// One ice age is followed from warm to cold and back: snow gathers, ice spreads under its own
// weight, melts where it gets low or far enough, and calves into deep water. What it wears away
// along each river is counted, and the same again for every ice age there has been.

#include "ice.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "air.h"
#include "growth.h"
#include "stages.h"
#include "store.h"

namespace worldgen {

namespace {

// Earth's ice ages of the last 900,000 years came about every 100,000 years, built up slowly
// and ended fast. Those before were shorter and about half as cold; they are left out.
constexpr double kCycleYears = 100.0e3, kColdAfterYears = 90.0e3;
constexpr double kIceAges = 9.0;
constexpr double kClimateYears = 1000.0;  // the weather is looked at again this often
constexpr int kSteps = 50;                // in that time
constexpr double kStep = kClimateYears / kSteps;
constexpr int kMostSweeps = 100;
constexpr double kCloseM = 1.0;   // the heights of a step are found this closely
constexpr int kSpreadSteps = 10;  // ice can reach the next cell after this many

constexpr double kIceDensity = 917.0, kSeaDensity = 1028.0, kMantleDensity = 3300.0;
// The sea falls by this much when Earth's ice is at its largest (Lambeck and others 2014:
// 134 m).
constexpr double kSeaFallsM = 130.0;

// Glen's law with n = 3, and ice at about -5 C (Cuffey and Paterson 2010), in Pa^-3 a year.
constexpr double kSoftness = 9.3e-25 * 3.156e7;
constexpr double kSlides = 0.5;  // the share of a glacier's movement, on average
constexpr double kSecondsPerYear = 3.156e7;

// Melt per degree-day: 3 mm of snow and 8 mm of ice in models of ice sheets (Hock 2003).
// The days of a month differ from their mean by about 5 K, as in the same models.
constexpr double kSnowMelts = 3.0, kIceMelts = 8.0;
constexpr double kDaysDifferK = 5.0;
constexpr double kColderAirHolds = 0.07;  // less vapour for each K

// Measured under 38 glaciers (Cook and others 2020): 1e-4 m a year times the sliding speed,
// in m a year, to the power 0.65. Glaciers of today retreat, and wear their beds 3.5 times as
// fast as over a whole advance and retreat (Koppes 2007).
constexpr double kWears = 1.0e-4 / 3.5, kWearsPower = 0.65;
constexpr int kCarveSteps = 4;       // in kClimateYears of every ice age
constexpr double kBrookM2 = 1000.0;  // what a brook has cut before the first ice comes
constexpr double kTroughForm = 0.3;  // in folded rock

// The arc of a parabola of some form, over the root of its area.
double arc_of(double form) {
    return std::sqrt(1.5 / form) * (1.0 + 8.0 / 3.0 * form * form);
}

// Ice at its melting point slides; frozen to the ground it does not. Heat from below in W/m2
// and its way through ice: W/m/K and m2 a year.
constexpr double kEarthHeat = 0.05, kConducts = 2.1, kSpreadsM2 = 36.0;
constexpr double kMeltsLowerPerM = 8.7e-4;  // K for each metre of ice

// The mean of Earth in the depth of the last ice age was 6.1 K lower (Tierney and others
// 2020). Its axis leans between 22.1 and 24.5 degrees, and ice grows while it leans least:
// summers are then cool far from the equator.
constexpr double kIceAgeCoolerK = 6.1, kLeansLess = 1.2;

// Water under a glacier freezes where its bed climbs more steeply than 1.2 to 1.7 times the
// fall of the ice surface. Then it no longer clears away the rubble, which ends the
// deepening (Hooke 1991; Alley and others 2003).
constexpr double kBedClimbs = 1.45;

// Positive degree-days of a month whose days are spread like a bell curve, in K.
double warm_days(double mean_c) {
    const double x = mean_c / kDaysDifferK;
    return kDaysDifferK * (std::exp(-0.5 * x * x) / std::sqrt(2.0 * kPi) +
                           0.5 * x * std::erfc(-x / std::sqrt(2.0)));
}

// Snow left at the end of the year less what ice melts, in m of ice, at a height `higher_m`
// above that for which the climate is given.
struct Weather {
    std::array<double, kMonths> warmth{}, rain_mm{};
};
double balance(const Weather& w, double higher_m, double lapse_c_per_m) {
    double snow = 0.0, melts_k = 0.0;
    for (std::size_t m = 0; m < w.warmth.size(); ++m) {
        const double t = w.warmth[m] - lapse_c_per_m * higher_m;
        const double frozen = 0.5 * std::erfc((t - 1.0) / (kDaysDifferK * std::sqrt(2.0)));
        const double drier = std::exp(-kColderAirHolds * lapse_c_per_m * higher_m);
        snow += w.rain_mm[m] * frozen * drier;
        melts_k += warm_days(t) * kDaysPerMonth;
    }
    const double left = snow - kSnowMelts * melts_k;
    return (left >= 0.0 ? left : left * kIceMelts / kSnowMelts) / kIceDensity;
}

}  // namespace

// How much more easily its sides wear is known for rivers only. The root of that gives 0.17 in
// sandstone to 0.42 in shields, the range that is measured.
double trough_form(Rock rock) {
    return kTroughForm / std::sqrt(strength_of(rock).cut);
}

IceAges follow_ice(const Grid& grid, const IceAgeInput& in) {
    const std::size_t n = grid.size();
    IceAges out;
    for (std::vector<double>* const column :
         {&out.thickest_m, &out.bed_m2, &out.fall_m, &out.still_low_m, &out.old_shore_m})
        column->assign(n, 0.0);
    std::vector<double> sinks(n);
    std::array<std::vector<double>, kGround.size()> given;
    for (std::vector<double>& part : given)
        part.assign(n, 0.0);
    const double lapse = in.lapse_k_per_km / 1000.0;
    const double weight = kIceDensity * in.gravity_ms2;  // Pa for each metre
    const double flows = 2.0 * kSoftness / 5.0 * std::pow(weight, 3.0) / (1.0 - kSlides);

    std::vector<double> ice(n, 0.0), sunk(n, 0.0), gains(n, 0.0), feeds(n, 0.0);
    std::vector<double> passed(n, 0.0), carved(n, kBrookM2), cold_c(n, 0.0);
    std::vector<double> surface = in.height_m, before(n), moves(n, 0.0);
    // The sides of each cell, as the grid lists its neighbours.
    std::vector<double> pull(grid.neighbor.size());
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const double over_m = grid.distance_km(i, grid.neighbor[e]) * 1000.0;
            const double wide_m = over_m / std::sqrt(3.0);
            pull[e] = flows * wide_m / std::pow(over_m, 3.0) * kStep;
        }
    std::vector<uint32_t> restless, moved;
    std::vector<uint8_t> is_icy(n, 0), listed(n, 0);
    std::vector<uint32_t> icy;  // cells that have ice or may get some
    // What leaves a cell through one side in a step, in m3, and how that grows with the height
    // of its surface. The thickness of the higher of the two cells counts.
    struct Flow {
        double m3, grows;
    };
    double sea = 0.0;
    const auto top = [&](uint32_t i) {  // of the ice, the ground or the water
        return in.ocean[i] != 0 ? std::max(sea, surface[i]) : surface[i];
    };
    const auto flow = [&](uint32_t i, uint32_t e) {
        const double down = top(i) - top(grid.neighbor[e]);
        const double thick = down > 0.0 ? ice[i] : ice[grid.neighbor[e]];
        if (thick <= 0.0)
            return Flow{0.0, 0.0};
        const double square = thick * thick;
        const double part = square * square * down * down * pull[e];
        return Flow{part * thick * down, part * (3.0 * thick + (down > 0.0 ? 5.0 * down : 0.0))};
    };

    for (double year = 0.0; year < kCycleYears; year += kClimateYears) {
        const double at = year + 0.5 * kClimateYears;
        const double cold = at < kColdAfterYears
                                ? at / kColdAfterYears
                                : (kCycleYears - at) / (kCycleYears - kColdAfterYears);
        sea = -kSeaFallsM * cold;
        for (std::size_t i = 0; i < n; ++i) {
            if (in.ocean[i] != 0 && in.height_m[i] < sea && ice[i] <= 0.0) {
                gains[i] = 0.0;
                continue;
            }
            Weather w;
            const double ground = std::max(0.0, in.height_m[i]);
            // The height for which the mixed weather holds.
            const double level =
                in.cold_at_m.empty() ? ground : (1.0 - cold) * ground + cold * in.cold_at_m[i];
            for (std::size_t m = 0; m < w.warmth.size(); ++m) {
                const auto mix = [&](const Monthly& a, const Monthly& b) {
                    return (1.0 - cold) * static_cast<double>(a[m][i]) +
                           cold * static_cast<double>(b[m][i]);
                };
                w.warmth[m] = mix(in.warm->temperature_c, in.cold->temperature_c);
                w.rain_mm[m] = mix(in.warm->rain, in.cold->rain) * kDaysPerMonth;
            }
            const double higher = surface[i] - level;
            // Glaciers begin on the peaks and run down the valleys between. The more ice, the
            // more of them it buries. Peaks and valleys as in a bell curve, by three heights.
            const double rough = in.rough_m[i] * in.rough_m[i] / (in.rough_m[i] + ice[i] + 1.0);
            // Where warm months melt more on the peaks than falls in a year, no ice begins.
            double falls = 0.0, melts = 0.0;
            for (std::size_t m = 0; m < w.warmth.size(); ++m) {
                falls += w.rain_mm[m];
                melts += kSnowMelts * kDaysPerMonth *
                         std::max(0.0, w.warmth[m] - lapse * (higher + 1.732 * rough));
            }
            if (ice[i] <= 0.0 && melts > falls) {
                gains[i] = -melts / kIceDensity;
                feeds[i] = 0.0;
                continue;
            }
            double sum = 0.0, grows = 0.0;
            for (const auto& [off, part] : {std::pair(-1.732, 1.0 / 6.0), std::pair(0.0, 2.0 / 3.0),
                                            std::pair(1.732, 1.0 / 6.0)}) {
                const double b = balance(w, higher + off * rough, lapse);
                sum += part * b;
                grows += part * std::max(0.0, b);
            }
            gains[i] = sum;
            feeds[i] = grows * grid.area_km2[i] * 1.0e6;
            double mean_c = 0.0;
            for (const double t : w.warmth)
                mean_c += t / kMonths;
            cold_c[i] = mean_c - lapse * higher;
        }

        std::fill(passed.begin(), passed.end(), 0.0);

        for (int k = 0; k < kSteps; ++k) {
            if (k % kSpreadSteps == 0) {
                for (const uint32_t i : icy)
                    is_icy[i] = 0;
                icy.clear();
                for (uint32_t i = 0; i < n; ++i) {
                    bool near = ice[i] > 0.0 || gains[i] > 0.0;
                    for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                        near = near || ice[grid.neighbor[e]] > 0.0;
                    if (near) {
                        icy.push_back(i);
                        is_icy[i] = 1;
                    }
                }
            }
            // Ice goes on as it did in the last step, or nearly: a good first guess.
            for (const uint32_t i : icy) {
                const double bed = in.height_m[i] - sunk[i];
                before[i] = surface[i];
                surface[i] = std::max(bed, surface[i] + moves[i]);
                ice[i] = surface[i] - bed;
            }
            // The thickness and slope at the end of the step decide what flows in it, which
            // stays calm however fast the ice is. Each cell finds the height at which its
            // gains and flows balance (Newton's method), back and forth over the ice.
            const auto settle = [&](uint32_t i) {
                const double m2 = grid.area_km2[i] * 1.0e6;
                const double bed = in.height_m[i] - sunk[i];
                const double alone = before[i] + gains[i] * kStep;
                double off = surface[i] - alone, steep = 1.0, highest = alone;
                for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
                    const Flow f = flow(i, e);
                    highest = std::max(highest, top(grid.neighbor[e]));
                    off += f.m3 / m2;
                    steep += f.grows / m2;
                }
                // Ice that flows in cannot pile up higher than where it comes from.
                const double was = surface[i];
                surface[i] = std::max(bed, std::min(highest, was - off / steep));
                if (std::abs(surface[i] - was) > kCloseM)
                    moved.push_back(i);
                ice[i] = surface[i] - bed;
            };
            // After the first round only cells beside one that still moved are looked at.
            restless = icy;
            for (int sweep = 0; sweep < kMostSweeps && !restless.empty(); ++sweep) {
                moved.clear();
                if (sweep % 2 == 0)
                    std::for_each(restless.begin(), restless.end(), settle);
                else
                    std::for_each(restless.rbegin(), restless.rend(), settle);
                restless.clear();
                const auto again = [&](uint32_t i) {
                    if (is_icy[i] != 0 && listed[i] == 0) {
                        listed[i] = 1;
                        restless.push_back(i);
                    }
                };
                for (const uint32_t i : moved) {
                    again(i);
                    for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                        again(grid.neighbor[e]);
                }
                std::sort(restless.begin(), restless.end());
                for (const uint32_t i : restless)
                    listed[i] = 0;
            }
            for (const uint32_t i : icy) {
                moves[i] = surface[i] - before[i];
                // Ice in water deep enough to float breaks up.
                if (in.ocean[i] != 0 &&
                    ice[i] * kIceDensity < (sea - in.height_m[i] + sunk[i]) * kSeaDensity) {
                    ice[i] = 0.0;
                    surface[i] = in.height_m[i] - sunk[i];
                }
                // Ice carves the valley that it follows, up or down.
                for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                    if (in.downstream[i] == grid.neighbor[e])
                        passed[i] += std::abs(flow(i, e).m3);
            }
        }

        // The ground sinks under the ice, and over some hundred kilometres around it.
        for (std::size_t i = 0; i < n; ++i)
            sinks[i] = ice[i] * kIceDensity / kMantleDensity;
        sinks = spread(grid, std::move(sinks), 100.0);
        for (std::size_t k = 0; k < kGround.size(); ++k) {
            const double settles = -std::expm1(-kClimateYears / kGround[k].years);
            for (std::size_t i = 0; i < n; ++i)
                given[k][i] += settles * (kGround[k].share * sinks[i] - given[k][i]);
        }
        for (std::size_t i = 0; i < n; ++i) {
            sunk[i] = given[0][i] + given[1][i];
            surface[i] =
                ice[i] > 0.0 ? in.height_m[i] - sunk[i] + ice[i] : in.height_m[i] - sunk[i];
            out.thickest_m[i] = std::max(out.thickest_m[i], ice[i]);
            // Ice keeps the sea out. Once it is gone the sea comes in over the ground still low.
            out.old_shore_m[i] = ice[i] > 0.0 ? 0.0 : std::max(out.old_shore_m[i], sea + sunk[i]);
            if (in.ocean[i] != 0)
                continue;
            // What the cell's own peaks feed leaves through its valley as well.
            const double through = passed[i] / kClimateYears + 0.5 * feeds[i];
            if (through <= 0.0)
                continue;
            const uint32_t to = in.downstream[i];
            const double fall = to == kNoCell ? 0.0 : std::max(0.0, surface[i] - top(to));
            // Thin ice lies in the valleys only. Thick ice lies over everything, and only a
            // part of it finds its way through the valley, where it is thickest and fastest.
            // (None may be left at the end of a warm time.)
            const double over = ice[i] > 0.0 ? ice[i] * ice[i] / (ice[i] + in.rough_m[i]) : 0.0;
            const double side_m = std::sqrt(grid.area_km2[i]) * 1000.0;
            const double down = std::max(0.01, feeds[i] / (grid.area_km2[i] * 1.0e6));
            for (int part = 0; part < kCarveSteps; ++part) {
                const double wide = std::sqrt(1.5 * carved[i] / in.form[i]);
                const double deep = in.form[i] * wide;
                // The valley was there before, as deep as the land is rough.
                const double old = in.rough_m[i];
                const double thick = over + old + deep;
                const double beside = (side_m - wide) * std::pow(over / thick, 5.0);
                const double speed =
                    through * wide / (wide + beside) / (wide * (over + old + 2.0 / 3.0 * deep));
                // Whether its bed melts: cold comes down with the snow, heat from below and
                // from the ice's own movement.
                const double rubs = weight * thick * (fall + in.rough_m[i]) /
                                    (grid.spacing_km * 1000.0) * speed / kSecondsPerYear;
                const double reach = std::sqrt(2.0 * kSpreadsM2 * thick / down);
                const double bed_c = cold_c[i] + (kEarthHeat + rubs) / kConducts * reach *
                                                     std::sqrt(kPi) / 2.0 * std::erf(thick / reach);
                if (bed_c < -kMeltsLowerPerM * thick)
                    break;
                // The ice beside it slides too, as its speed goes with the fourth power of its
                // thickness, and wears the land down. Only what the valley is worn more than
                // that makes it deeper, so a sheet over flat land cuts no troughs.
                const double ahead = 1.0 - std::pow(over / thick, 4.0 * kWearsPower);
                const double more = arc_of(in.form[i]) * std::sqrt(carved[i]) * kWears *
                                    std::pow(kSlides * speed, kWearsPower) * kClimateYears *
                                    kIceAges / kCarveSteps * ahead;
                out.fall_m[i] += more * fall;
                carved[i] += more;
            }
        }
    }
    // Ice that is there to this day holds the ground down where it is: that is its height.
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < kGround.size(); ++k)
            out.still_low_m[i] += std::exp(-kSinceIceYears / kGround[k].years) *
                                  (given[k][i] - kGround[k].share * sinks[i]);
        out.still_low_m[i] = std::max(0.0, out.still_low_m[i]);
        out.old_shore_m[i] =
            ice[i] > 0.0 ? 0.0 : std::max(0.0, out.old_shore_m[i] - sinks[i] - out.still_low_m[i]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        out.bed_m2[i] = carved[i] - kBrookM2;
        out.fall_m[i] = out.bed_m2[i] > 0.0 ? out.fall_m[i] / out.bed_m2[i] : 0.0;
    }
    return out;
}

// The bed of a valley at share t of its way through a cell, from the values at the border
// where it comes in, in the middle and where it leaves.
double valley_bed(const std::array<double, 3>& level, const std::array<double, 3>& gorge,
                  const std::array<double, 3>& trough, double t) {
    const auto along = [t](const std::array<double, 3>& v) {
        return v[0] * (1.0 - t) * (1.0 - t) + v[1] * 2.0 * t * (1.0 - t) + v[2] * t * t;
    };
    return along(level) - std::max(along(gorge), along(trough));
}

double highest_bed(const std::array<double, 3>& level, const std::array<double, 3>& gorge,
                   const std::array<double, 3>& trough, double from_t) {
    constexpr int kLooks = 8;
    double highest = valley_bed(level, gorge, trough, from_t);
    for (int k = 1; k <= kLooks; ++k)
        if (static_cast<double>(k) / kLooks > from_t)
            highest = std::max(highest,
                               valley_bed(level, gorge, trough, static_cast<double>(k) / kLooks));
    return highest;
}

IceAges follow_ice_ages(const WorldSpec& spec, const Grid& grid, const Climate& warm,
                        const WorldAtlas& atlas) {
    const PhysicalLayer& p = atlas.physical;
    const std::size_t n = grid.size();
    IceAgeInput in;
    in.height_m.assign(p.elevation_m.begin(), p.elevation_m.end());
    in.downstream = p.downstream;
    in.rough_m.assign(n, 0.0);
    in.ocean.assign(n, 0);
    in.form.assign(n, kTroughForm);
    in.gravity_ms2 = spec.planet.surface_gravity_ms2;
    in.lapse_k_per_km = lapse_k_per_km(spec.planet);
    for (std::size_t i = 0; i < n; ++i) {
        in.ocean[i] = p.surface[i] == static_cast<uint8_t>(Surface::ocean) ? 1 : 0;
        in.form[i] = trough_form(static_cast<Rock>(p.rock[i]));
        double square = 0.0;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            square += std::pow(std::max(0.0, in.height_m[grid.neighbor[e]]) - in.height_m[i], 2.0);
        if (in.ocean[i] == 0)
            in.rough_m[i] =
                std::sqrt(square / (grid.first_neighbor[i + 1] - grid.first_neighbor[i]));
    }

    // The climate decides where ice lies, and ice, high and white, makes the climate colder
    // still. So both are worked out twice. Seas that ice has filled count as land.
    WorldAtlas then;
    then.spec = spec;
    then.spec.planet.axial_tilt_degrees =
        std::max(0.0, spec.planet.axial_tilt_degrees - kLeansLess);
    PhysicalLayer& t = then.physical;
    t.cell = p.cell;
    t.latitude_deg = p.latitude_deg;
    t.longitude_deg = p.longitude_deg;
    t.area_km2 = p.area_km2;
    t.elevation_m = p.elevation_m;
    t.surface = p.surface;
    build_insolation(then.spec, grid, then);
    Climate cold = build_climate(then.spec, grid, then, kIceAgeCoolerK);
    in.warm = &warm;
    in.cold = &cold;
    IceAges ages = follow_ice(grid, in);
    in.cold_at_m.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double top =
            in.height_m[i] + ages.thickest_m[i] * (1.0 - kIceDensity / kMantleDensity);
        in.cold_at_m[i] = std::max(0.0, top);
        t.elevation_m[i] = static_cast<float>(top);
        if (ages.thickest_m[i] > 0.0 && top > 0.0)
            t.surface[i] = static_cast<uint8_t>(Surface::land);
    }
    cold = build_climate(then.spec, grid, then, kIceAgeCoolerK);
    return follow_ice(grid, in);
}

void let_rise(const Grid& grid, const IceAges& ages, WorldAtlas& atlas) {
    PhysicalLayer& p = atlas.physical;
    const std::size_t n = grid.size();
    p.still_low_m.assign(ages.still_low_m.begin(), ages.still_low_m.end());
    p.old_shore_m.assign(n, 0.0F);
    for (std::size_t i = 0; i < n; ++i)
        p.elevation_m[i] -= p.still_low_m[i];
    // The sea comes in wherever it finds a way, but not into the hole of a crater: that has a rim.
    const auto flood = [&](const auto& under, const auto& reached) {
        std::vector<uint32_t> row;
        std::vector<uint8_t> seen(n, 0);
        for (uint32_t i = 0; i < n; ++i)
            if (p.surface[i] == static_cast<uint8_t>(Surface::ocean)) {
                row.push_back(i);
                seen[i] = 1;
            }
        for (std::size_t k = 0; k < row.size(); ++k)
            for (uint32_t e = grid.first_neighbor[row[k]]; e < grid.first_neighbor[row[k] + 1];
                 ++e) {
                const uint32_t b = grid.neighbor[e];
                if (seen[b] != 0 || p.crater_m[b] != 0.0F || !under(b))
                    continue;
                seen[b] = 1;
                row.push_back(b);
                reached(b);
            }
    };
    flood([&](uint32_t i) { return p.elevation_m[i] < 0.0F; },
          [&](uint32_t i) {
              p.surface[i] = static_cast<uint8_t>(Surface::ocean);
              p.climate_zone[i] = static_cast<uint8_t>(ClimateZone::sea);
          });
    flood([&](uint32_t i) { return static_cast<double>(p.elevation_m[i]) < ages.old_shore_m[i]; },
          [&](uint32_t i) { p.old_shore_m[i] = static_cast<float>(ages.old_shore_m[i]); });
    PlanetSummary& s = atlas.summary;
    double land_km2 = 0.0;
    s.ocean_volume_km3 = 0.0;
    s.min_elevation_m = *std::min_element(p.elevation_m.begin(), p.elevation_m.end());
    for (std::size_t i = 0; i < n; ++i) {
        if (p.surface[i] == static_cast<uint8_t>(Surface::ocean)) {
            s.ocean_volume_km3 -= static_cast<double>(p.elevation_m[i]) / 1000.0 * grid.area_km2[i];
            continue;
        }
        land_km2 += grid.area_km2[i];
        if (p.elevation_m[i] < 0.0F)
            p.surface[i] = static_cast<uint8_t>(Surface::basin);
    }
    s.land_fraction = land_km2 / s.surface_area_km2;
}

void carve_ice(const Grid& grid, const IceAges& ages, WorldAtlas& atlas) {
    PhysicalLayer& p = atlas.physical;
    const std::size_t n = grid.size();
    const auto ocean = [&](uint32_t i) {
        return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
    };
    p.ice_age_ice_m.assign(ages.thickest_m.begin(), ages.thickest_m.end());
    p.trough_depth_m.assign(n, 0.0F);
    p.trough_bed_m.assign(n, 0.0F);
    p.trough_water_m.assign(n, 0.0F);
    const auto level = [&](uint32_t i) {
        return ocean(i) ? 0.0 : std::max(0.0, static_cast<double>(p.water_level_m[i]));
    };
    const auto gorge = [&](uint32_t i) { return static_cast<double>(p.gorge_depth_m[i]); };
    const auto trough = [&](uint32_t i) { return static_cast<double>(p.trough_bed_m[i]); };
    const auto lowest = [&](uint32_t i) {
        // Out at sea ice floats, and carves no more, soon after it meets deeper water than
        // there was then.
        return ocean(i) ? std::max(static_cast<double>(p.elevation_m[i]), -kSeaFallsM)
                        : level(i) - std::max(gorge(i), trough(i));
    };
    for (const uint32_t i : from_the_mouths_up(p)) {
        if (ocean(i))
            continue;
        const uint32_t to = p.downstream[i];
        const double deep =
            std::sqrt(1.5 * ages.bed_m2[i] * trough_form(static_cast<Rock>(p.rock[i])));
        if (to == kNowhere) {
            p.trough_water_m[i] = static_cast<float>(level(i));
            continue;
        }
        const double climbs_to = lowest(to) - kBedClimbs * ages.fall_m[i];
        p.trough_depth_m[i] = static_cast<float>(deep);
        p.trough_bed_m[i] =
            static_cast<float>(std::clamp(level(i) - climbs_to, 0.0, std::max(0.0, deep)));
        // Water stands behind the highest part of the bed farther down.
        const uint32_t next = p.downstream[to];
        if (next == kNowhere) {
            p.trough_water_m[i] = p.trough_water_m[to];
            continue;
        }
        const auto through = [&](const auto& of) {
            return std::array<double, 3>{0.5 * (of(i) + of(to)), of(to),
                                         ocean(next) ? 0.0 : 0.5 * (of(to) + of(next))};
        };
        p.trough_water_m[i] = static_cast<float>(
            std::max(static_cast<double>(p.trough_water_m[to]),
                     highest_bed(through(level), through(gorge), through(trough), 0.0)));
    }
}

}  // namespace worldgen
