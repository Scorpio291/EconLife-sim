#include "core/world_gen/planet_region.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>

namespace econlife {

namespace {

using worldgen::kNowhere;
using worldgen::PhysicalLayer;
using worldgen::Rock;
using worldgen::WorldAtlas;

constexpr double kDegree = 3.14159265358979323846 / 180.0;
constexpr float kNever = std::numeric_limits<float>::infinity();

// Ground is looked at every 3 km: fine enough to follow fjords and valleys, and some
// two hundred points a province.
constexpr double kSampleKm = 3.0;
// Height between the low and the high ground of a province that counts as alpine. At
// 3,000 m the middle of the Alps is 1, the coast of western Norway about 0.5 and a
// plain below 0.05.
constexpr double kAlpineReliefM = 3000.0;
// River access runs from 10 m3/s, a stream, to 10,000, a Danube or a Mississippi, in
// equal steps for every tenfold.
constexpr double kStreamM3s = 10.0;
constexpr double kGreatRiverM3s = 10000.0;
// Where the year's mean is below freezing, snow outlasts the summer; 1,000 m higher
// up, at the usual 6.5 C, all of it does. The game's own snowline works the same way.
constexpr float kAllSnowBelowC = -6.5f;
// Depth at which the game's index from 0 to 1 is at its middle.
constexpr float kMiddleDepthM = 1000.0f;

// A region to start in has to have at least this share of the people of the fullest one.
constexpr double kPeopledEnough = 0.1;

struct Vector {
    double x = 0.0, y = 0.0, z = 0.0;
};

Vector on_sphere(double latitude_deg, double longitude_deg) {
    const double lat = latitude_deg * kDegree, lon = longitude_deg * kDegree;
    return {std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
}

double dot(const Vector& a, const Vector& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

class Reader {
   public:
    Reader(const WorldAtlas& planet, const std::string& era_key)
        : atlas_(planet),
          p_(planet.physical),
          terrain_(planet),
          people_(worldgen::settle(planet, period_of(era_key))) {
        const std::size_t n = planet.cell_count();
        dry_.assign(n, 0);
        center_.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            dry_[i] =
                !is_ocean(static_cast<uint32_t>(i)) && p_.water_level_m[i] <= p_.elevation_m[i];
            center_[i] = on_sphere(static_cast<double>(p_.latitude_deg[i]),
                                   static_cast<double>(p_.longitude_deg[i]));
        }
        measure_sea_distance();
        follow_rivers();
        sort_deposits();
    }

    std::vector<uint32_t> region(uint32_t count,
                                 const std::optional<std::pair<double, double>>& start) const {
        std::vector<uint32_t> stamp(dry_.size(), 0u);
        uint32_t round = 0;
        std::vector<uint32_t> best;
        if (start) {
            const Vector at = on_sphere(start->first, start->second);
            uint32_t nearest = kNowhere;
            for (uint32_t i = 0; i < dry_.size(); ++i) {
                if (dry_[i] &&
                    (nearest == kNowhere || dot(center_[i], at) > dot(center_[nearest], at)))
                    nearest = i;
            }
            if (nearest != kNowhere)
                best = around(nearest, count, stamp, ++round);
        } else {
            // First what there is to find, then the best of it: two walks over the land.
            struct Candidate {
                uint32_t start = 0;
                int kinds = 0;
                double rural = 0.0;
            };
            std::vector<Candidate> candidates;
            double most = 0.0;
            for (uint32_t i = 0; i < dry_.size(); ++i) {
                if (!dry_[i])
                    continue;
                const std::vector<uint32_t> cells = around(i, count, stamp, ++round);
                if (cells.size() < count)
                    continue;
                Candidate candidate{i, 0, 0.0};
                uint32_t kinds = 0;
                for (const uint32_t c : cells) {
                    kinds |= kinds_of_[c];
                    candidate.rural += rural_people(c);
                }
                candidate.kinds = std::popcount(kinds);
                most = std::max(most, candidate.rural);
                candidates.push_back(candidate);
            }
            const Candidate* chosen = nullptr;
            for (const Candidate& c : candidates) {
                if (c.rural >= kPeopledEnough * most &&
                    (chosen == nullptr || c.kinds > chosen->kinds ||
                     (c.kinds == chosen->kinds && c.rural > chosen->rural)))
                    chosen = &c;
            }
            if (chosen != nullptr)
                best = around(chosen->start, count, stamp, ++round);
        }
        if (best.size() < count)
            throw std::invalid_argument(start ? "the land at the chosen start has room for " +
                                                    std::to_string(best.size()) +
                                                    " provinces, not " + std::to_string(count)
                                              : "no land on this planet has room for " +
                                                    std::to_string(count) + " provinces");
        std::sort(best.begin(), best.end());
        return best;
    }

    PlanetProvince province(uint32_t i) const {
        PlanetProvince out;
        out.cell = p_.cell[i];
        out.latitude_deg = p_.latitude_deg[i];
        out.longitude_deg = p_.longitude_deg[i];
        out.area_km2 = static_cast<float>(p_.area_km2[i]);
        out.elevation_m = p_.elevation_m[i];
        out.sea_distance_km = sea_distance_km_[i];
        survey(i, out);

        out.temperature_c = p_.temperature_c[i];
        out.precipitation_mm = p_.precipitation_mm[i];
        out.river_m3s = p_.discharge_m3s[i];
        out.river_access = static_cast<float>(
            std::clamp(std::log10(std::max(1e-3, static_cast<double>(out.river_m3s)) / kStreamM3s) /
                           std::log10(kGreatRiverM3s / kStreamM3s),
                       0.0, 1.0));
        out.closed_basin = closed_[i] != 0;
        out.river_mouth = p_.downstream[i] != kNowhere && is_ocean(p_.downstream[i]);
        out.snow_share = snow_share(i);
        out.snow_fed_share = rain_[i] > 0.0 ? static_cast<float>(snow_[i] / rain_[i]) : 0.0f;

        read_ground(i, out);
        out.land_quality = people_.land_quality[i];
        out.forest_share = people_.forest_share[i];
        out.city_people = people_.city_people[i];
        out.people = static_cast<float>(rural_people(i)) + people_.city_people[i];
        read_deposits(i, out);
        return out;
    }

   private:
    static const worldgen::Period& period_of(const std::string& era_key) {
        const auto& periods = worldgen::default_periods();
        for (const worldgen::Period& period : periods) {
            if (period.key == era_key)
                return period;
        }
        return periods.back();
    }

    bool is_ocean(uint32_t i) const {
        return p_.surface[i] == static_cast<uint8_t>(worldgen::Surface::ocean);
    }
    // Without the large towns, which live on food from far around.
    double rural_people(uint32_t i) const {
        return static_cast<double>(people_.farmers[i]) +
               static_cast<double>(people_.local_people[i]);
    }

    // Up to `count` dry cells that hang together, nearest first. Ring by ring, and by cell
    // within a ring, so the same start always gives the same land.
    std::vector<uint32_t> around(uint32_t start, uint32_t count, std::vector<uint32_t>& stamp,
                                 uint32_t round) const {
        std::vector<uint32_t> out{start};
        stamp[start] = round;
        for (std::size_t ring = 0; ring < out.size() && out.size() < count;) {
            const std::size_t end = out.size();
            for (; ring < end; ++ring) {
                for (const uint32_t next : terrain_.around(out[ring])) {
                    if (next == kNowhere || !dry_[next] || stamp[next] == round)
                        continue;
                    stamp[next] = round;
                    out.push_back(next);
                }
            }
            std::sort(out.begin() + static_cast<std::ptrdiff_t>(end), out.end());
        }
        out.resize(std::min<std::size_t>(out.size(), count));
        return out;
    }

    // The dry cell that a point belongs to: its own, or the nearest shore beside it.
    uint32_t owner(uint32_t cell, const Vector& at) const {
        if (dry_[cell])
            return cell;
        uint32_t nearest = kNowhere;
        for (const uint32_t n : terrain_.around(cell)) {
            if (n != kNowhere && dry_[n] &&
                (nearest == kNowhere || dot(center_[n], at) > dot(center_[nearest], at)))
                nearest = n;
        }
        return nearest;
    }

    void measure_sea_distance() {
        sea_distance_km_.assign(dry_.size(), kNever);
        std::vector<uint32_t> reached;
        for (uint32_t i = 0; i < dry_.size(); ++i) {
            if (is_ocean(i)) {
                sea_distance_km_[i] = 0.0f;
                reached.push_back(i);
            }
        }
        // To the middle of a cell on the coast is half a cell, and so on inland.
        const auto step = static_cast<float>(terrain_.cell_spacing_km());
        for (std::size_t k = 0; k < reached.size(); ++k) {
            const uint32_t i = reached[k];
            for (const uint32_t n : terrain_.around(i)) {
                if (n == kNowhere || sea_distance_km_[n] != kNever)
                    continue;
                sea_distance_km_[n] = is_ocean(i) ? 0.5f * step : sea_distance_km_[i] + step;
                reached.push_back(n);
            }
        }
    }

    float snow_share(uint32_t i) const {
        return std::clamp(p_.temperature_c[i] / kAllSnowBelowC, 0.0f, 1.0f);
    }

    // What falls upstream of every cell, how much of it as lasting snow, and whether
    // it ever reaches the sea.
    void follow_rivers() {
        const std::size_t n = dry_.size();
        rain_.resize(n);
        snow_.resize(n);
        std::vector<uint32_t> waiting(n, 0u), order;
        for (uint32_t i = 0; i < n; ++i) {
            rain_[i] = static_cast<double>(p_.precipitation_mm[i]) * p_.area_km2[i];
            snow_[i] = rain_[i] * static_cast<double>(snow_share(i));
            if (p_.downstream[i] != kNowhere)
                ++waiting[p_.downstream[i]];
        }
        for (uint32_t i = 0; i < n; ++i) {
            if (waiting[i] == 0)
                order.push_back(i);
        }
        for (std::size_t k = 0; k < order.size(); ++k) {
            const uint32_t to = p_.downstream[order[k]];
            if (to == kNowhere)
                continue;
            if (!is_ocean(to)) {
                rain_[to] += rain_[order[k]];
                snow_[to] += snow_[order[k]];
            }
            if (--waiting[to] == 0)
                order.push_back(to);
        }
        closed_.assign(n, 0);
        for (std::size_t k = order.size(); k-- > 0;) {
            const uint32_t i = order[k], to = p_.downstream[i];
            closed_[i] = to == kNowhere ? !is_ocean(i) : closed_[to];
        }
    }

    // Walks over the real ground of a province: how high it rises, and how long its
    // coast is. Ground in a sea cell, such as a headland, counts for the shore beside it.
    void survey(uint32_t cell, PlanetProvince& out) const {
        const Vector up = center_[cell];
        const double lat = static_cast<double>(p_.latitude_deg[cell]) * kDegree;
        const double lon = static_cast<double>(p_.longitude_deg[cell]) * kDegree;
        const Vector east{-std::sin(lon), std::cos(lon), 0.0};
        const Vector north{-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon),
                           std::cos(lat)};
        const double radius = atlas_.spec.planet.radius_km;
        const int reach = static_cast<int>(std::ceil(1.2 * terrain_.cell_spacing_km() / kSampleKm));
        const int width = 2 * reach + 1;

        struct Sample {
            uint32_t owner = kNowhere;
            bool sea = false;
        };
        std::vector<Sample> samples(static_cast<std::size_t>(width) *
                                    static_cast<std::size_t>(width));
        std::vector<double> heights;
        for (int row = 0; row < width; ++row) {
            for (int col = 0; col < width; ++col) {
                const double x = (col - reach) * kSampleKm / radius;
                const double y = (row - reach) * kSampleKm / radius;
                Vector at{up.x + x * east.x + y * north.x, up.y + x * east.y + y * north.y,
                          up.z + y * north.z};
                const double length = std::sqrt(dot(at, at));
                at = {at.x / length, at.y / length, at.z / length};
                const worldgen::GroundPoint ground =
                    terrain_.at_direction(at.x, at.y, at.z, kSampleKm, cell);
                Sample& sample =
                    samples[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) +
                            static_cast<std::size_t>(col)];
                sample.sea = ground.water == worldgen::Water::sea;
                if (sample.sea)
                    continue;
                sample.owner = owner(ground.cell, at);
                if (sample.owner == cell)
                    heights.push_back(ground.elevation_m);
            }
        }

        int shores = 0;
        for (std::size_t k = 0; k < samples.size(); ++k) {
            const auto shore = [&](const Sample& other) {
                return samples[k].sea != other.sea &&
                       (samples[k].sea ? other.owner : samples[k].owner) == cell;
            };
            const auto w = static_cast<std::size_t>(width);
            shores += (k + 1) % w != 0 && shore(samples[k + 1]) ? 1 : 0;
            shores += k + w < samples.size() && shore(samples[k + w]) ? 1 : 0;
        }
        // Steps along a grid make a slanted line longer, by 4 / pi over all directions.
        out.coast_km = static_cast<float>(shores * kSampleKm * 0.785398);

        // Without the highest and lowest twentieth, one peak does not make a province alpine.
        if (!heights.empty()) {
            std::sort(heights.begin(), heights.end());
            const std::size_t cut = heights.size() / 20;
            out.roughness = static_cast<float>(std::clamp(
                (heights[heights.size() - 1 - cut] - heights[cut]) / kAlpineReliefM, 0.0, 1.0));
        }
    }

