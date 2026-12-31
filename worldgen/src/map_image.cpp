#include "worldgen/map_image.h"

#include <h3api.h>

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

// Neighbours of every cell, itself first; kNoCell fills the gap at pentagons.
std::vector<std::array<uint32_t, 7>> neighbourhoods(const PhysicalLayer& p) {
    std::vector<std::array<uint32_t, 7>> out(p.cell.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i].fill(kNoCell);
        out[i][0] = static_cast<uint32_t>(i);
        H3Index disk[7] = {};
        if (gridDisk(p.cell[i], 1, disk) != E_SUCCESS)
            throw WorldGenError("H3 failed: gridDisk");
        std::size_t next = 1;
        for (const H3Index c : disk) {
            if (c != 0 && c != p.cell[i])
                out[i][next++] = find_cell(p.cell, c);
        }
    }
    return out;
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
    if (width < 16 || width > 16384)
        throw WorldGenError("map width must be between 16 and 16384");
    const uint32_t height = width / 2;
    const PhysicalLayer& p = atlas.physical;

    std::vector<Vec3> centers(atlas.cell_count());
    for (std::size_t i = 0; i < centers.size(); ++i) {
        const double lat = static_cast<double>(p.latitude_deg[i]) * kPi / 180.0;
        const double lng = static_cast<double>(p.longitude_deg[i]) * kPi / 180.0;
        centers[i] = {std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    }
    // Spacing of neighbouring hexagons with the average area.
    const double cell_area = 4.0 * kPi / static_cast<double>(atlas.cell_count());
    const double spacing = std::sqrt(cell_area * 2.0 / std::sqrt(3.0));

    const auto around = neighbourhoods(p);
    const double reach = 1.25 * spacing;

    const std::size_t pixels = std::size_t{width} * height;
    std::vector<uint32_t> at(pixels);
    std::vector<double> metres(pixels);
    uint32_t row_start = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const double lat = (90.0 - (y + 0.5) * 180.0 / height) * kPi / 180.0;
        uint32_t cell = row_start;
        for (uint32_t x = 0; x < width; ++x) {
            const double lng = ((x + 0.5) * 360.0 / width - 180.0) * kPi / 180.0;
            const Vec3 point{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng),
                             std::sin(lat)};
            // The nearest centre is at most a step or two from the last pixel's.
            double best = dot(point, centers[cell]);
            for (bool moved = true; moved;) {
                moved = false;
                for (const uint32_t c : around[cell]) {
                    if (c != kNoCell && dot(point, centers[c]) > best) {
                        best = dot(point, centers[c]);
                        cell = c;
                        moved = true;
                        break;
                    }
                }
            }
            if (x == 0)
                row_start = cell;
            // Height between centres: neighbours count for less the farther away
            // they are, and for nothing beyond `reach`, so there are no steps.
            double sum = 0.0, weight = 0.0;
            for (const uint32_t c : around[cell]) {
                if (c == kNoCell)
                    continue;
                const double t = std::max(0.0, 1.0 - length(point - centers[c]) / reach);
                const double w = t * t + 1e-9;
                sum += w * static_cast<double>(p.elevation_m[c]);
                weight += w;
            }
            const std::size_t k = std::size_t{y} * width + x;
            at[k] = cell;
            metres[k] = sum / weight;
        }
    }

    // The drawn coast follows the smoothed height, so it does not show hexagons.
    // Only cells beside the ocean can be under it; basins stay dry.
    std::vector<uint8_t> can_flood(atlas.cell_count(), 0);
    for (std::size_t i = 0; i < can_flood.size(); ++i) {
        if (p.surface[i] != static_cast<uint8_t>(Surface::ocean))
            continue;
        for (const uint32_t c : around[i]) {
            if (c != kNoCell && p.surface[c] != static_cast<uint8_t>(Surface::basin))
                can_flood[c] = 1;
        }
    }

    MapImage image{width, height, std::vector<uint8_t>(pixels * 3)};
    const double km_per_row = kPi * atlas.spec.planet.radius_km / height;
    for (uint32_t y = 0; y < height; ++y) {
        const double lat = (90.0 - (y + 0.5) * 180.0 / height) * kPi / 180.0;
        const double km_per_column = km_per_row * std::max(0.05, std::cos(lat));
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t row = std::size_t{y} * width;
            const std::size_t k = row + x;
            const uint32_t i = at[k];
            const bool sea = can_flood[i] != 0 && metres[k] < 0.0;
            const auto shaded = [&](double exaggeration) {
                const double west = metres[row + (x + width - 1) % width];
                const double east = metres[row + (x + 1) % width];
                const double north = metres[y > 0 ? k - width : k];
                const double south = metres[y + 1 < height ? k + width : k];
                const double dx = (east - west) / (2000.0 * km_per_column) * exaggeration;
                const double dy = (north - south) / (2000.0 * km_per_row) * exaggeration;
                // Light from the north-west, 45 degrees up.
                const Vec3 normal = normalized({-dx, -dy, 1.0});
                return dot(normal, normalized({-1.0, 1.0, std::sqrt(2.0)})) / std::sqrt(0.5);
            };
            Color color{};
            double light = 1.0;
            switch (layer) {
                case MapLayer::elevation:
                    color = sea ? ramp(kSea, metres[k]) : ramp(kLand, metres[k]);
                    light = shaded(sea ? 18.0 : 45.0);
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
                    color = ramp(kSun, static_cast<double>(p.insolation_wm2[i]) /
                                           atlas.summary.solar_constant_wm2);
                    light = sea ? 0.85 : 1.0;
                    break;
            }
            for (std::size_t c = 0; c < 3; ++c)
                image.rgb[k * 3 + c] =
                    static_cast<uint8_t>(std::clamp(color[c] * light, 0.0, 255.0));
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
