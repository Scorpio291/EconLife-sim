#include "worldgen/export.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "made.h"
#include "png.h"

using namespace worldgen;

namespace {

using Files = std::map<std::string, std::vector<uint8_t>>;

TakeFile into(Files& files) {
    return [&files](const std::string& name, const std::vector<uint8_t>& bytes) {
        files[name] = bytes;
    };
}

uint32_t read32(const std::vector<uint8_t>& b, std::size_t at) {
    return uint32_t{b[at]} << 24 | uint32_t{b[at + 1]} << 16 | uint32_t{b[at + 2]} << 8 |
           uint32_t{b[at + 3]};
}

// Reads back a PNG with one data chunk of stored blocks or of one block with fixed codes.
std::vector<uint8_t> pixels_of(const std::vector<uint8_t>& png, std::size_t stride) {
    REQUIRE(png.size() > 57);
    const std::size_t size = read32(png, 33), begin = 41 + 2, end = 41 + size - 4;
    std::vector<uint8_t> raw;
    std::size_t bit = begin * 8;
    const auto take = [&](int count) {
        uint32_t v = 0;
        for (int k = 0; k < count; ++k, ++bit)
            v |= static_cast<uint32_t>((png.at(bit / 8) >> (bit % 8)) & 1) << k;
        return v;
    };
    const auto turned = [&](int count) {
        uint32_t v = 0;
        for (int k = 0; k < count; ++k)
            v = v << 1 | take(1);
        return v;
    };
    for (bool last = false; !last;) {
        last = take(1) == 1;
        const uint32_t kind = take(2);
        REQUIRE(kind < 2);
        if (kind == 0) {
            std::size_t at = (bit + 7) / 8;
            const std::size_t count = png.at(at) | std::size_t{png.at(at + 1)} << 8;
            at += 4;
            for (std::size_t k = 0; k < count; ++k)
                raw.push_back(png.at(at + k));
            bit = (at + count) * 8;
            continue;
        }
        while (true) {
            uint32_t code = turned(7), symbol = 0;
            if (code < 24) {
                symbol = 256 + code;
            } else {
                code = code << 1 | take(1);
                if (code < 0xC0)
                    symbol = code - 0x30;
                else if (code < 0xC8)
                    symbol = 280 + code - 0xC0;
                else
                    symbol = 144 + (code << 1 | take(1)) - 0x190;
            }
            if (symbol == 256)
                break;
            if (symbol < 256) {
                raw.push_back(static_cast<uint8_t>(symbol));
                continue;
            }
            uint32_t length = 258;
            if (symbol < 265) {
                length = symbol - 254;
            } else if (symbol < 285) {
                const uint32_t more = (symbol - 261) / 4;
                length = ((4 + (symbol - 265) % 4) << more) + 3 + take(static_cast<int>(more));
            }
            const std::size_t back = turned(5) + 1;
            REQUIRE(back <= raw.size());
            for (uint32_t k = 0; k < length; ++k)
                raw.push_back(raw[raw.size() - back]);
        }
    }
    REQUIRE((bit + 7) / 8 == end);
    uint32_t a = 1, b = 0;
    for (const uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    REQUIRE(read32(png, end) == (b << 16 | a));
    std::vector<uint8_t> out;
    REQUIRE(raw.size() % (stride + 1) == 0);
    for (std::size_t k = 0; k < raw.size(); ++k) {
        if (k % (stride + 1) != 0)
            out.push_back(raw[k]);
    }
    return out;
}

double in_json(const Files& files, const std::string& key) {
    const std::vector<uint8_t>& b = files.at("export.json");
    const std::string text(b.begin(), b.end());
    const std::size_t at = text.find("\"" + key + "\":");
    REQUIRE(at != std::string::npos);
    return std::stod(text.substr(at + key.size() + 3));
}

WorldSpec small_planet() {
    WorldSpec spec;
    spec.seed = 15;
    spec.base_resolution = 2;
    return spec;
}

// Some place on a coast.
ExportArea coast(const WorldAtlas& atlas) {
    const PhysicalLayer& p = atlas.physical;
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        const uint32_t to = p.downstream[i];
        if (std::abs(p.latitude_deg[i]) < 50.0f && p.elevation_m[i] > 50.0f && to != kNowhere &&
            p.surface[to] == static_cast<uint8_t>(Surface::ocean))
            return {static_cast<double>(p.latitude_deg[i]), static_cast<double>(p.longitude_deg[i]),
                    600.0};
    }
    FAIL("no coast");
    return {};
}

}  // namespace

TEST_CASE("PNG files hold what was put in them", "[worldgen][export]") {
    std::vector<uint8_t> busy, calm;
    for (uint32_t k = 0; k < 300 * 40 * 3; ++k) {
        busy.push_back(static_cast<uint8_t>((k * 2654435761u) >> 24));
        calm.push_back(k < 9000 ? 200 : static_cast<uint8_t>(k / 3000));
    }
    for (const auto& [channels, bits] : {std::pair{3u, 8u}, {1u, 8u}, {1u, 16u}}) {
        for (const std::vector<uint8_t>* all : {&busy, &calm}) {
            const std::size_t stride = std::size_t{300} * channels * bits / 8;
            const std::vector<uint8_t> part(
                all->begin(), all->begin() + static_cast<std::ptrdiff_t>(stride * 40));
            REQUIRE(pixels_of(png_file(300, 40, channels, bits, part), stride) == part);
        }
    }
}

