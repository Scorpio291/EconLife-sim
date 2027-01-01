// Where people farm, how many that feeds, and which towns the surplus can reach.

#include "worldgen/habitation.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <tuple>
#include <utility>

#include "grid.h"
#include "growth.h"
#include "random.h"

namespace worldgen {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

constexpr double kGrainPerPerson = 0.25;  // tonnes a year: about 2,300 kcal a day
// Roads, yards, woods and water take the rest, even on the best land.
constexpr double kMostCropped = 0.72;
// Land first settled stays more crowded: the best was taken first, and some
// regions began long before others.
constexpr double kPickiness = 2.0;
constexpr double kHeartlandKm = 2600.0;
constexpr double kHeartland = 2.2;

constexpr double kNavigableM3s = 60.0;
constexpr double kLoadingKm = 40.0;     // moving a load to or from a ship, as cart km
constexpr double kSteepPerUnit = 30.0;  // a 1 in 30 slope doubles the effort

bool is_ocean(const PhysicalLayer& p, std::size_t i) {
    return p.surface[i] == static_cast<uint8_t>(Surface::ocean);
}

// 0..1: how good the land is for farming, whatever the period.
double land_quality(const WorldAtlas& atlas, const Grid& grid, uint32_t i) {
    const PhysicalLayer& p = atlas.physical;
    if (atlas.spec.life.land_plants_myr_ago <= 0.0 || is_ocean(p, i) ||
        p.water_level_m[i] > p.elevation_m[i])
        return 0.0;
    const auto t = static_cast<double>(p.temperature_c[i]);
    const Growth lush = growth(growing_warmth(t, static_cast<double>(p.warmest_month_c[i])),
                               static_cast<double>(p.precipitation_mm[i]));
    double rain = std::clamp((lush.rain - 0.25) / 0.35, 0.0, 1.0);
    // A large river waters a strip of dry land, as the Nile does.
    const auto flow = static_cast<double>(p.discharge_m3s[i]);
    rain = std::max(rain, std::clamp((std::log10(flow + 1.0) - 2.0) * 0.5, 0.0, 0.7));
    const double warmth = std::clamp((lush.warmth - 0.28) / 0.25, 0.0, 1.0);
    double steepest = 0.0;
    for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
        const uint32_t n = grid.neighbor[e];
        if (!is_ocean(p, n))
            steepest = std::max(steepest, std::abs(static_cast<double>(p.elevation_m[n]) -
                                                   static_cast<double>(p.elevation_m[i])) /
                                              grid.distance_km(i, n));
    }
    const double level = 1.0 - std::clamp((steepest - 4.0) / 22.0, 0.0, 1.0);
    double soil = 1.0;
    if ((p.setting[i] & kWeathered) != 0u)
        soil = 0.5;  // rain has washed the nutrients out of old tropical soil
    else if (p.rock[i] == static_cast<uint8_t>(Rock::volcanic))
        soil = 1.2;
    else if (p.rock[i] == static_cast<uint8_t>(Rock::shield))
        soil = 0.75;
    return std::min(1.0, rain * warmth * level * soil);
}

// 0..1: how much of the land trees cover where no one has felled them. They need more
// rain than grass does, and a summer.
double natural_forest(const WorldAtlas& atlas, uint32_t i) {
    const PhysicalLayer& p = atlas.physical;
    if (atlas.spec.life.land_plants_myr_ago <= 0.0 || is_ocean(p, i) ||
        p.water_level_m[i] > p.elevation_m[i])
        return 0.0;
    const Growth lush = growth(growing_warmth(static_cast<double>(p.temperature_c[i]),
                                              static_cast<double>(p.warmest_month_c[i])),
                               static_cast<double>(p.precipitation_mm[i]));
    return std::clamp((lush.rain - 0.35) / 0.25, 0.0, 1.0) *
           std::clamp((lush.warmth - 0.10) / 0.08, 0.0, 1.0);
}

// Effort of moving a load between neighbouring cells, as km by cart on level ground.
class Haulage {
   public:
    Haulage(const WorldAtlas& atlas, const Grid& grid, const Period& period, const Magic* magic)
        : p_(&atlas.physical),
          grid_(&grid),
          magic_(magic),
          river_(period.land_haul_km / period.river_haul_km),
          sea_(period.land_haul_km / period.sea_haul_km) {}

    double between(uint32_t a, uint32_t b) const {
        const double natural = by_nature(a, b);
        return magic_ == nullptr
                   ? natural
                   : natural * 0.5 *
                         (magic_->over(a).travel_effort + magic_->over(b).travel_effort);
    }

