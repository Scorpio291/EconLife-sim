// Single places inside a cell: where exactly a town or village stands.

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <utility>

#include "grid.h"
#include "random.h"
#include "worldgen/habitation.h"

namespace worldgen {

namespace {

// Market towns stand close enough to walk there and back in a day.
constexpr double kMarketKm2 = 540.0;
// A mine that would be empty sooner is not worth a town.
constexpr double kMineYears = 50.0;
constexpr double kMostMiners = 0.5;  // of those in a cell who don't farm
constexpr double kFewest = 20.0;
constexpr double kVillageFields = 0.6;    // farmland around a village
constexpr double kVillageDensity = 0.25;  // against a town's: gardens and yards
constexpr std::size_t kMostVillages = 2000;
constexpr double kLookKm = 0.4;  // detail at which a site is judged

// How good a spot is to live on: dry, level, by a river or a sheltered shore.
double site_score(const GroundPoint& g) {
    if (g.water != Water::none)
        return -100.0;
    double score = -9.0 * g.slope;
    if (g.river_discharge_m3s > 0.0) {
        const double off = g.river_distance_km - 0.5 * g.river_width_km;
        score += (0.5 + 0.6 * std::log10(1.0 + g.river_discharge_m3s)) *
                 std::exp(-off * off / (1.5 * 1.5));
    }
    score += 1.2 * g.near_sea * std::exp(-std::max(0.0, g.elevation_m) / 25.0);
    if (g.elevation_m < 2.0 && g.near_sea > 0.0)
        score -= 1.0;  // floods
    return score;
}

Vec3 direction(double latitude_deg, double longitude_deg) {
    const double lat = latitude_deg * kPi / 180.0, lng = longitude_deg * kPi / 180.0;
    return {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
}
double latitude(const Vec3& v) {
    return std::asin(std::clamp(v.z, -1.0, 1.0)) * 180.0 / kPi;
}
double longitude(const Vec3& v) {
    return std::atan2(v.y, v.x) * 180.0 / kPi;
}

// The best of some points in a cell. The same for every period.
Vec3 choose_site(const Terrain& terrain, uint32_t cell, uint64_t index, int tries,
                 const std::vector<Vec3>& taken, const Magic* magic) {
    const WorldAtlas& atlas = terrain.atlas();
    const PhysicalLayer& p = atlas.physical;
    const uint64_t seed = atlas.spec.seed, home = p.cell[cell];
    const Vec3 centre = direction(static_cast<double>(p.latitude_deg[cell]),
                                  static_cast<double>(p.longitude_deg[cell]));
    const Vec3 east = normalized(
        cross(std::abs(centre.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0}, centre));
    const Vec3 north = cross(centre, east);
    const double reach =
        0.6 * std::sqrt(2.0 * p.area_km2[cell] / std::sqrt(3.0)) / atlas.spec.planet.radius_km;
    const double apart = std::sqrt(p.area_km2[cell] / static_cast<double>(index + 1));
    Vec3 best = centre;
    double best_score = -1.0e9;
    const int most = 60 * tries;
    for (int k = 0, tried = 0; k < most && tried < tries; ++k) {
        const uint64_t draw = index * 1000 + static_cast<uint64_t>(k);
        const double r = reach * std::sqrt(random_unit(seed, Stage::places, home, 2 * draw));
        const double turn = 2.0 * kPi * random_unit(seed, Stage::places, home, 2 * draw + 1);
        const Vec3 at =
            normalized(centre + east * (r * std::cos(turn)) + north * (r * std::sin(turn)));
        if (cell_at(latitude(at), longitude(at), atlas.spec.base_resolution) != home)
            continue;
        // Nobody settles where nothing grows, or where little does if there is better.
        const double food =
            magic != nullptr ? std::min(1.0, magic->at(at.x, at.y, at.z, cell).food_yield) : 1.0;
        if (food <= 0.0)
            continue;
        const GroundPoint ground = terrain.at_direction(at.x, at.y, at.z, kLookKm, cell);
        // Where most of a cell is water, people look longer for land.
        if (ground.water == Water::none)
            ++tried;
        double score = site_score(ground) + 2.0 * std::log(food);
        double nearest = apart;
        for (const Vec3& other : taken) {
            const Vec3 line = other - at;
            nearest = std::min(nearest, atlas.spec.planet.radius_km * std::sqrt(dot(line, line)));
        }
        score += 2.0 * std::log(std::max(0.02, nearest / apart));
        if (score > best_score) {
            best_score = score;
            best = at;
        }
    }
    return best;
}

double built_radius_km(double people, double density) {
    return std::sqrt(people / density / kPi);
}

}  // namespace

// Names are put together from the sounds of a region, so neighbours sound alike.
std::string place_name(uint64_t seed, uint64_t id, double x, double y, double z) {
    struct Tongue {
        std::array<const char*, 12> first;
        std::array<const char*, 8> middle;
        std::array<const char*, 12> last;
    };
    static constexpr std::array<Tongue, 5> kTongues = {{
        {{"Bran", "Ald", "Har", "Wes", "Thorn", "Ash", "Ket", "Mel", "Row", "Stan", "El", "Dun"},
         {"", "", "", "ing", "er", "a", "en", "s"},
         {"ton", "ford", "wick", "ham", "by", "ley", "stead", "mouth", "dale", "worth", "field",
          "gate"}},
        {{"Val", "Mon", "Cor", "San", "Ter", "Bel", "Por", "Riv", "Al", "Mar", "Cas", "Lun"},
         {"", "a", "i", "ta", "de", "e", "ra", "o"},
         {"vera", "tello", "dona", "lia", "nova", "ria", "mare", "gosa", "zano", "tina", "sco",
          "vento"}},
        {{"Ka", "To", "Shi", "Mi", "Ha", "Na", "Ya", "Ki", "Su", "Fu", "O", "Ta"},
         {"", "ka", "ri", "mo", "na", "shi", "ma", "wa"},
         {"gawa", "yama", "moto", "saki", "hara", "shima", "mura", "oka", "zawa", "no", "tani",
          "bashi"}},
        {{"Dra", "Vol", "Kras", "Nov", "Zel", "Bor", "Mir", "Tar", "Ros", "Gor", "Ust", "Lub"},
         {"", "o", "i", "en", "e", "a", "is", "ov"},
         {"grad", "sk", "vo", "pol", "nik", "mir", "gorod", "vina", "nitsa", "yansk", "burg",
          "lov"}},
        {{"Ab", "Zan", "Kum", "Sah", "Ou", "Tim", "Bar", "Jal", "Ghan", "Mas", "Nur", "Dar"},
         {"", "a", "ba", "i", "u", "ma", "da", "e"},
         {"bad", "kesh", "ouna", "ara", "iya", "dou", "har", "mat", "zir", "kano", "abi", "stan"}},
    }};
    const Vec3 p = Vec3{x, y, z} * 4.0;
    double best = -10.0;
    std::size_t tongue = 0;
    for (std::size_t k = 0; k < kTongues.size(); ++k) {
        const double v =
            fractal_noise(seed, Stage::names, p + Vec3{7.3 * static_cast<double>(k), 0.0, 0.0}, 3);
        if (v > best) {
            best = v;
            tongue = k;
        }
    }
    const Tongue& t = kTongues[tongue];
    const auto pick = [&](uint64_t part, std::size_t count) {
        return static_cast<std::size_t>(random_u64(seed, Stage::names, id, part) % count);
    };
    return std::string(t.first[pick(1, t.first.size())]) + t.middle[pick(2, t.middle.size())] +
           t.last[pick(3, t.last.size())];
}

Places::Places(const Terrain& terrain, Habitation habitation)
    : terrain_(&terrain), people_(std::move(habitation)) {
    const WorldAtlas& atlas = terrain.atlas();
    const DepositLayer& d = atlas.deposits;
    std::vector<uint8_t> useful(atlas.deposit_types.size(), 0);
    for (std::size_t t = 0; t < useful.size(); ++t) {
        for (const std::string& s : people_.period.sought)
            useful[t] = useful[t] != 0 || atlas.deposit_types[t].commodity == s ? 1 : 0;
    }
    mines_.resize(atlas.cell_count());
    for (uint32_t i = 0; i < d.size(); ++i) {
        if (useful[d.type[i]] != 0 &&
            static_cast<double>(d.depth_m[i]) <= people_.period.mine_depth_m &&
            atlas.physical.surface[d.cell[i]] != static_cast<uint8_t>(Surface::ocean) &&
            people_.local_people[d.cell[i]] > 0.0f)
            mines_[d.cell[i]].push_back(i);
    }
}

Place Places::find_city(uint32_t cell) const {
    const WorldAtlas& atlas = terrain_->atlas();
    const Vec3 at = choose_site(*terrain_, cell, 0, 16, {}, people_.magic.get());
    Place out;
    out.id = mix(atlas.physical.cell[cell]);
    out.kind = Place::Kind::city;
    out.cell = cell;
    out.latitude_deg = latitude(at);
    out.longitude_deg = longitude(at);
    out.population = static_cast<double>(people_.city_people[cell]);
    out.radius_km = built_radius_km(out.population, people_.period.town_density);
    out.name = place_name(atlas.spec.seed, out.id, at.x, at.y, at.z);
    return out;
}

const Place& Places::city(uint32_t cell) {
    const auto known = cities_.find(cell);
    return known != cities_.end() ? known->second
                                  : cities_.emplace(cell, find_city(cell)).first->second;
}

std::vector<Place> Places::cities_wider_than(double radius_km, const std::vector<uint32_t>& cells) {
    const double people = kPi * radius_km * radius_km * people_.period.town_density;
    const double wide = 0.3 * terrain_->cell_spacing_km();
    const double wide_people = kPi * wide * wide * people_.period.town_density;
    std::vector<uint32_t> wanted;
    for (const uint32_t c : cells) {
        if (static_cast<double>(people_.city_people[c]) >= std::max(kFewest, people))
            wanted.push_back(c);
    }
    for (uint32_t c = 0; c < people_.city_people.size(); ++c) {
        if (static_cast<double>(people_.city_people[c]) >= std::max(people, wide_people))
            wanted.push_back(c);
    }
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    std::vector<Place> out;
    for (const uint32_t c : wanted)
        out.push_back(city(c));
    return out;
}

const std::vector<Place>& Places::in_cell(uint32_t cell) {
    const auto known = done_.find(cell);
    if (known != done_.end())
        return known->second;
    std::vector<Place>& out = done_[cell];
    const WorldAtlas& atlas = terrain_->atlas();
    const uint64_t seed = atlas.spec.seed, home = atlas.physical.cell[cell];
    const Period& period = people_.period;
    const auto farmers = static_cast<double>(people_.farmers[cell]);
    auto local = static_cast<double>(people_.local_people[cell]);
    if (farmers < 1.0)
        return out;

    const Place first = city(cell);
    std::vector<Vec3> taken = {direction(first.latitude_deg, first.longitude_deg)};
    if (first.population >= kFewest)
        out.push_back(first);

    // Mines, the richest first, as long as there is food for the miners.
    const DepositLayer& d = atlas.deposits;
    std::vector<uint32_t> mines = mines_[cell];
    std::sort(mines.begin(), mines.end(), [&](uint32_t a, uint32_t b) {
        return d.ore_tonnes[a] != d.ore_tonnes[b] ? d.ore_tonnes[a] > d.ore_tonnes[b] : a < b;
    });
    double food = kMostMiners * local;
    for (const uint32_t m : mines) {
        const double people = std::min(
            0.5 * food, d.ore_tonnes[m] / kMineYears / period.ore_per_miner * kPeoplePerWorker);
        if (people < kFewest)
            continue;
        food -= people;
        local -= people;
        const Vec3 at = direction(d.latitude_deg[m], d.longitude_deg[m]);
        Place place;
        place.id = mix(mix(home) ^ random_u64(seed, Stage::places, d.type[m],
                                              static_cast<uint64_t>(d.ore_tonnes[m])));
        place.kind = Place::Kind::mine;
        place.cell = cell;
        place.deposit = m;
        place.latitude_deg = d.latitude_deg[m];
        place.longitude_deg = d.longitude_deg[m];
        place.population = people;
        place.radius_km = built_radius_km(people, 0.5 * period.town_density);
        place.name = place_name(seed, place.id, at.x, at.y, at.z);
        out.push_back(std::move(place));
    }

    // Market towns, then villages. Sites are taken in the same order in every
    // period, so a village stays where it is when the land fills up.
    const double farmland =
        static_cast<double>(people_.farmland_share[cell]) * atlas.physical.area_km2[cell];
    const auto towns = static_cast<std::size_t>(std::max(
        1.0, std::round(std::min(atlas.physical.area_km2[cell], 4.0 * farmland) / kMarketKm2)));
    const double village = kVillageFields * kPi * period.walk_km * period.walk_km /
                           period.km2_per_worker * kPeoplePerWorker;
    const auto villages = static_cast<std::size_t>(
        std::clamp(std::round(farmers / village), 1.0, static_cast<double>(kMostVillages)));
    std::vector<double> size(towns + villages);
    for (std::size_t k = 0; k < size.size(); ++k) {
        // Some grow to several times the size of others.
        const double a = random_unit(seed, Stage::places, mix(home ^ k), 1);
        const double b = random_unit(seed, Stage::places, mix(home ^ k), 2);
        size[k] = std::exp(1.4 * (a + b - 1.0));
    }
    const auto middle = size.begin() + static_cast<std::ptrdiff_t>(towns);
    const double town_sum = std::accumulate(size.begin(), middle, 0.0);
    const double village_sum = std::accumulate(middle, size.end(), 0.0);
    for (std::size_t k = 0; k < size.size(); ++k) {
        const bool town = k < towns;
        const Vec3 at = choose_site(*terrain_, cell, k + 1, 5, taken, people_.magic.get());
        taken.push_back(at);
        Place place;
        place.id = mix(mix(home) ^ (k + 1));
        place.kind = town ? Place::Kind::market_town : Place::Kind::village;
        place.cell = cell;
        place.latitude_deg = latitude(at);
        place.longitude_deg = longitude(at);
        place.population = town ? local * size[k] / town_sum : farmers * size[k] / village_sum;
        place.radius_km =
            built_radius_km(place.population, period.town_density * (town ? 0.6 : kVillageDensity));
        place.name = place_name(seed, place.id, at.x, at.y, at.z);
        out.push_back(std::move(place));
    }
    return out;
}

std::vector<Place> Places::cities(std::size_t most) {
    std::vector<uint32_t> cells;
    for (uint32_t i = 0; i < people_.city_people.size(); ++i) {
        if (static_cast<double>(people_.city_people[i]) >= kFewest)
            cells.push_back(i);
    }
    std::sort(cells.begin(), cells.end(), [&](uint32_t a, uint32_t b) {
        return people_.city_people[a] != people_.city_people[b]
                   ? people_.city_people[a] > people_.city_people[b]
                   : a < b;
    });
    if (cells.size() > most)
        cells.resize(most);
    std::vector<Place> out;
    out.reserve(cells.size());
    for (const uint32_t c : cells)
        out.push_back(city(c));
    return out;
}

}  // namespace worldgen