TEST_CASE("An export holds the ground of the terrain", "[worldgen][export]") {
    const WorldAtlas atlas = made(small_planet());
    const Terrain terrain(atlas);
    const ExportArea area = coast(atlas);
    ExportOptions options;
    options.points = 65;
    options.threads = 1;
    Files files;
    export_area(terrain, area, options, into(files));

    const std::vector<uint8_t>& height = files.at("height.r16");
    const std::vector<uint8_t>& surface = files.at("surface.r16");
    REQUIRE(height.size() == 65u * 65u * 2u);
    const double low = in_json(files, "lowest_m"), step = in_json(files, "meters_per_step");
    const auto meters = [&](const std::vector<uint8_t>& file, std::size_t k) {
        return low + step * (file[2 * k] + 256 * file[2 * k + 1]);
    };
    const std::vector<uint8_t> water = pixels_of(files.at("water.png"), 65);
    const std::vector<uint8_t> high_first = pixels_of(files.at("height.png"), 130);
    std::size_t wet = 0;
    // Along the line from north to south through the middle, where latitude gives the place.
    const double spacing_km = area.across_km / 64.0, radius = atlas.spec.planet.radius_km;
    for (std::size_t y = 0; y < 65; ++y) {
        const double off = std::asin((32.0 - static_cast<double>(y)) * spacing_km / radius);
        const double lat = area.latitude_deg + off * 180.0 / 3.14159265358979323846;
        const GroundPoint g =
            terrain.at(lat, area.longitude_deg, spacing_km / std::sqrt(std::cos(off)));
        const std::size_t k = y * 65 + 32;
        CAPTURE(y);
        REQUIRE(std::abs(meters(height, k) - g.elevation_m) < step + 0.01);
        REQUIRE((water[k] == 255) == (g.water != Water::none));
        REQUIRE(high_first[2 * k] == height[2 * k + 1]);
        REQUIRE(high_first[2 * k + 1] == height[2 * k]);
    }
    for (std::size_t k = 0; k < water.size(); ++k) {
        wet += water[k] != 0 ? 1u : 0u;
        REQUIRE(meters(surface, k) >= meters(height, k));
        if (water[k] == 0)
            REQUIRE(surface[2 * k] == height[2 * k]);
    }
    REQUIRE(wet > 0);
    REQUIRE(wet < water.size());

    // Ground types fill every place, and the bed is just where the water is.
    std::vector<int> sum(water.size());
    for (const auto& [name, bytes] : files) {
        if (name.rfind("ground_", 0) != 0)
            continue;
        const std::vector<uint8_t> type = pixels_of(bytes, 65);
        for (std::size_t k = 0; k < sum.size(); ++k)
            sum[k] += type[k];
        if (name == "ground_bed.png")
            REQUIRE(type == water);
    }
    REQUIRE(sum == std::vector<int>(sum.size(), 255));

    options.threads = 3;
    Files again;
    export_area(terrain, area, options, into(again));
    REQUIRE(files == again);
}

TEST_CASE("An export lists the deposits where they lie", "[worldgen][export]") {
    const WorldAtlas atlas = made(small_planet());
    const Terrain terrain(atlas);
    REQUIRE(atlas.deposits.size() > 0);
    ExportOptions options;
    options.points = 33;
    Files files;
    export_area(terrain, {atlas.deposits.latitude_deg[0], atlas.deposits.longitude_deg[0], 100.0},
                options, into(files));
    const std::vector<uint8_t>& list = files.at("deposits.csv");
    REQUIRE(std::string(list.begin(), list.end()).find("\n16.00,16.00,") != std::string::npos);
}

TEST_CASE("Exports take only sizes that the engine takes", "[worldgen][export]") {
    const WorldAtlas atlas = made(small_planet());
    const Terrain terrain(atlas);
    Files files;
    const auto attempt = [&](Engine engine, uint32_t points, double across) {
        ExportOptions options;
        options.engine = engine;
        options.points = points;
        export_area(terrain, {10.0, 20.0, across}, options, into(files));
    };
    REQUIRE_THROWS_AS(attempt(Engine::unity, 1024, 50.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::unity, 8193, 50.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::unreal, 1025, 50.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::godot, 10000, 50.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::any, 65, 0.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::any, 65, 4000.0), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::any, 65, std::nan("")), WorldGenError);
    REQUIRE_THROWS_AS(attempt(Engine::godot, 1024, 103.0), WorldGenError);
    REQUIRE(files.empty());
    attempt(Engine::unity, 33, 50.0);
    attempt(Engine::unreal, 127, 50.0);
    REQUIRE(engine_from_name("godot") == Engine::godot);
    REQUIRE_THROWS_AS(engine_from_name("cryengine"), WorldGenError);
}

TEST_CASE("A whole planet can be exported", "[worldgen][export]") {
    const WorldAtlas atlas = made(small_planet());
    const Terrain terrain(atlas);
    Files files;
    export_planet(terrain, 128, into(files));
    REQUIRE(files.at("height.r16").size() == 128u * 64u * 2u);
    REQUIRE(pixels_of(files.at("color.png"), 128 * 3).size() == 128u * 64u * 3u);
    REQUIRE_THROWS_AS(export_planet(terrain, 127, into(files)), WorldGenError);
    REQUIRE_THROWS_AS(export_planet(terrain, 16384, into(files)), WorldGenError);
}