   private:
    double by_nature(uint32_t a, uint32_t b) const {
        const PhysicalLayer& p = *p_;
        const double km = grid_->distance_km(a, b);
        const bool wet_a = is_ocean(p, a), wet_b = is_ocean(p, b);
        if (wet_a && wet_b)
            return frozen(a) || frozen(b) ? kInfinity : km * sea_;
        if (wet_a != wet_b)
            return frozen(wet_a ? a : b) ? kInfinity : kLoadingKm + 0.5 * km * (1.0 + sea_);
        const double rise =
            std::abs(static_cast<double>(p.elevation_m[a]) - static_cast<double>(p.elevation_m[b]));
        const double by_land = km * (1.0 + kSteepPerUnit * rise / (1000.0 * km));
        const bool along =
            (p.downstream[a] == b && navigable(a)) || (p.downstream[b] == a && navigable(b));
        return along ? std::min(by_land, km * river_) : by_land;
    }
    bool frozen(uint32_t i) const { return p_->temperature_c[i] < -9.0f; }
    bool navigable(uint32_t i) const {
        return static_cast<double>(p_->discharge_m3s[i]) > kNavigableM3s &&
               p_->temperature_c[i] > -7.0f;
    }
    const PhysicalLayer* p_;
    const Grid* grid_;
    const Magic* magic_;
    double river_, sea_;
};

}  // namespace