    void read_ground(uint32_t i, PlanetProvince& out) const {
        const uint16_t setting = p_.setting[i];
        const auto rock = static_cast<Rock>(p_.rock[i]);
        const auto boundary = static_cast<worldgen::Boundary>(p_.boundary[i]);
        const bool layered = rock == Rock::sandstone || rock == Rock::limestone;

        if ((setting & worldgen::kVolcanicArc) != 0)
            out.tectonic_context = TectonicContext::Subduction;
        else if ((setting & worldgen::kHotSpot) != 0)
            out.tectonic_context = TectonicContext::HotSpot;
        else if ((setting & (worldgen::kRift | worldgen::kSpreadingRidge)) != 0)
            out.tectonic_context = TectonicContext::RiftZone;
        else if ((setting & worldgen::kMountainBelt) != 0)
            out.tectonic_context = TectonicContext::ContinentalCollision;
        else if (boundary == worldgen::Boundary::transform)
            out.tectonic_context = TectonicContext::TransformFault;
        else if ((setting & worldgen::kMargin) != 0)
            out.tectonic_context = TectonicContext::PassiveMargin;
        else if (layered)
            out.tectonic_context = TectonicContext::SedimentaryBasin;
        else
            out.tectonic_context = TectonicContext::CratonInterior;

        const float age = p_.rock_age_myr[i];
        switch (rock) {
            case Rock::shield:
                out.rock_type = RockType::Mixed;  // granite and gneiss
                out.geology_type = GeologyType::GraniteShield;
                break;
            case Rock::folded:
                out.rock_type = RockType::Metamorphic;
                // Greenstone is what is left of belts from before 2,500 million years ago.
                out.geology_type =
                    age > 2500.0f ? GeologyType::GreenstoneBelt : GeologyType::MetamorphicCore;
                break;
            case Rock::volcanic:
                out.rock_type = RockType::Igneous;
                out.geology_type = (setting & worldgen::kVolcanicArc) != 0
                                       ? GeologyType::VolcanicArc
                                       : GeologyType::BasalticPlateau;
                break;
            case Rock::sea_floor:
                out.rock_type = RockType::Igneous;
                out.geology_type = GeologyType::BasalticPlateau;
                break;
            case Rock::sandstone:
                out.rock_type = RockType::Sedimentary;
                out.geology_type = (setting & worldgen::kRiverGravel) != 0
                                       ? GeologyType::AlluvialFill
                                       : GeologyType::SedimentarySequence;
                break;
            case Rock::limestone:
                out.rock_type = RockType::Sedimentary;
                out.geology_type = GeologyType::CarbonateSequence;
                // Caves take rain to dissolve them.
                out.karst = p_.precipitation_mm[i] > 500.0f;
                break;
        }

        // The game's scale: quiet interiors under 0.1, plate edges 0.3 to 0.9. Plates close
        // or part by up to some 10 cm a year.
        const bool active = boundary != worldgen::Boundary::none ||
                            (setting & (worldgen::kVolcanicArc | worldgen::kMountainBelt |
                                        worldgen::kRift | worldgen::kHotSpot)) != 0;
        out.tectonic_stress =
            active ? std::min(0.9f, 0.3f + 0.06f * std::abs(p_.closing_rate_cm_per_year[i]))
                   : 0.05f;
        // From 1 for new rock to 4.5 for the oldest shields, about 3,500 million years.
        out.plate_age = 1.0f + 3.5f * std::min(1.0f, age / 3500.0f);
    }

