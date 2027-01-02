#include "worldgen/map_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <numeric>
#include <optional>

#include "grid.h"
#include "growth.h"
#include "random.h"
#include "town_picture.h"
#include "way_picture.h"

namespace worldgen {

namespace {

struct Stop {
    double at;
    Color color;
};

Color ramp(const std::vector<Stop>& stops, double value) {
    if (value <= stops.front().at)
        return stops.front().color;
    for (std::size_t k = 1; k < stops.size(); ++k) {
        if (value > stops[k].at)
            continue;
        const double t = (value - stops[k - 1].at) / (stops[k].at - stops[k - 1].at);
        Color out{};
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = stops[k - 1].color[c] + t * (stops[k].color[c] - stops[k - 1].color[c]);
        return out;
    }
    return stops.back().color;
}

const std::vector<Stop> kSea = {{-9000, {8, 16, 48}},   {-6000, {14, 38, 84}},
                                {-4000, {24, 66, 122}}, {-2500, {44, 98, 156}},
                                {-300, {92, 152, 196}}, {0, {150, 200, 222}}};
const std::vector<Stop> kLand = {{-400, {96, 130, 88}},   {0, {112, 152, 98}},
                                 {400, {158, 178, 116}},  {1000, {206, 192, 134}},
                                 {2000, {178, 140, 96}},  {3500, {138, 104, 84}},
                                 {5000, {190, 180, 176}}, {6500, {250, 250, 252}}};
const std::vector<Stop> kAge = {{0, {190, 40, 40}},
                                {40, {240, 160, 60}},
                                {90, {240, 230, 120}},
                                {140, {80, 170, 120}},
                                {200, {40, 70, 140}}};
const std::vector<Stop> kWarmth = {
    {-40, {120, 70, 160}}, {-20, {70, 110, 200}}, {-5, {150, 200, 235}}, {5, {200, 225, 190}},
    {15, {245, 215, 120}}, {25, {235, 130, 60}},  {35, {170, 40, 40}}};
const std::vector<Stop> kRain = {{0, {205, 170, 120}},   {250, {225, 210, 150}},
                                 {600, {170, 205, 140}}, {1200, {80, 170, 140}},
                                 {2500, {40, 110, 170}}, {5000, {50, 40, 120}}};
const std::vector<Stop> kPeople = {
    {-2.0, {38, 52, 62}},  {-0.5, {58, 84, 84}}, {0.5, {96, 126, 84}},  {1.3, {206, 186, 92}},
    {2.0, {232, 128, 54}}, {3.0, {200, 40, 60}}, {4.0, {250, 235, 245}}};  // log10 of people a km2
const std::vector<Stop> kSun = {
    {0.10, {30, 20, 80}}, {0.18, {140, 40, 110}}, {0.25, {230, 110, 60}}, {0.32, {252, 230, 130}}};

// Slopes are drawn steeper than they are, or a planet would look flat. The
// smaller the pixels, the steeper the ground in them and the less it needs.
double exaggeration(double km_per_pixel, bool sea) {
    const double land = std::clamp(7.0 * std::pow(km_per_pixel, 0.6), 1.5, 40.0);
    return sea ? 0.4 * land : land;
}

// Brightness of ground whose height changes by `east` and `north` metres a metre.
double shade(double east, double north) {
    // Light from the north-west, 45 degrees up.
    const Vec3 normal = normalized({-east, -north, 1.0});
    const double light = dot(normal, normalized({-1.0, 1.0, std::sqrt(2.0)})) / std::sqrt(0.5);
    // Slopes turned away still get light from the sky.
    return 0.25 + 0.75 * std::max(0.0, light);
}

Color mixed(const Color& a, const Color& b, double t) {
    Color out{};
    for (std::size_t c = 0; c < 3; ++c)
        out[c] = a[c] + (b[c] - a[c]) * t;
    return out;
}
double step(double from, double to, double value) {
    const double t = std::clamp((value - from) / (to - from), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// One pixel: the ground and what only the picture needs.
struct Pixel {
    GroundPoint ground;
    double fall = 0.0;     // true slope, metres a metre
    double relief = 1.0;   // brightness from the slope
    double km = 1.0;       // width of the pixel
    double patches = 0.0;  // -1..1, uneven soil and undergrowth
    double broad = 0.0;    // the same over hundreds of kilometres
    double grain = 0.0;    // -1..1, tufts, stones and bare spots
    double crowns = 0.0;   // height of trees, 0..1
    double woods = 0.0;    // share of the pixel under trees
    uint32_t rock_cell = 0;
    Cover cover;          // what people have made of the ground
    double people = 0.0;  // on each km2
    WayPicture::Ink way;  // a road or railway
    Color glow{};         // of magic fields
    Color zone{};
    double zone_share = 0.0;
    double life = 1.0;  // 0 on a planet without land plants
};

double wood_share(const GroundPoint& g) {
    const Growth lush =
        growth(growing_warmth(g.temperature_c, g.warmest_month_c), g.precipitation_mm);
    return step(0.13, 0.26, lush.warmth) * step(0.34, 0.62, lush.rain) *
           (1.0 - step(0.6, 1.0, g.slope));
}

constexpr double kBeachKm = 0.3, kBeachM = 4.0;  // a wide one, and how high it gets

Color ground_color(const Pixel& px) {
    const GroundPoint& g = px.ground;
    if (g.water != Water::none) {
        const double depth = g.water_level_m - g.elevation_m;
        const Color deep{9, 30, 62};
        const Color shelf = mixed({38, 84, 110}, {52, 132, 142}, step(8.0, 24.0, g.temperature_c));
        Color c =
            mixed(shelf, deep, 1.0 - std::exp(-depth / (g.water == Water::sea ? 350.0 : 60.0)));
        const double shallows = std::exp(-depth / 12.0) * 0.45;
        c = mixed(c, {120, 150, 130}, g.water == Water::sea ? shallows : 0.3 * shallows);
        // The sea freezes over where the year is colder than about -9 C.
        const double ice = step(-8.0, -12.0, g.temperature_c + 2.5 * px.broad + px.patches);
        return mixed(c, {226, 236, 242}, 0.92 * ice);
    }
    const double warmth = growing_warmth(g.temperature_c, g.warmest_month_c);
    const double lush =
        px.life * growth(warmth, g.precipitation_mm * (1.0 + 0.2 * px.patches)).both();
    const Color sand = mixed({206, 178, 132}, {184, 142, 100}, 0.5 + 0.5 * px.patches);
    const Color steppe{160, 154, 98};
    const Color meadow = mixed({122, 138, 72}, {104, 132, 62}, 0.5 + 0.5 * px.patches);
    Color c = mixed(mixed(sand, steppe, step(0.06, 0.2, lush)), meadow, step(0.18, 0.36, lush));
    const Color tundra{134, 128, 100};
    c = mixed(tundra, c, step(-5.0, 2.0, warmth));
    const Color taiga{56, 78, 54}, broadleaf{58, 88, 42}, jungle{34, 74, 34};
    Color trees =
        mixed(mixed(taiga, broadleaf, step(3.0, 11.0, warmth)), jungle, step(17.0, 24.0, warmth));
    for (double& v : trees)
        v *= 0.92 + 0.35 * (px.crowns - 0.4);
    for (double& v : c)
        v *= 1.0 + 0.16 * px.grain;
    c = mixed(c, trees, px.woods);
    c = mixed(c, px.cover.color, px.cover.share);
    // Soil slides off steep ground. Seen from afar a pixel is steeper inside than
    // it is as a whole.
    const double hidden = px.ground.slope * std::pow(std::max(1.0, px.km / 0.05), 0.25);
    const Color rock = mixed({126, 116, 104}, {104, 96, 90}, 0.5 + 0.5 * px.patches);
    c = mixed(c, rock, 0.9 * step(0.5, 0.95, hidden));
    c = mixed(c, rock, 0.7 * step(-2.0, -7.0, warmth) * step(0.1, 0.4, hidden));
    // Damp ground beside a river is green even in a desert.
    if (g.river_discharge_m3s > 0.0) {
        const double beside = river_nearness(g.river_distance_km, g.river_width_km);
        c = mixed(c, {86, 116, 58},
                  0.75 * std::exp(-beside * beside) * step(0.0, 6.0, warmth) *
                      (1.0 - step(0.3, 0.6, lush)) * px.life);
    }
    // Waves throw up sand, but not in the mouth of a stream, where silt settles.
    const double off_stream =
        g.stream_discharge_m3s > 0.0
            ? step(0.0, 3.0 * kBeachKm, g.stream_distance_km - 0.5 * g.stream_width_km)
            : 1.0;
    // On flat land the same few metres of height reach much farther in than the waves do.
    const double shore_km = kBeachM / 1000.0 / std::max(1.0e-9, g.slope);
    if (g.elevation_m < kBeachM && g.elevation_m > -5.0)  // beach
        c = mixed(c, {214, 200, 160},
                  0.8 * (1.0 - step(1.5, kBeachM, g.elevation_m)) * step(0.3, 0.6, g.near_sea) *
                      std::min(1.0, kBeachKm / std::max(px.km, shore_km)) * off_stream);
    c = mixed(c, {188, 180, 152}, 0.4 * g.old_beach * (1.0 - 0.6 * px.woods));
    // Snow stays where even the warmest month hardly melts it, less on steep faces.
    const double cold =
        0.5 - g.warmest_month_c + 2.5 * px.broad + px.patches - 4.0 * step(0.5, 1.2, hidden);
    return mixed(c, {208, 217, 229}, step(-1.0, 1.5, cold));
}

// A river narrower than a pixel is still drawn when it is large for the map.
double ink_of(const GroundPoint& g, double km, double discharge_m3s, double width_km,
              double distance_km, double low_flow) {
    if (discharge_m3s <= 0.0 || g.warmest_month_c < 0.5 ||  // under the ice
        g.water == Water::sea || g.water == Water::lake)
        return 0.0;
    const double shown = step(0.6, 1.6, discharge_m3s / (90.0 * std::pow(km, 1.3)));
    const double half = std::max(0.5 * width_km, 0.55 * km * shown);
    // A bed that lies dry for part of the year shows faintly.
    const double wet = 0.45 + 0.55 * step(0.0, 0.05, low_flow);
    return wet * shown * std::clamp((half - distance_km) / km + 0.5, 0.0, 1.0);
}
double river_ink(const GroundPoint& g, double km) {
    return std::max(
        ink_of(g, km, g.river_discharge_m3s, g.river_width_km, g.river_distance_km,
               g.river_low_flow),
        ink_of(g, km, g.stream_discharge_m3s, g.stream_width_km, g.stream_distance_km, 1.0));
}

Color paint(const WorldAtlas& atlas, MapLayer layer, const Pixel& px) {
    const PhysicalLayer& p = atlas.physical;
    const GroundPoint& ground = px.ground;
    const uint32_t i = ground.cell;
    const bool sea = ground.water == Water::sea;
    const bool wet = ground.water != Water::none;
    Color color{};
    double light = 1.0;
    switch (layer) {
        case MapLayer::natural:
            color = ground_color(px);
            for (std::size_t c = 0; c < 3; ++c)
                color[c] += 0.10 * px.glow[c];
            color = mixed(color, px.zone, px.zone_share);
            // Ice and lakes are flat; the sea floor shows faintly through the water.
            light = !wet ? px.relief
                         : (sea && ground.temperature_c > -7.0 ? 0.7 + 0.3 * px.relief : 1.0);
            break;
        case MapLayer::elevation:
            color = sea ? ramp(kSea, ground.elevation_m)
                        : (wet ? Color{92, 152, 196} : ramp(kLand, ground.elevation_m));
            light = wet && !sea ? 1.0 : px.relief;
            break;
        case MapLayer::temperature:
            color = ramp(kWarmth, ground.temperature_c);
            light = sea ? 0.8 : 0.4 + 0.6 * px.relief;
            break;
        case MapLayer::precipitation:
            color = ramp(kRain, ground.precipitation_mm);
            light = sea ? 0.7 : 0.4 + 0.6 * px.relief;
            break;
        case MapLayer::climate: {
            static constexpr std::array<Color, kClimateZones> kZones = {{{34, 52, 78},
                                                                         {18, 92, 62},
                                                                         {44, 128, 84},
                                                                         {146, 176, 78},
                                                                         {222, 124, 76},
                                                                         {224, 178, 140},
                                                                         {226, 168, 62},
                                                                         {226, 208, 128},
                                                                         {198, 92, 132},
                                                                         {104, 176, 108},
                                                                         {84, 168, 164},
                                                                         {110, 142, 206},
                                                                         {92, 100, 166},
                                                                         {170, 174, 186},
                                                                         {236, 242, 248}}};
            color = wet && !sea ? Color{92, 152, 196} : kZones[p.climate_zone[px.rock_cell]];
            light = sea ? 1.0 : 0.4 + 0.6 * px.relief;
            break;
        }
        case MapLayer::people:
            color = ramp(kPeople, std::log10(std::max(0.001, px.people)));
            if (sea)
                color = {20, 32, 48};
            light = sea ? 1.0 : 0.45 + 0.55 * px.relief;
            break;
        case MapLayer::magic:
            color = wet ? Color{16, 20, 36} : Color{44, 42, 58};
            for (std::size_t c = 0; c < 3; ++c)
                color[c] += (wet ? 0.4 : 0.75) * px.glow[c];
            color = mixed(color, px.zone, px.zone_share);
            light = sea ? 1.0 : 0.35 + 0.65 * px.relief;
            break;
        case MapLayer::roads:
            color = wet ? Color{24, 44, 66} : Color{58, 70, 66};
            light = wet ? 1.0 : 0.35 + 0.65 * px.relief;
            break;
        case MapLayer::rocks: {
            static constexpr std::array<Color, 6> kRocks = {{{70, 84, 104},
                                                             {196, 128, 122},
                                                             {140, 112, 164},
                                                             {206, 82, 52},
                                                             {214, 186, 116},
                                                             {128, 178, 196}}};
            color = kRocks[p.rock[px.rock_cell]];
            light = sea ? 0.45 + 0.2 * px.relief : 0.35 + 0.65 * px.relief;
            break;
        }
        case MapLayer::plates: {
            const uint64_t h = mix(uint64_t{p.plate[i]} + 17);
            for (std::size_t c = 0; c < 3; ++c)
                color[c] = 70.0 + static_cast<double>((h >> (8 * c)) & 0x7F);
            light = sea ? 0.8 : 1.35;
            break;
        }
        case MapLayer::boundaries: {
            static constexpr std::array<Color, 6> kKinds = {{{0, 0, 0},
                                                             {240, 90, 60},
                                                             {250, 210, 70},
                                                             {170, 80, 220},
                                                             {60, 200, 120},
                                                             {40, 130, 230}}};
            color = p.boundary[i] == 0 ? (sea ? Color{36, 48, 66} : Color{110, 116, 112})
                                       : kKinds[p.boundary[i]];
            break;
        }
        case MapLayer::crust_age:
            color = p.crust[i] == static_cast<uint8_t>(CrustType::continental)
                        ? Color{170, 170, 166}
                        : ramp(kAge, static_cast<double>(p.ocean_crust_age_myr[i]));
            break;
        case MapLayer::insolation:
            color = ramp(
                kSun, static_cast<double>(p.insolation_wm2[i]) / atlas.summary.solar_constant_wm2);
            light = sea ? 0.85 : 1.0;
            break;
    }
    for (double& c : color)
        c = std::clamp(c * light, 0.0, 255.0);
    if (layer == MapLayer::natural || layer == MapLayer::elevation ||
        layer == MapLayer::precipitation || layer == MapLayer::climate ||
        layer == MapLayer::rocks || layer == MapLayer::climate || layer == MapLayer::people ||
        layer == MapLayer::roads) {
        const Color ink = layer == MapLayer::natural ? Color{36, 78, 98} : Color{52, 112, 168};
        color = mixed(color, ink, river_ink(ground, px.km));
    }
    if (px.way.share > 0.0) {  // over the rivers, on bridges
        Color way = px.way.color;
        for (double& c : way)
            c *= layer == MapLayer::natural && !wet ? 0.5 + 0.5 * px.relief : 1.0;
        color = mixed(color, way, px.way.share);
    }
    return color;
}

// Rock changes along uneven lines, not along the edges of cells.
uint32_t rock_cell(const Terrain& terrain, const Vec3& at, const Pixel& px) {
    const double cell = terrain.cell_spacing_km();
    const Vec3 p = at * (terrain.atlas().spec.planet.radius_km / (1.6 * cell));
    const int octaves = visible_octaves(1.6 * cell, px.km, 9);
    const auto shift = [&](double part) {
        return 0.55 * cell / terrain.atlas().spec.planet.radius_km *
               fractal_noise(terrain.atlas().spec.seed, Stage::rock, p + Vec3{part, 0.0, -part},
                             octaves, 0.6);
    };
    const Vec3 moved = normalized(at + Vec3{shift(5.3), shift(17.9), shift(31.1)});
    return terrain.nearest_cell(moved.x, moved.y, moved.z, px.ground.cell);
}

// Undergrowth, woods and single trees. They are part of the picture, not of the
// world: no game reads them.
void add_plants(const Terrain& terrain, const Vec3& at, Pixel& px) {
    const uint64_t seed = terrain.atlas().spec.seed;
    const double radius = terrain.atlas().spec.planet.radius_km;
    px.broad = 1.6 * fractal_noise(seed, Stage::ground_cover, at * (radius / 1100.0), 4, 0.6);
    double sum = 0.0, part = 1.0;
    for (int o = 0; o < 9; ++o) {
        const double wave = 40.0 / std::pow(3.0, o);
        if (wave < 2.0 * px.km)
            break;
        sum += part * octave_noise(seed, Stage::ground_cover, static_cast<uint64_t>(o),
                                   at * (radius / wave));
        part *= 0.62;
    }
    px.patches = std::clamp(1.7 * sum, -1.0, 1.0);
    if (px.ground.water != Water::none)
        return;
    for (int o = 0; o < 4; ++o) {
        const double wave = 0.09 / std::pow(2.4, o);
        const double fits = std::clamp(wave / (2.0 * px.km) - 1.0, 0.0, 1.0);
        if (fits > 0.0)
            px.grain += 0.45 * fits *
                        octave_noise(seed, Stage::ground_cover, 200 + static_cast<uint64_t>(o),
                                     at * (radius / wave));
    }
    const bool green = terrain.atlas().spec.life.land_plants_myr_ago > 0.0;
    px.life = green ? 1.0 : 0.0;
    const double share = green ? wood_share(px.ground) : 0.0;
    double groves = 0.0;
    for (int o = 0; o < 3; ++o) {
        const double wave = 0.5 / std::pow(3.0, o);
        const double fits = std::clamp(wave / (2.0 * px.km) - 1.0, 0.0, 1.0);
        if (fits > 0.0)
            groves += 0.5 * fits *
                      octave_noise(seed, Stage::ground_cover, 300 + static_cast<uint64_t>(o),
                                   at * (radius / wave));
    }
    // From near, a wood has an edge; from far, only its share of the land shows.
    const double edge = step(-0.12, 0.12, 1.3 * share - 0.65 - px.patches - groves);
    const double close = step(1.0, 0.15, px.km);
    px.woods = share * (1.0 - close) + edge * close * step(0.02, 0.2, share);
    constexpr double kCrownKm = 0.011;
    const double seen = std::clamp(kCrownKm / (2.0 * px.km) - 1.0, 0.0, 1.0);
    px.crowns = 0.4 + 0.25 * px.patches;
    if (seen > 0.0 && px.woods > 0.0) {
        const double a = octave_noise(seed, Stage::ground_cover, 100, at * (radius / kCrownKm));
        const double b =
            octave_noise(seed, Stage::ground_cover, 101, at * (radius / (0.6 * kCrownKm)));
        px.crowns = std::clamp(px.crowns + seen * (0.8 * a + 0.5 * b), 0.0, 1.0);
    }
}

void put(MapImage& image, std::size_t pixel, const Color& color) {
    for (std::size_t c = 0; c < 3; ++c)
        image.rgb[pixel * 3 + c] = static_cast<uint8_t>(color[c]);
}

}  // namespace

MapLayer map_layer_from_name(const std::string& name) {
    if (name == "elevation")
        return MapLayer::elevation;
    if (name == "plates")
        return MapLayer::plates;
    if (name == "boundaries")
        return MapLayer::boundaries;
    if (name == "crust_age")
        return MapLayer::crust_age;
    if (name == "insolation")
        return MapLayer::insolation;
    if (name == "natural")
        return MapLayer::natural;
    if (name == "temperature")
        return MapLayer::temperature;
    if (name == "people")
        return MapLayer::people;
    if (name == "magic")
        return MapLayer::magic;
    if (name == "roads")
        return MapLayer::roads;
    if (name == "rocks")
        return MapLayer::rocks;
    if (name == "precipitation")
        return MapLayer::precipitation;
    if (name == "climate")
        return MapLayer::climate;
    throw WorldGenError("unknown map layer '" + name +
                        "'; use natural, elevation, temperature, precipitation, climate, "
                        "rocks, people, roads, magic, plates, boundaries, crust_age or insolation");
}

MapImage render_map(const WorldAtlas& atlas, MapLayer layer, uint32_t width) {
    return render_map(Terrain(atlas), layer, width);
}

namespace {

// People on each km2 of every cell.
std::vector<float> density(const WorldAtlas& atlas, const Habitation& h) {
    std::vector<float> out(atlas.cell_count());
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = (h.farmers[i] + h.local_people[i] + h.city_people[i]) /
                 static_cast<float>(atlas.physical.area_km2[i]);
    return out;
}

std::vector<float> density_for(const Terrain& terrain, MapLayer layer, const Places* people) {
    if (layer != MapLayer::people)
        return {};
    return density(terrain.atlas(), people->habitation());
}

void check_layers(const Terrain& terrain, MapLayer layer, const Layers& on) {
    if ((on.people != nullptr && &on.people->terrain() != &terrain) ||
        (on.ways != nullptr && &on.ways->places().terrain() != &terrain) ||
        (on.magic != nullptr && on.magic->cell_count() != terrain.atlas().cell_count()))
        throw WorldGenError("the layers belong to another terrain");
    if ((layer == MapLayer::people && on.people == nullptr) ||
        (layer == MapLayer::roads && on.ways == nullptr))
        throw WorldGenError("this layer needs a period");
    if (layer == MapLayer::magic && on.magic == nullptr)
        throw WorldGenError("this layer needs a world with magic");
}

Color color_of(const std::array<uint8_t, 3>& c) {
    return {static_cast<double>(c[0]), static_cast<double>(c[1]), static_cast<double>(c[2])};
}

// Fields glow where they are strong; zones have a colour of their own.
void add_magic(const Terrain& terrain, const Magic& magic, const Vec3& at, MapLayer layer,
               Pixel& px) {
    const MagicRules& rules = magic.rules();
    // Where fields overlap the colours mix, and the light is that of the strongest.
    double sum = 0.0, strongest = 0.0;
    for (std::size_t f = 0; f < rules.fields.size(); ++f) {
        const double strength =
            terrain.blend(at.x, at.y, at.z, px.ground.cell, magic.strength()[f]);
        const Color glow = color_of(rules.fields[f].color);
        for (std::size_t c = 0; c < 3; ++c)
            px.glow[c] += strength * strength * glow[c];
        sum += strength * strength;
        strongest = std::max(strongest, strength);
    }
    for (double& c : px.glow)
        c *= sum > 0.0 ? strongest / sum : 0.0;
    const uint32_t zone = magic.zone_at(at.x, at.y, at.z, px.ground.cell);
    if (zone == kNowhere)
        return;
    const MagicZoneKind& kind = rules.zones[magic.zones()[zone].kind];
    px.zone = color_of(kind.color);
    const double food = std::min(1.0, kind.inside.food_yield);
    px.zone_share = layer == MapLayer::magic         ? 0.85
                    : px.ground.water != Water::none ? 0.2
                                                     : 0.42 + 0.2 * (1.0 - food);
    px.woods *= food;
    px.cover.share *= food;
}

constexpr int kSquare = 24;  // pixels; things are sorted into squares of this size
constexpr double kTreeM = 14.0;

// The height that light falls on: water is flat, and trees stand on the ground.
double lit_height(const Pixel& px, MapLayer layer) {
    const GroundPoint& g = px.ground;
    if (g.water == Water::river || g.water == Water::lake)
        return g.water_level_m;
    if (layer == MapLayer::natural && g.water == Water::none)
        return g.elevation_m + kTreeM * px.woods * px.crowns * step(0.02, 0.004, px.km);
    return g.elevation_m;
}

}  // namespace

MapImage render_map(const Terrain& terrain, MapLayer layer, uint32_t width, const Layers& on) {
    Places* const people = on.people;
    Ways* const ways = on.ways;
    check_layers(terrain, layer, on);
    const bool with_magic =
        on.magic != nullptr && (layer == MapLayer::natural || layer == MapLayer::magic);
    if (width < 16 || width > 16384)
        throw WorldGenError("map width must be between 16 and 16384");
    const WorldAtlas& atlas = terrain.atlas();
    const uint32_t height = width / 2;
    const double km_per_row = kPi * atlas.spec.planet.radius_km / height;
    const std::vector<float> crowd = density_for(terrain, layer, people);
    std::optional<TownPicture> farms;  // whole towns are smaller than a pixel here
    if (people != nullptr && layer == MapLayer::natural) {
        farms.emplace(*people, std::vector<uint32_t>{}, 1.0e6);
        farms->sort_over(1, 1, [](const Vec3&, double) { return SquareRange{}; });
    }
    std::optional<WayPicture> roads;
    const int columns = static_cast<int>(width) / kSquare + 1;
    const int lines = static_cast<int>(height) / kSquare + 1;
    if (layer == MapLayer::roads) {
        std::vector<uint32_t> all(atlas.cell_count());
        std::iota(all.begin(), all.end(), 0u);
        roads.emplace(*ways, all, km_per_row, true);
        roads->sort_over(columns, lines, [&](const Vec3& at, double reach_km) {
            const double lat = std::asin(std::clamp(at.z, -1.0, 1.0));
            const double y = (0.5 - lat / kPi) * height;
            const double x = (std::atan2(at.y, at.x) / (2.0 * kPi) + 0.5) * width;
            const double down = reach_km / km_per_row + 1.0;
            const double side = down / std::max(0.05, std::cos(lat));
            SquareRange r{0, columns - 1, static_cast<int>(std::max(0.0, y - down)) / kSquare,
                          std::min(lines - 1, static_cast<int>(y + down) / kSquare)};
            // Across the edge of the map it is asked for on both sides.
            if (x - side >= 0.0 && x + side < width) {
                r.left = static_cast<int>(x - side) / kSquare;
                r.right = static_cast<int>(x + side) / kSquare;
            }
            return r;
        });
    }
    std::vector<GroundPoint> ground(std::size_t{width} * height);
    uint32_t near = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const double lat = 90.0 - (y + 0.5) * 180.0 / height;
        for (uint32_t x = 0; x < width; ++x) {
            const double lng = (x + 0.5) * 360.0 / width - 180.0;
            GroundPoint& g = ground[std::size_t{y} * width + x];
            g = terrain.at(lat, lng, km_per_row, near);
            near = g.cell;
        }
        near = ground[std::size_t{y} * width].cell;
    }

    MapImage image{width, height, std::vector<uint8_t>(ground.size() * 3)};
    for (uint32_t y = 0; y < height; ++y) {
        const double lat = (90.0 - (y + 0.5) * 180.0 / height) * kPi / 180.0;
        const double km_per_column = km_per_row * std::max(0.05, std::cos(lat));
        const std::size_t row = std::size_t{y} * width;
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t k = row + x;
            const double dx = (ground[row + (x + 1) % width].elevation_m -
                               ground[row + (x + width - 1) % width].elevation_m) /
                              (2000.0 * km_per_column);
            const double dy = (ground[y > 0 ? k - width : k].elevation_m -
                               ground[y + 1 < height ? k + width : k].elevation_m) /
                              (2000.0 * km_per_row);
            Pixel px;
            px.ground = ground[k];
            px.km = km_per_row;
            const double steeper = exaggeration(km_per_row, ground[k].water == Water::sea);
            px.relief = shade(dx * steeper, dy * steeper);
            const double lng = ((x + 0.5) * 360.0 / width - 180.0) * kPi / 180.0;
            const Vec3 at{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                          std::sin(lat)};
            if (layer == MapLayer::natural)
                add_plants(terrain, at, px);
            if (layer == MapLayer::rocks || layer == MapLayer::climate)
                px.rock_cell = rock_cell(terrain, at, px);
            if (layer == MapLayer::people)
                px.people = terrain.blend(at.x, at.y, at.z, px.ground.cell, crowd);
            if (farms) {
                px.cover = farms->at(at, px.ground, px.km, 0, 0);
                px.woods *= px.cover.woods;
            }
            if (with_magic)
                add_magic(terrain, *on.magic, at, layer, px);
            if (roads)
                px.way = roads->at(at, px.ground, px.km, static_cast<int>(x) / kSquare,
                                   static_cast<int>(y) / kSquare);
            put(image, k, paint(atlas, layer, px));
        }
    }
    return image;
}

namespace {

// A point in the picture, in pixels from its upper left corner.
struct Spot {
    bool seen = false;
    double x = 0.0, y = 0.0;
};

// Looks straight down from far away.
class FromAbove {
   public:
    FromAbove(const View& view, double radius_km)
        : pixel_(2.0 * view.half_width / view.width),
          km_(pixel_ * radius_km),
          middle_x_(0.5 * view.width),
          middle_y_(0.5 * view.height - view.top) {
        const double lat = view.latitude_deg * kPi / 180.0, lng = view.longitude_deg * kPi / 180.0;
        up_ = {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
        east_ = {-std::sin(lng), std::cos(lng), 0.0};
        north_ = cross(up_, east_);
    }
    double km() const { return km_; }
    double least_km() const { return km_; }
    // The ground at a place in the picture and how wide a pixel is there; 0 beside the planet.
    double ground(double x, double y, Vec3& at) const {
        const Vec3 flat = east_ * ((x - middle_x_) * pixel_) + north_ * ((middle_y_ - y) * pixel_);
        const double left = 1.0 - dot(flat, flat);
        if (left <= 0.0)
            return 0.0;
        const double depth = std::sqrt(left);
        at = up_ * depth + flat;
        // Towards the edge of the disc a pixel covers more and more ground.
        return km_ / std::sqrt(std::max(depth, 0.05));
    }
    // Slopes from the heights to the left, right, above and below.
    Vec3 slope(double, double, const Vec3& at, double left, double right, double above,
               double below) const {
        const double du = (right - left) / (2000.0 * km_), dv = (above - below) / (2000.0 * km_);
        const Vec3 to_east = normalized(cross({0.0, 0.0, 1.0}, at));
        const Vec3 to_north = cross(at, to_east);
        return {du * dot(to_east, east_) + dv * dot(to_east, north_),
                du * dot(to_north, east_) + dv * dot(to_north, north_), 0.0};
    }
    Spot spot(const Vec3& at) const {
        if (dot(at, up_) <= 0.0)
            return {};
        return {true, dot(at, east_) / pixel_ + middle_x_, middle_y_ - dot(at, north_) / pixel_};
    }

   private:
    double pixel_, km_, middle_x_, middle_y_;  // pixel in planet radii
    Vec3 up_, east_, north_;
};

// One tile of a cube around the planet, its sides divided by equal angles.
class OnCube {
   public:
    OnCube(const Tile& tile, double radius_km)
        : radius_km_(radius_km),
          angle_(0.5 * kPi / (static_cast<double>(uint64_t{1} << tile.level) * tile.width)),
          left_(static_cast<double>(tile.x) * tile.width),
          top_(static_cast<double>(tile.y) * tile.width) {
        static constexpr Vec3 kFaces[6][3] = {
            {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},   {{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}},
            {{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
            {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}},  {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}};
        out_ = kFaces[tile.face][0];
        right_ = kFaces[tile.face][1];
        up_ = kFaces[tile.face][2];
    }
    double km() const { return angle_ * radius_km_; }
    // A pixel is never narrower than this: 0.71 at the middle of an edge, less for the
    // slant near a corner.
    double least_km() const { return 0.6 * km(); }
    double ground(double x, double y, Vec3& at) const {
        const double u = std::tan((left_ + x) * angle_ - 0.25 * kPi);
        const double v = std::tan(0.25 * kPi - (top_ + y) * angle_);
        const double square = 1.0 + u * u + v * v;
        at = (out_ + right_ * u + up_ * v) * (1.0 / std::sqrt(square));
        return km() * std::sqrt((1.0 + u * u) * (1.0 + v * v) / (square * std::sqrt(square)));
    }
    Vec3 slope(double x, double y, const Vec3& at, double left, double right, double above,
               double below) const {
        const auto to = [&](double px, double py) {
            Vec3 p;
            ground(px, py, p);
            return p;
        };
        const Vec3 over = (to(x + 1.0, y) - to(x - 1.0, y)) * (1000.0 * radius_km_);
        const Vec3 along = (to(x, y - 1.0) - to(x, y + 1.0)) * (1000.0 * radius_km_);
        const Vec3 to_east = normalized(cross({0.0, 0.0, 1.0}, at));
        const Vec3 to_north = cross(at, to_east);
        const double a = dot(over, to_east), b = dot(over, to_north);
        const double c = dot(along, to_east), d = dot(along, to_north);
        const double area = a * d - b * c;
        if (std::abs(area) < 1e-12 * (dot(over, over) + dot(along, along)))
            return {};
        const double du = right - left, dv = above - below;
        return {(du * d - dv * b) / area, (dv * a - du * c) / area, 0.0};
    }
    Spot spot(const Vec3& at) const {
        const double out = dot(at, out_);
        if (out <= 0.05)
            return {};
        return {true, (std::atan2(dot(at, right_), out) + 0.25 * kPi) / angle_ - left_,
                (0.25 * kPi - std::atan2(dot(at, up_), out)) / angle_ - top_};
    }

   private:
    double radius_km_, angle_, left_, top_;
    Vec3 out_, right_, up_;
};

template <typename Camera>
MapImage picture(const Terrain& terrain, MapLayer layer, const Layers& on, const Camera& camera,
                 uint32_t width, uint32_t rows) {
    Places* const people = on.people;
    Ways* const ways = on.ways;
    const bool with_magic =
        on.magic != nullptr && (layer == MapLayer::natural || layer == MapLayer::magic);
    const WorldAtlas& atlas = terrain.atlas();
    const double km = camera.km();

    // One pixel more on every side, for the slopes at the edge.
    const std::size_t wide = width + std::size_t{2}, high = rows + std::size_t{2};
    std::vector<Pixel> pixels(wide * high);
    std::vector<Vec3> places(wide * high);
    std::vector<uint8_t> seen(wide * high, 0);  // 0 beside the planet
    const auto middle = [](std::size_t i) { return static_cast<double>(i) - 0.5; };
    uint32_t near = 0;
    for (std::size_t j = 0; j < high; ++j) {
        for (std::size_t i = 0; i < wide; ++i) {
            const std::size_t k = j * wide + i;
            const double here = camera.ground(middle(i), middle(j), places[k]);
            if (here <= 0.0)
                continue;
            seen[k] = 1;
            const Vec3& d = places[k];
            pixels[k].km = here;
            pixels[k].ground = terrain.at_direction(d.x, d.y, d.z, here, near);
            near = pixels[k].ground.cell;
        }
    }

    const std::vector<float> crowd = density_for(terrain, layer, people);
    std::optional<TownPicture> towns;
    std::optional<WayPicture> roads;
    const bool with_roads =
        ways != nullptr && (layer == MapLayer::natural || layer == MapLayer::roads);
    if (with_roads || (people != nullptr && layer == MapLayer::natural)) {
        std::vector<uint32_t> cells;
        uint32_t last = kNowhere;
        for (std::size_t k = 0; k < pixels.size(); ++k) {
            if (seen[k] != 0 && pixels[k].ground.cell != last) {
                last = pixels[k].ground.cell;
                for (const uint32_t c : terrain.around(last)) {
                    if (c != kNowhere)
                        cells.push_back(c);
                }
            }
        }
        std::sort(cells.begin(), cells.end());
        cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
        const int columns = static_cast<int>(wide) / kSquare + 1;
        const int lines = static_cast<int>(high) / kSquare + 1;
        const auto where = [&](const Vec3& at, double reach_km) {
            const Spot to = camera.spot(at);
            if (!to.seen)
                return SquareRange{};
            const double x = to.x + 1.0, y = to.y + 1.0;  // the extra pixel
            const double r = reach_km / camera.least_km() + 1.0;
            const auto square_of = [](double v, int count) {
                return static_cast<int>(
                    std::floor(std::clamp(v / kSquare, -1.0, static_cast<double>(count))));
            };
            return SquareRange{std::max(0, square_of(x - r, columns)),
                               std::min(columns - 1, square_of(x + r, columns)),
                               std::max(0, square_of(y - r, lines)),
                               std::min(lines - 1, square_of(y + r, lines))};
        };
        if (people != nullptr && layer == MapLayer::natural) {
            towns.emplace(*people, cells, km);
            towns->sort_over(columns, lines, where);
        }
        if (with_roads) {
            roads.emplace(*ways, cells, km, layer == MapLayer::roads);
            roads->sort_over(columns, lines, where);
        }
    }
    if (layer == MapLayer::natural || layer == MapLayer::rocks || layer == MapLayer::climate ||
        layer == MapLayer::people || layer == MapLayer::roads || layer == MapLayer::magic) {
        for (std::size_t j = 0; j < high; ++j) {
            for (std::size_t i = 0; i < wide; ++i) {
                Pixel& px = pixels[j * wide + i];
                if (seen[j * wide + i] == 0)
                    continue;
                const Vec3& at = places[j * wide + i];
                if (layer == MapLayer::natural)
                    add_plants(terrain, at, px);
                if (towns) {
                    px.cover = towns->at(at, px.ground, px.km, static_cast<int>(i) / kSquare,
                                         static_cast<int>(j) / kSquare);
                    px.woods *= px.cover.woods;
                }
                if (with_magic)
                    add_magic(terrain, *on.magic, at, layer, px);
                if (roads) {
                    px.way = roads->at(at, px.ground, px.km, static_cast<int>(i) / kSquare,
                                       static_cast<int>(j) / kSquare);
                    px.woods *= 1.0 - px.way.share;
                }
                if (layer == MapLayer::people)
                    px.people = terrain.blend(at.x, at.y, at.z, px.ground.cell, crowd);
                if (layer == MapLayer::rocks || layer == MapLayer::climate)
                    px.rock_cell = rock_cell(terrain, at, px);
            }
        }
    }

    MapImage image{width, rows, std::vector<uint8_t>(std::size_t{width} * rows * 3)};
    for (std::size_t y = 0; y < rows; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t k = (y + 1) * wide + x + 1;
            if (seen[k] == 0)
                continue;
            Pixel& px = pixels[k];
            Vec3 fall;
            if (seen[k - 1] != 0 && seen[k + 1] != 0 && seen[k - wide] != 0 && seen[k + wide] != 0)
                fall = camera.slope(
                    middle(x + 1), middle(y + 1), places[k], lit_height(pixels[k - 1], layer),
                    lit_height(pixels[k + 1], layer), lit_height(pixels[k - wide], layer),
                    lit_height(pixels[k + wide], layer));
            const double steeper = exaggeration(km, px.ground.water == Water::sea);
            px.relief = shade(fall.x * steeper, fall.y * steeper);
            put(image, y * width + x, paint(atlas, layer, px));
        }
    }
    return image;
}

}  // namespace

MapImage render_view(const Terrain& terrain, MapLayer layer, const View& view, const Layers& on) {
    check_layers(terrain, layer, on);
    if (view.width < 16 || view.width > 4096 || view.height < 16 || view.height > 4096)
        throw WorldGenError("view width and height must be between 16 and 4096");
    if (!(view.half_width > 0.0 && view.half_width <= 2.0) ||
        !(std::abs(view.latitude_deg) <= 90.0) || !std::isfinite(view.longitude_deg))
        throw WorldGenError("view must have a half width in (0, 2] and a real place");
    if (view.top >= view.height || view.rows > view.height - view.top)
        throw WorldGenError("view rows must lie inside its height");
    return picture(terrain, layer, on, FromAbove(view, terrain.atlas().spec.planet.radius_km),
                   view.width, view.rows != 0 ? view.rows : view.height - view.top);
}

MapImage render_tile(const Terrain& terrain, MapLayer layer, const Tile& tile, const Layers& on) {
    check_layers(terrain, layer, on);
    if (tile.width < 16 || tile.width > 4096)
        throw WorldGenError("tile width must be between 16 and 4096");
    if (tile.face > 5 || tile.level > 20 || tile.x >> tile.level != 0 || tile.y >> tile.level != 0)
        throw WorldGenError("there is no such tile");
    return picture(terrain, layer, on, OnCube(tile, terrain.atlas().spec.planet.radius_km),
                   tile.width, tile.width);
}

void write_png(const MapImage& image, const std::string& file) {
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    const auto put32 = [](std::vector<uint8_t>& to, uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8)
            to.push_back(static_cast<uint8_t>(v >> shift));
    };
    std::array<uint32_t, 256> table{};
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[n] = c;
    }
    const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        put32(out, static_cast<uint32_t>(data.size()));
        const std::size_t begin = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = begin; i < out.size(); ++i)
            crc = table[(crc ^ out[i]) & 0xFFu] ^ (crc >> 8);
        put32(out, crc ^ 0xFFFFFFFFu);
    };

    std::vector<uint8_t> header;
    put32(header, image.width);
    put32(header, image.height);
    header.insert(header.end(), {8, 2, 0, 0, 0});  // 8-bit RGB
    chunk("IHDR", header);

    // Stored, not compressed: larger files, but no compression library.
    std::vector<uint8_t> raw;
    const std::size_t stride = std::size_t{image.width} * 3;
    for (uint32_t y = 0; y < image.height; ++y) {
        raw.push_back(0);
        const auto row = image.rgb.begin() + static_cast<std::ptrdiff_t>(y * stride);
        raw.insert(raw.end(), row, row + static_cast<std::ptrdiff_t>(stride));
    }
    std::vector<uint8_t> packed = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (std::size_t from = 0; from < raw.size(); from += 65535) {
        const std::size_t size = std::min<std::size_t>(65535, raw.size() - from);
        packed.push_back(from + size == raw.size() ? 1 : 0);
        packed.push_back(static_cast<uint8_t>(size & 0xFFu));
        packed.push_back(static_cast<uint8_t>(size >> 8));
        packed.push_back(static_cast<uint8_t>(~size & 0xFFu));
        packed.push_back(static_cast<uint8_t>((~size >> 8) & 0xFFu));
        for (std::size_t i = from; i < from + size; ++i) {
            packed.push_back(raw[i]);
            a = (a + raw[i]) % 65521;
            b = (b + a) % 65521;
        }
    }
    put32(packed, (b << 16) | a);
    chunk("IDAT", packed);
    chunk("IEND", {});

    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(out.data()),
                 static_cast<std::streamsize>(out.size()));
    stream.close();
    if (!stream)
        throw WorldGenError("cannot write " + file);
}

}  // namespace worldgen
