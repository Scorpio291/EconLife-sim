// The generator as called from the browser viewer. Built by build.sh with
// Emscripten; not part of the normal build.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "worldgen/generator.h"
#include "worldgen/habitation.h"
#include "worldgen/hexagons.h"
#include "worldgen/magic.h"
#include "worldgen/map_image.h"
#include "worldgen/network.h"
#include "worldgen/origin.h"

namespace {
worldgen::WorldAtlas g_atlas;
std::optional<worldgen::Terrain> g_terrain;
worldgen::MapImage g_image;
std::vector<float> g_deposits;
std::optional<worldgen::Places> g_people;  // none on an empty planet

std::optional<worldgen::Ways> g_ways;
std::shared_ptr<const worldgen::Magic> g_magic;  // none unless it is asked for

worldgen::Places* people() {
    return g_people ? &*g_people : nullptr;
}

worldgen::Ways* ways() {
    return g_ways ? &*g_ways : nullptr;
}

worldgen::Layers layers() {
    return {people(), ways(), g_magic.get()};
}

// Names hold only letters, so they need no escaping.
void write_places(std::ostream& out, const std::vector<worldgen::Place>& places) {
    out << '[';
    const char* mark = "";
    for (const worldgen::Place& p : places) {
        out.precision(9);
        out << mark << "[\"" << p.name << "\"," << p.latitude_deg << ',' << p.longitude_deg << ','
            << std::llround(p.population) << ',' << static_cast<int>(p.kind) << ','
            << (p.deposit == worldgen::kNowhere ? -1 : static_cast<long>(p.deposit)) << ']';
        mark = ",";
    }
    out << ']';
}
std::string g_text;
std::vector<uint8_t> g_people_bytes;
constexpr const char* kFolder = "/planet";  // in the module's own memory, not on a disk

void forget() {
    g_ways.reset();
    g_people.reset();
    g_magic.reset();
    g_terrain.reset();
}

// The craters on land that stand out most, the deepest first: latitude, longitude and width.
void write_craters(std::ostream& out) {
    const worldgen::CraterLayer& c = g_atlas.craters;
    std::vector<std::size_t> dry;
    for (std::size_t k = 0; k < c.size(); ++k)
        if (g_atlas.physical.surface[c.cell[k]] != static_cast<uint8_t>(worldgen::Surface::ocean) &&
            !std::isfinite(c.mud_m[k]))
            dry.push_back(k);
    std::stable_sort(dry.begin(), dry.end(), [&](std::size_t a, std::size_t b) {
        return c.left[a] * c.depth_m[a] > c.left[b] * c.depth_m[b];
    });
    out << ",\"craters\":[";
    for (std::size_t i = 0; i < std::min<std::size_t>(4, dry.size()); ++i)
        out << (i > 0 ? ",[" : "[") << c.latitude_deg[dry[i]] << ',' << c.longitude_deg[dry[i]]
            << ',' << c.across_km[dry[i]] << ']';
    out << ']';
}

std::string planet_json() {
    const worldgen::PlanetSummary& s = g_atlas.summary;
    std::ostringstream out;
    out << "{\"cells\":" << g_atlas.cell_count() << ",\"plates\":" << g_atlas.plates.size()
        << ",\"surface\":" << s.surface_area_km2 << ",\"land\":" << s.land_fraction
        << ",\"highest\":" << s.max_elevation_m << ",\"deepest\":" << s.min_elevation_m
        << ",\"mean_land\":" << s.mean_land_elevation_m << ",\"warmth\":" << s.mean_temperature_c
        << ",\"rain\":" << s.mean_land_precipitation_mm << ",\"river\":" << s.largest_river_m3s
        << ",\"inland\":" << s.inland_drainage_fraction
        << ",\"radius\":" << g_atlas.spec.planet.radius_km;
    write_craters(out);
    out << ",\"deposits\":" << g_atlas.deposits.size() << ",\"hash\":\"" << std::hex
        << worldgen::content_hash(g_atlas) << "\"}";
    return out.str();
}

// What people have made of a planet, as bytes for another copy of this same program.
class Writer {
   public:
    explicit Writer(std::vector<uint8_t>& to) : to_(to) { to_.clear(); }
    template <typename T>
    void value(const T& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* from = reinterpret_cast<const uint8_t*>(&v);
        to_.insert(to_.end(), from, from + sizeof(T));
    }
    template <typename T>
    void list(const std::vector<T>& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        value(static_cast<uint64_t>(v.size()));
        const auto* from = reinterpret_cast<const uint8_t*>(v.data());
        to_.insert(to_.end(), from, from + v.size() * sizeof(T));
    }