    // What the game takes from a kind of deposit: what it is named for, or else the first
    // of its by-products that the game knows.
    struct Mined {
        bool known = false;
        ResourceType type = ResourceType::IronOre;
        float grade = 0.0f;       // of a by-product; 0: the deposit's own
        double best_grade = 1.0;  // in the richest kind of deposit there is
    };

    void sort_deposits() {
        static const std::map<std::string, ResourceType> kResources = {
            {"iron", ResourceType::IronOre},
            {"copper", ResourceType::Copper},
            {"aluminium", ResourceType::Bauxite},
            {"lithium", ResourceType::Lithium},
            {"coal", ResourceType::Coal},
            {"oil", ResourceType::CrudeOil},
            {"gas", ResourceType::NaturalGas},
            {"gold", ResourceType::Gold},
            {"uranium", ResourceType::Uranium},
            {"potash", ResourceType::Potash},
            {"platinum_group", ResourceType::PlatinumGroupMetals},
        };
        std::map<std::string, double> best_grade;
        for (const worldgen::DepositType& type : atlas_.deposit_types) {
            best_grade[type.commodity] = std::max(best_grade[type.commodity], type.grade);
            for (const worldgen::ByProduct& also : type.by_products)
                best_grade[also.commodity] = std::max(best_grade[also.commodity], also.grade);
        }
        for (const worldgen::DepositType& type : atlas_.deposit_types) {
            Mined mined;
            const auto take = [&](const std::string& commodity, double grade) {
                const auto found = kResources.find(commodity);
                if (mined.known || found == kResources.end())
                    return;
                mined = {true, found->second, static_cast<float>(grade), best_grade.at(commodity)};
            };
            take(type.commodity, 0.0);
            for (const worldgen::ByProduct& also : type.by_products)
                take(also.commodity, also.grade);
            mined_.push_back(mined);
        }

        deposits_of_.resize(dry_.size());
        kinds_of_.assign(dry_.size(), 0u);
        for (uint32_t d = 0; d < atlas_.deposits.size(); ++d) {
            const Mined& mined = mined_[atlas_.deposits.type[d]];
            const uint32_t to =
                owner(atlas_.deposits.cell[d],
                      on_sphere(atlas_.deposits.latitude_deg[d], atlas_.deposits.longitude_deg[d]));
            if (!mined.known || to == kNowhere)
                continue;
            deposits_of_[to].push_back(d);
            kinds_of_[to] |= 1u << static_cast<uint32_t>(mined.type);
        }
    }