Habitation settle(const WorldAtlas& atlas, const Period& period,
                  std::shared_ptr<const Magic> magic) {
    const PhysicalLayer& p = atlas.physical;
    const Grid grid = build_grid(atlas.spec.base_resolution, atlas.spec.planet.radius_km);
    const auto n = static_cast<uint32_t>(grid.size());
    const uint64_t seed = atlas.spec.seed;

    Habitation out;
    out.period = period;
    out.magic = std::move(magic);
    out.land_quality.assign(n, 0.0f);
    out.farmland_share.assign(n, 0.0f);
    out.forest_share.assign(n, 0.0f);
    out.farmers.assign(n, 0.0f);
    out.local_people.assign(n, 0.0f);
    out.city_people.assign(n, 0.0f);

    // Farmland goes to the best land first, and to some regions before others.
    std::vector<double> quality(n), wanted(n, 0.0);
    for (uint32_t i = 0; i < n; ++i) {
        quality[i] = land_quality(atlas, grid, i);
        // Cursed ground is worse land; blessed land bears more, below.
        if (out.magic)
            quality[i] *= std::min(1.0, out.magic->over(i).food_yield);
        out.land_quality[i] = static_cast<float>(quality[i]);
        out.good_land_km2 += quality[i] * grid.area_km2[i];
        if (quality[i] <= 0.0)
            continue;
        const double region =
            fractal_noise(seed, Stage::settlers, grid.center[i] * (grid.radius_km / kHeartlandKm),
                          visible_octaves(kHeartlandKm, grid.spacing_km, 7), 0.6);
        bool coast = static_cast<double>(p.discharge_m3s[i]) > kNavigableM3s;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            coast = coast || is_ocean(p, grid.neighbor[e]);
        wanted[i] =
            std::pow(quality[i], kPickiness) * std::exp(kHeartland * region) * (coast ? 1.6 : 1.0);
    }
    const double target = period.cropped_share * out.good_land_km2;
    const auto cropped = [&](uint32_t i, double eagerness) {
        // Smoothly up to the limit, so no region is simply full.
        const double most = kMostCropped * std::min(1.0, 1.5 * quality[i]);
        return most <= 0.0 ? 0.0 : most * (1.0 - std::exp(-eagerness * wanted[i] / most));
    };
    double low = -12.0, high = 12.0;  // natural logarithm of the eagerness
    for (int round = 0; round < 50; ++round) {
        const double middle = 0.5 * (low + high);
        double sum = 0.0;
        for (uint32_t i = 0; i < n; ++i)
            sum += cropped(i, std::exp(middle)) * grid.area_km2[i];
        (sum < target ? low : high) = middle;
    }

    // A period without farming has none at all, which no logarithm can say.
    const double eagerness = target > 0.0 ? std::exp(low) : 0.0;

    std::vector<double> spare(n, 0.0);  // people that the surplus can feed
    for (uint32_t i = 0; i < n; ++i) {
        const double share = cropped(i, eagerness);
        const double km2 = share * grid.area_km2[i];
        const double bounty = out.magic ? std::max(1.0, out.magic->over(i).food_yield) : 1.0;
        const double fed = km2 * period.net_yield * bounty / kGrainPerPerson;
        // Where a family cannot live off what it can till, fewer try.
        const double farmers = std::min(fed, km2 / period.km2_per_worker * kPeoplePerWorker);
        out.farmland_share[i] = static_cast<float>(share);
        out.forest_share[i] = static_cast<float>(natural_forest(atlas, i) * (1.0 - share));
        out.farmers[i] = static_cast<float>(farmers);
        out.fed += fed;
        spare[i] = fed - farmers;
    }

    // How much surplus is near, counting near by effort. It piles up where many
    // cheap ways meet: river mouths, harbours and the middle of plains.
    const Haulage haulage(atlas, grid, period, out.magic.get());
    std::vector<float> effort(grid.neighbor.size());
    for (uint32_t i = 0; i < n; ++i) {
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            effort[e] = static_cast<float>(haulage.between(i, grid.neighbor[e]));
    }
    std::vector<double> near = spare, next(n);
    for (int round = 0; round < 40; ++round) {
        for (uint32_t i = 0; i < n; ++i) {
            double sum = 0.0;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                sum += near[grid.neighbor[e]] * std::exp(-static_cast<double>(effort[e]) / 150.0);
            next[i] = spare[i] + 0.19 * sum;
        }
        near.swap(next);
    }

    // Markets of every size, from a cell across to as far as goods can travel, each
    // twice as far apart as the last. Nobody has found one size to draw more trade
    // than another, so each gets an equal part of the surplus; that this gives
    // Zipf's law of city sizes is a reason to think it right. What the carriers
    // eat on the way is lost to the towns.
    std::vector<double> spacings;
    for (double km = grid.spacing_km; km <= std::min(period.land_haul_km, 3500.0); km *= 2.0)
        spacings.push_back(km);
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::erase_if(order, [&](uint32_t i) {
        return is_ocean(p, i) || out.farmers[i] < 1.0f || p.water_level_m[i] > p.elevation_m[i];
    });
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return near[a] != near[b] ? near[a] > near[b] : a < b;
    });
    std::vector<double> city(n, 0.0);
    // A town whose edge is more than an hour from its middle stops growing. What
    // it turns away is offered to the smaller markets.
    const double largest = kPi * period.commute_km * period.commute_km * period.town_density;
    std::vector<double> left = spare, offered(n);
    std::vector<double> reached(n);
    std::vector<uint32_t> market(n);
    std::vector<uint8_t> centre(n, 0);
    using Entry = std::tuple<double, uint32_t, uint32_t>;
    for (std::size_t k = spacings.size(); k-- > 0;) {
        const double apart = 0.75 * spacings[k];
        std::fill(reached.begin(), reached.end(), kInfinity);
        std::fill(market.begin(), market.end(), kNoCell);
        const auto spread = [&](uint32_t from) {
            centre[from] = 1;
            std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
            queue.emplace(0.0, from, from);
            reached[from] = 0.0;
            market[from] = from;
            while (!queue.empty()) {
                const auto [cost, at, source] = queue.top();
                queue.pop();
                if (cost > reached[at])
                    continue;
                for (uint32_t e = grid.first_neighbor[at]; e < grid.first_neighbor[at + 1]; ++e) {
                    const uint32_t to = grid.neighbor[e];
                    const double there = cost + static_cast<double>(effort[e]);
                    if (there < reached[to] && there <= 2.0 * spacings[k]) {
                        reached[to] = there;
                        market[to] = source;
                        queue.emplace(there, to, source);
                    }
                }
            }
        };
        // A town that serves a wide region serves its own surroundings too.
        for (const uint32_t i : order) {
            if (centre[i] != 0)
                spread(i);
        }
        for (const uint32_t i : order) {
            if (centre[i] == 0 && reached[i] >= apart)
                spread(i);
        }
        // The villages keep one part and each smaller size of market gets one.
        const double part = 1.0 / (static_cast<double>(k) + 2.0);
        std::fill(offered.begin(), offered.end(), 0.0);
        for (const uint32_t i : order) {
            if (market[i] != kNoCell)
                offered[market[i]] += left[i] * part * std::exp(-reached[i] / period.land_haul_km);
        }
        // Growth slows down gently on the way to the limit.
        for (const uint32_t i : order) {
            if (offered[i] <= 0.0)
                continue;
            // Sea and steep ground beside a town leave it less room.
            double open = 1.0;
            for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
                open += is_ocean(p, grid.neighbor[e]) ? 0.0 : 0.4 + 0.6 * quality[grid.neighbor[e]];
            open /= 1.0 + grid.first_neighbor[i + 1] - grid.first_neighbor[i];
            const double room = std::max(1.0, largest * open - city[i]);
            const double taken = room * (1.0 - std::exp(-offered[i] / room));
            city[i] += taken;
            offered[i] = taken / offered[i];
        }
        for (const uint32_t i : order) {
            if (market[i] != kNoCell)
                left[i] *= 1.0 - part * offered[market[i]];
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        out.city_people[i] = static_cast<float>(city[i]);
        out.local_people[i] = static_cast<float>(left[i]);
        out.population += static_cast<double>(out.farmers[i]) + city[i] + left[i];
    }
    return out;
}

}  // namespace worldgen