   private:
    std::vector<uint8_t>& to_;
};
class Reader {
   public:
    Reader(const uint8_t* from, std::size_t size) : from_(from), left_(size) {}
    template <typename T>
    void value(T& v) {
        take(&v, sizeof(T));
    }
    template <typename T>
    void list(std::vector<T>& v) {
        uint64_t size = 0;
        value(size);
        if (size > left_ / sizeof(T))
            throw worldgen::WorldGenError("the stored people are cut short");
        v.resize(static_cast<std::size_t>(size));
        take(v.data(), v.size() * sizeof(T));
    }
    bool done() const { return left_ == 0; }

   private:
    void take(void* to, std::size_t size) {
        if (size > left_)
            throw worldgen::WorldGenError("the stored people are cut short");
        std::memcpy(to, from_, size);
        from_ += size;
        left_ -= size;
    }
    const uint8_t* from_;
    std::size_t left_;
};
template <typename Pass, typename People, typename Ways>
void pass_people(Pass& pass, People& h, Ways& n) {
    pass.list(h.land_quality);
    pass.list(h.farmland_share);
    pass.list(h.forest_share);
    pass.list(h.farmers);
    pass.list(h.local_people);
    pass.list(h.city_people);
    pass.value(h.population);
    pass.value(h.fed);
    pass.value(h.good_land_km2);
    pass.list(n.legs);
    pass.value(n.main_road_km);
    pass.value(n.motorway_km);
    pass.value(n.railway_km);
}

// The largest cities and the sums, for the panel beside the globe.
std::string people_json() {
    const worldgen::Habitation& h = g_people->habitation();
    const worldgen::Network& n = g_ways->network();
    double farmers = 0.0, towns = 0.0, farmland = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < h.farmers.size(); ++i) {
        farmers += static_cast<double>(h.farmers[i]);
        farmland += static_cast<double>(h.farmland_share[i]) * g_atlas.physical.area_km2[i];
        if (h.city_people[i] >= 10000.0f) {
            towns += static_cast<double>(h.city_people[i]);
            ++count;
        }
    }
    std::ostringstream out;
    out << "{\"people\":" << h.population << ",\"farmers\":" << farmers << ",\"towns\":" << towns
        << ",\"count\":" << count << ",\"farmland\":" << farmland << ",\"roads\":" << n.main_road_km
        << ",\"motorways\":" << n.motorway_km << ",\"rails\":" << n.railway_km << ",\"cities\":";
    write_places(out, g_people->cities(1500));
    out << '}';
    return out.str();
}
}  // namespace