    void read_deposits(uint32_t i, PlanetProvince& out) const {
        const worldgen::DepositLayer& all = atlas_.deposits;
        for (const uint32_t d : deposits_of_[i]) {
            const Mined& mined = mined_[all.type[d]];
            const double grade =
                static_cast<double>(mined.grade > 0.0f ? mined.grade : all.grade[d]);
            ResourceDeposit deposit{};
            deposit.type = mined.type;
            deposit.quantity = all.ore_tonnes[d];
            deposit.unit = StockUnit::Tonnes;
            // 0.7 for ore as good as the best kind usually is, and 0.5 more or less for
            // every tenfold: ten times poorer ore takes that much more work.
            deposit.quality = static_cast<float>(
                std::clamp(0.7 + 0.5 * std::log10(grade / mined.best_grade), 0.05, 1.0));
            deposit.depth = all.depth_m[d] / (all.depth_m[d] + kMiddleDepthM);
            // Flat land is easy to reach, mountains are hard and the sea floor hardest. The
            // old generator drew 0.3 to 0.8 at random.
            deposit.accessibility = is_ocean(all.cell[d]) ? 0.3f : 0.8f - 0.5f * out.roughness;
            out.deposits.push_back(deposit);
        }

        // Stone and sand for building and smelting: pure limestone, sandstone, or what lies
        // on top of older rock.
        const auto rock = static_cast<Rock>(p_.rock[i]);
        const float stone = rock == Rock::limestone     ? 0.9f
                            : rock == Rock::sandstone   ? 0.7f
                            : p_.sediment_km[i] > 0.05f ? 0.5f
                                                        : 0.0f;
        if (stone > 0.0f)
            add_common(ResourceType::LimestoneSilica, 1.0e9, stone, out);
        // About 10,000 tonnes of wood stand on a km2 of grown forest.
        if (out.forest_share > 0.01f)
            add_common(
                ResourceType::Timber,
                1.0e4 * static_cast<double>(out.area_km2) * static_cast<double>(out.forest_share),
                0.4f + 0.5f * out.forest_share, out);
        for (std::size_t k = 0; k < out.deposits.size(); ++k)
            out.deposits[k].id = static_cast<uint32_t>(k);
    }

