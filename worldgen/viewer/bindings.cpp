// The generator as called from the browser viewer. Built by build.sh with
// Emscripten; not part of the normal build.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "worldgen/generator.h"
#include "worldgen/habitation.h"
#include "worldgen/magic.h"
#include "worldgen/map_image.h"
#include "worldgen/network.h"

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
}  // namespace

extern "C" {

// Returns 1 and keeps the planet, or returns 0 and leaves the reason in wg_text().
int wg_generate(const char* spec_json) {
    try {
        g_ways.reset();
        g_people.reset();
        g_magic.reset();
        g_terrain.reset();
        g_atlas = worldgen::generate(worldgen::spec_from_json(spec_json));
        g_terrain.emplace(g_atlas);
        const worldgen::PlanetSummary& s = g_atlas.summary;
        std::ostringstream out;
        out << "{\"cells\":" << g_atlas.cell_count() << ",\"plates\":" << g_atlas.plates.size()
            << ",\"surface\":" << s.surface_area_km2 << ",\"land\":" << s.land_fraction
            << ",\"highest\":" << s.max_elevation_m << ",\"deepest\":" << s.min_elevation_m
            << ",\"mean_land\":" << s.mean_land_elevation_m
            << ",\"warmth\":" << s.mean_temperature_c
            << ",\"rain\":" << s.mean_land_precipitation_mm << ",\"river\":" << s.largest_river_m3s
            << ",\"inland\":" << s.inland_drainage_fraction
            << ",\"deposits\":" << g_atlas.deposits.size() << ",\"hash\":\"" << std::hex
            << worldgen::content_hash(g_atlas) << "\"}";
        g_text = out.str();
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
        out << "{\"people\":" << h.population << ",\"farmers\":" << farmers
            << ",\"towns\":" << towns << ",\"count\":" << count << ",\"farmland\":" << farmland
            << ",\"roads\":" << n.main_road_km << ",\"motorways\":" << n.motorway_km
            << ",\"rails\":" << n.railway_km << ",\"cities\":";
        write_places(out, g_people->cities(1500));
        out << '}';
        g_text = out.str();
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

// RGB pixels of the ground seen from above a place; null on failure.
const uint8_t* wg_view(const char* layer, double latitude_deg, double longitude_deg,
                       double half_width, uint32_t width, uint32_t height, uint32_t top,
                       uint32_t rows) {
    try {
        g_image = worldgen::render_view(
            g_terrain.value(), worldgen::map_layer_from_name(layer),
            {latitude_deg, longitude_deg, half_width, width, height, top, rows}, layers());
        return g_image.rgb.data();
    } catch (const std::exception& e) {
        g_text = e.what();
        return nullptr;
    }
}
}
