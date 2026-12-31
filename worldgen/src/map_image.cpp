#include "worldgen/map_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>

#include "grid.h"
#include "random.h"

namespace worldgen {

namespace {

using Color = std::array<double, 3>;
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

Color paint(const WorldAtlas& atlas, MapLayer layer, const GroundPoint& ground, double relief) {
    const PhysicalLayer& p = atlas.physical;
    const uint32_t i = ground.cell;
    const bool sea = ground.sea;
    Color color{};
    double light = 1.0;
    switch (layer) {
        case MapLayer::elevation:
            color = ramp(sea ? kSea : kLand, ground.elevation_m);
            light = relief;
            break;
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
    return color;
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
    throw WorldGenError("unknown map layer '" + name +
                        "'; use elevation, plates, boundaries, crust_age or insolation");
}

MapImage render_map(const WorldAtlas& atlas, MapLayer layer, uint32_t width) {
    return render_map(Terrain(atlas), layer, width);
}

MapImage render_map(const Terrain& terrain, MapLayer layer, uint32_t width) {
    if (width < 16 || width > 16384)
        throw WorldGenError("map width must be between 16 and 16384");
    const WorldAtlas& atlas = terrain.atlas();
    const uint32_t height = width / 2;
    const double km_per_row = kPi * atlas.spec.planet.radius_km / height;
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
            const double dx = ground[row + (x + 1) % width].elevation_m -
                              ground[row + (x + width - 1) % width].elevation_m;
            const double dy = ground[y > 0 ? k - width : k].elevation_m -
                              ground[y + 1 < height ? k + width : k].elevation_m;
            const double steeper = exaggeration(km_per_row, ground[k].sea);
            put(image, k,
                paint(atlas, layer, ground[k],
                      shade(dx / (2000.0 * km_per_column) * steeper,
                            dy / (2000.0 * km_per_row) * steeper)));
        }
    }
    return image;
}

MapImage render_view(const Terrain& terrain, MapLayer layer, const View& view) {
    if (view.width < 16 || view.width > 4096 || view.height < 16 || view.height > 4096)
        throw WorldGenError("view width and height must be between 16 and 4096");
    if (!(view.half_width > 0.0 && view.half_width <= 2.0) ||
        !(std::abs(view.latitude_deg) <= 90.0) || !std::isfinite(view.longitude_deg))
        throw WorldGenError("view must have a half width in (0, 2] and a real place");
    const WorldAtlas& atlas = terrain.atlas();
    const double lat = view.latitude_deg * kPi / 180.0, lng = view.longitude_deg * kPi / 180.0;
    const Vec3 up{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    const Vec3 east{-std::sin(lng), std::cos(lng), 0.0};
    const Vec3 north = cross(up, east);
    const double pixel = 2.0 * view.half_width / view.width;  // in planet radii
    const double km = pixel * atlas.spec.planet.radius_km;

    // One pixel more on every side, for the slopes at the edge.
    const std::size_t wide = view.width + std::size_t{2}, high = view.height + std::size_t{2};
    std::vector<GroundPoint> ground(wide * high);
    std::vector<double> depth(wide * high, 0.0);  // towards the viewer; 0 beside the planet
    uint32_t near = 0;
    for (std::size_t j = 0; j < high; ++j) {
        const double v = (0.5 * view.height + 0.5 - static_cast<double>(j)) * pixel;
        for (std::size_t i = 0; i < wide; ++i) {
            const double u = (static_cast<double>(i) - 0.5 * view.width - 0.5) * pixel;
            const double left = 1.0 - u * u - v * v;
            if (left <= 0.0)
                continue;
            const std::size_t k = j * wide + i;
            depth[k] = std::sqrt(left);
            const Vec3 d = up * depth[k] + east * u + north * v;
            // Towards the edge of the disc a pixel covers more and more ground.
            ground[k] =
                terrain.at_direction(d.x, d.y, d.z, km / std::sqrt(std::max(depth[k], 0.05)), near);
            near = ground[k].cell;
        }
    }

    MapImage image{view.width, view.height,
                   std::vector<uint8_t>(std::size_t{view.width} * view.height * 3)};
    for (std::size_t y = 0; y < view.height; ++y) {
        for (std::size_t x = 0; x < view.width; ++x) {
            const std::size_t k = (y + 1) * wide + x + 1;
            if (depth[k] <= 0.0)
                continue;
            double light = 1.0;
            if (depth[k - 1] > 0.0 && depth[k + 1] > 0.0 && depth[k - wide] > 0.0 &&
                depth[k + wide] > 0.0) {
                // Slopes along the picture, turned to slopes along the ground.
                const double du =
                    (ground[k + 1].elevation_m - ground[k - 1].elevation_m) / (2000.0 * km);
                const double dv =
                    (ground[k - wide].elevation_m - ground[k + wide].elevation_m) / (2000.0 * km);
                const double u = (static_cast<double>(x) + 0.5 - 0.5 * view.width) * pixel;
                const double v = (0.5 * view.height - 0.5 - static_cast<double>(y)) * pixel;
                const Vec3 d = up * depth[k] + east * u + north * v;
                const Vec3 to_east = normalized(cross({0.0, 0.0, 1.0}, d));
                const Vec3 to_north = cross(d, to_east);
                const double steeper = exaggeration(km, ground[k].sea);
                light = shade((du * dot(to_east, east) + dv * dot(to_east, north)) * steeper,
                              (du * dot(to_north, east) + dv * dot(to_north, north)) * steeper);
            }
            put(image, y * view.width + x, paint(atlas, layer, ground[k], light));
        }
    }
    return image;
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