    static void add_common(ResourceType type, double tonnes, float quality, PlanetProvince& out) {
        ResourceDeposit deposit{};
        deposit.type = type;
        deposit.quantity = tonnes;
        deposit.unit = StockUnit::Tonnes;
        deposit.quality = quality;
        deposit.accessibility = 0.8f - 0.5f * out.roughness;
        out.deposits.push_back(deposit);
    }

    const WorldAtlas& atlas_;
    const PhysicalLayer& p_;
    worldgen::Terrain terrain_;
    worldgen::Habitation people_;
    std::vector<uint8_t> dry_;  // land that is not under a lake
    std::vector<Vector> center_;
    std::vector<float> sea_distance_km_;
    std::vector<double> rain_, snow_;
    std::vector<uint8_t> closed_;
    std::vector<std::vector<uint32_t>> deposits_of_;
    std::vector<Mined> mined_;        // in step with the planet's deposit types
    std::vector<uint32_t> kinds_of_;  // per cell: 1 << ResourceType
};

}  // namespace

PlanetRegion::PlanetRegion(const worldgen::WorldAtlas& planet, uint32_t province_count,
                           const std::optional<std::pair<double, double>>& start,
                           const std::string& era_key) {
    if (planet.spec.base_resolution != static_cast<int>(kPlanetResolution))
        throw std::invalid_argument(
            "the planet has resolution " + std::to_string(planet.spec.base_resolution) +
            "; a province is a cell at resolution " + std::to_string(kPlanetResolution));
    if (province_count == 0)
        throw std::invalid_argument("a world needs at least one province");
    const Reader reader(planet, era_key);
    for (const uint32_t cell : reader.region(province_count, start))
        provinces_.push_back(reader.province(cell));
}

}  // namespace econlife