extern "C" {

// Returns 1 and keeps the planet, or returns 0 and leaves the reason in wg_text().
int wg_generate(const char* spec_json) {
    try {
        forget();
        g_atlas = worldgen::generate(worldgen::spec_from_json(spec_json));
        g_terrain.emplace(g_atlas);
        g_text = planet_json();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// What follows from a planet's causes, as JSON in wg_text(). Makes nothing. Returns 0 and the
// reason where no such planet can be made.
int wg_follow(const char* spec_json) {
    try {
        const worldgen::WorldSpec spec = worldgen::spec_from_json(spec_json);
        const worldgen::Followed f = worldgen::follow(spec.origin.value(), spec);
        const worldgen::PlanetSpec& p = f.planet;
        std::ostringstream out;
        out << "{\"radius\":" << p.radius_km << ",\"gravity\":" << p.surface_gravity_ms2
            << ",\"air\":" << p.air_bar << ",\"day\":" << p.day_hours << ",\"year\":" << p.year_days
            << ",\"light\":"
            << p.star_luminosity_solar / (p.solar_distance_au * p.solar_distance_au)
            << ",\"moons\":[";
        const char* mark = "";
        for (const worldgen::Moon& m : f.moons) {
            out << mark << "{\"mass\":" << m.mass << ",\"away\":" << m.away_km
                << ",\"month\":" << m.month_days << '}';
            mark = ",";
        }
        out << "]}";
        g_text = out.str();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// Writes the kept planet as files in /planet; the page takes them from there and deletes
// them.
int wg_save() {
    try {
        worldgen::save_atlas(g_atlas, kFolder);
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// Opens the planet that the page has put in /planet. As wg_generate(), but at once.
int wg_open() {
    try {
        forget();
        g_atlas = worldgen::load_atlas(kFolder);
        g_terrain.emplace(g_atlas);
        g_text = planet_json();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// The settled people and their roads as bytes, for wg_open_people(). Returns how many
// there are; wg_people_bytes() tells where.
uint32_t wg_save_people() {
    g_people_bytes.clear();
    if (!g_people)
        return 0;
    Writer out(g_people_bytes);
    pass_people(out, g_people->habitation(), g_ways->network());
    return static_cast<uint32_t>(g_people_bytes.size());
}
// Room for that many bytes.
uint8_t* wg_people_bytes(uint32_t size) {
    if (size != 0)
        g_people_bytes.resize(size);
    return g_people_bytes.data();
}
// As wg_settle(), from the bytes in wg_people_bytes(). Magic has to be as it was then.
int wg_open_people(const char* period) {
    try {
        g_ways.reset();
        g_people.reset();
        worldgen::Habitation h;
        worldgen::Network n;
        h.period = worldgen::period_named(worldgen::default_periods(), period);
        h.magic = g_magic;
        Reader in(g_people_bytes.data(), g_people_bytes.size());
        pass_people(in, h, n);
        for (const std::vector<float>* column :
             {&h.land_quality, &h.farmland_share, &h.forest_share, &h.farmers, &h.local_people,
              &h.city_people}) {
            if (column->size() != g_atlas.cell_count())
                throw worldgen::WorldGenError("the stored people live on another planet");
        }
        if (!in.done())
            throw worldgen::WorldGenError("the stored people are not whole");
        g_people.emplace(g_terrain.value(), std::move(h));
        g_ways.emplace(*g_people, std::move(n));
        g_people_bytes = {};
        g_text = people_json();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

const char* wg_text() {
    return g_text.c_str();
}

// Fills the kept planet with magic, or takes it away. People don't notice until they
// are settled again. Returns the zones as JSON.
const char* wg_enchant(int on) {
    g_ways.reset();
    g_people.reset();
    g_magic.reset();
    std::ostringstream out;
    out.precision(8);
    out << '[';
    if (on != 0) {
        g_magic = std::make_shared<worldgen::Magic>(worldgen::enchant(g_atlas));
        const char* mark = "";
        for (const worldgen::MagicZone& z : g_magic->zones()) {
            const worldgen::MagicZoneKind& kind = g_magic->rules().zones[z.kind];
            out << mark << "[\"" << z.name << "\"," << z.latitude_deg << ',' << z.longitude_deg
                << ',' << z.radius_km << ",\"" << kind.name << "\"," << kind.inside.food_yield
                << ',' << kind.inside.travel_effort << ']';
            mark = ",";
        }
    }
    out << ']';
    g_text = out.str();
    return g_text.c_str();
}

// Peoples the kept planet; an empty key empties it. Returns 1 and a summary with the
// largest cities in wg_text(), or 0 and the reason.
int wg_settle(const char* period) {
    try {
        g_ways.reset();
        g_people.reset();
        g_text = "null";
        if (std::string(period).empty())
            return 1;
        g_people.emplace(
            g_terrain.value(),
            worldgen::settle(g_atlas, worldgen::period_named(worldgen::default_periods(), period),
                             g_magic));
        const worldgen::Habitation& h = g_people->habitation();
        g_ways.emplace(*g_people, worldgen::connect(g_atlas, h));
        g_text = people_json();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// The largest places within `half_width` planet radii of a point, villages and
// mines too, as JSON.
const char* wg_places(double latitude_deg, double longitude_deg, double half_width) {
    g_text = "[]";
    if (!g_people)
        return g_text.c_str();
    constexpr double kDegree = 3.14159265358979323846 / 180.0;
    const auto distance = [](double lat1, double lng1, double lat2, double lng2) {  // haversine
        const double a = std::sin(0.5 * (lat2 - lat1) * kDegree);
        const double b = std::sin(0.5 * (lng2 - lng1) * kDegree);
        const double c = std::cos(lat1 * kDegree) * std::cos(lat2 * kDegree);
        return 2.0 * std::asin(std::sqrt(std::min(1.0, a * a + c * b * b)));
    };
    std::vector<uint32_t> cells;
    for (int y = -3; y <= 3; ++y) {
        for (int x = -3; x <= 3; ++x) {
            const double la =
                std::clamp(latitude_deg + y * half_width / 3.0 / kDegree, -90.0, 90.0);
            const double lo = longitude_deg + x * half_width / 3.0 / kDegree /
                                                  std::max(0.05, std::cos(la * kDegree));
            const auto cell = static_cast<uint32_t>(g_atlas.index_at(la, lo));
            for (const uint32_t c : g_terrain->around(cell)) {
                if (c != worldgen::kNowhere)
                    cells.push_back(c);
            }
        }
    }
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    std::vector<worldgen::Place> found;
    for (const uint32_t c : cells) {
        for (const worldgen::Place& p : g_people->in_cell(c)) {
            if (distance(latitude_deg, longitude_deg, p.latitude_deg, p.longitude_deg) <
                1.5 * half_width)
                found.push_back(p);
        }
    }
    std::sort(found.begin(), found.end(), [](const worldgen::Place& a, const worldgen::Place& b) {
        return a.population != b.population ? a.population > b.population : a.id < b.id;
    });
    // A village that a town has grown over is now a part of it.
    std::vector<worldgen::Place> apart;
    for (const worldgen::Place& p : found) {
        if (apart.size() == 400)
            break;
        if (std::none_of(apart.begin(), apart.end(), [&](const worldgen::Place& t) {
                return distance(t.latitude_deg, t.longitude_deg, p.latitude_deg, p.longitude_deg) *
                           g_atlas.spec.planet.radius_km <
                       t.radius_km;
            }))
            apart.push_back(p);
    }
    std::ostringstream out;
    write_places(out, apart);
    g_text = out.str();
    return g_text.c_str();
}

// Six numbers for each deposit: latitude, longitude, type, million tonnes of ore,
// grade and depth in metres. wg_generate() tells how many there are.
const float* wg_deposits() {
    const worldgen::DepositLayer& d = g_atlas.deposits;
    g_deposits.clear();
    for (std::size_t i = 0; i < d.size(); ++i) {
        for (const float v :
             {static_cast<float>(d.latitude_deg[i]), static_cast<float>(d.longitude_deg[i]),
              static_cast<float>(d.type[i]), static_cast<float>(d.ore_tonnes[i] / 1.0e6),
              d.grade[i], d.depth_m[i]})
            g_deposits.push_back(v);
    }
    return g_deposits.data();
}

const char* wg_deposit_types() {
    g_text = worldgen::deposit_types_to_csv(g_atlas.deposit_types);
    return g_text.c_str();
}

// RGB pixels of the kept planet, width * width / 2 * 3 bytes; null on failure.
const uint8_t* wg_map(const char* layer, uint32_t width) {
    try {
        g_image = worldgen::render_map(g_terrain.value(), worldgen::map_layer_from_name(layer),
                                       width, layers());
        return g_image.rgb.data();
    } catch (const std::exception& e) {
        g_text = e.what();
        return nullptr;
    }
}

// Pixels of one tile, as in map_image.h, four bytes each; null on failure.
const uint8_t* wg_tile(const char* layer, uint32_t face, uint32_t level, uint32_t x, uint32_t y,
                       uint32_t width) {
    try {
        static std::vector<uint8_t> rgba;
        const worldgen::MapImage image =
            worldgen::render_tile(g_terrain.value(), worldgen::map_layer_from_name(layer),
                                  {face, level, x, y, width}, layers());
        rgba.assign(image.rgb.size() / 3 * 4, 255);
        for (std::size_t i = 0; i < rgba.size() / 4; ++i)
            std::copy_n(image.rgb.data() + 3 * i, 3, rgba.data() + 4 * i);
        return rgba.data();
    } catch (const std::exception& e) {
        g_text = e.what();
        return nullptr;
    }
}

// The sides of hexagons around a place, for any planet: how many pieces there are. Seven
// numbers for each, at wg_hexagons(): both ends, and the size of the largest that it parts.
static std::vector<double> g_hexagons;
uint32_t wg_hexagon_lines(double latitude_deg, double longitude_deg, double reach_deg,
                          int resolution, int finer) {
    try {
        const worldgen::HexagonLines lines =
            worldgen::hexagon_lines(latitude_deg, longitude_deg, reach_deg, resolution, finer);
        g_hexagons.clear();
        for (std::size_t k = 0; k < lines.sizes.size(); ++k) {
            for (std::size_t i = 0; i < 6; ++i)
                g_hexagons.push_back(lines.ends[6 * k + i]);
            g_hexagons.push_back(lines.sizes[k]);
        }
        return static_cast<uint32_t>(lines.sizes.size());
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}
const double* wg_hexagons() {
    return g_hexagons.data();
}

// The hexagon that holds a place, and what is in it on the kept planet, as JSON in wg_text().
int wg_hexagon(double latitude_deg, double longitude_deg, int resolution) {
    try {
        const worldgen::Hexagon h = worldgen::look_at_hexagon(
            g_terrain.value(), worldgen::hexagon_at(latitude_deg, longitude_deg, resolution));
        std::ostringstream out;
        out.precision(10);
        out << "{\"name\":\"" << worldgen::hexagon_name(h.cell) << "\",\"level\":" << h.resolution
            << ",\"pentagon\":" << (h.pentagon ? "true" : "false") << ",\"lat\":" << h.latitude_deg
            << ",\"lon\":" << h.longitude_deg << ",\"area\":" << h.area_km2
            << ",\"land\":" << h.land << ",\"lowest\":" << h.lowest_m << ",\"mean\":" << h.mean_m
            << ",\"highest\":" << h.highest_m << ",\"warmth\":" << h.temperature_c
            << ",\"rain\":" << h.precipitation_mm << ",\"climate\":" << static_cast<int>(h.climate)
            << ",\"rock\":" << static_cast<int>(h.rock) << ",\"river\":" << h.river_m3s
            << ",\"deposits\":[";
        const char* mark = "";
        for (const uint32_t k : h.deposits) {
            const worldgen::DepositType& type = g_atlas.deposit_types[g_atlas.deposits.type[k]];
            out << mark << '"' << type.commodity << '"';
            mark = ",";
        }
        out << "],\"outline\":[";
        mark = "";
        for (const double v : worldgen::hexagon_outline(h.cell, 4)) {
            out << mark << v;
            mark = ",";
        }
        out << "]}";
        g_text = out.str();
        return 1;
    } catch (const std::exception& e) {
        g_text = e.what();
        return 0;
    }
}

// Whether any land lies near a place, within half a tile of a level.
int wg_land(double latitude_deg, double longitude_deg, uint32_t level) {
    constexpr double kDegree = 3.14159265358979323846 / 180.0;
    const double reach = 90.0 / static_cast<double>(1u << std::min(level, 20u));
    const auto cell = [&](double la, double lo) {
        const auto& p = g_atlas.physical;
        la = std::clamp(la, -90.0, 90.0);
        const auto i = g_atlas.index_at(la, lo);
        return p.surface[i] != static_cast<uint8_t>(worldgen::Surface::ocean);
    };
    for (int y = -6; y <= 6; ++y) {
        for (int x = -6; x <= 6; ++x) {
            const double la = latitude_deg + y * reach / 8.0;
            if (cell(la, longitude_deg + x * reach / 8.0 / std::max(0.1, std::cos(la * kDegree))))
                return 1;
        }
    }
    return 0;
}
}
