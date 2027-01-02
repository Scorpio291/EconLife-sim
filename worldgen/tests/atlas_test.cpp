#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>

#include "made.h"
#include "worldgen/generator.h"
#include "worldgen/map_image.h"

using namespace worldgen;
namespace fs = std::filesystem;

namespace {

WorldSpec small_spec() {
    WorldSpec spec;
    spec.seed = 11;
    spec.base_resolution = 2;
    return spec;
}

WorldAtlas small_atlas() {
    return made(small_spec());
}

// Each case has a folder of its own, because ctest runs cases at the same time.
struct Folder {
    fs::path path;
    explicit Folder(const char* name)
        : path(fs::temp_directory_path() / (std::string("worldgen_test_") + name)) {
        fs::remove_all(path);
    }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

}  // namespace

TEST_CASE("worldgen: an atlas survives saving and loading unchanged", "[worldgen]") {
    const Folder folder("round_trip");
    const WorldAtlas saved = generate(small_spec());
    save_atlas(saved, folder.path.string());
    const WorldAtlas loaded = load_atlas(folder.path.string());

    REQUIRE(content_hash(loaded) == content_hash(saved));
    REQUIRE(loaded.spec.seed == saved.spec.seed);
    REQUIRE(loaded.plates.size() == saved.plates.size());
    REQUIRE(loaded.physical.cell == saved.physical.cell);
    REQUIRE(loaded.physical.elevation_m == saved.physical.elevation_m);
    REQUIRE(loaded.physical.area_km2 == saved.physical.area_km2);
    REQUIRE(loaded.physical.setting == saved.physical.setting);
    REQUIRE(loaded.deposits.ore_tonnes == saved.deposits.ore_tonnes);
    REQUIRE(loaded.deposits.size() > 0);
    REQUIRE(loaded.deposit_types.size() == saved.deposit_types.size());
    REQUIRE(loaded.deltas.size() > 0);
    REQUIRE(loaded.deltas.height_m == saved.deltas.height_m);
    REQUIRE(loaded.deltas.flow_m3s == saved.deltas.flow_m3s);
    REQUIRE(loaded.summary.ocean_volume_km3 == saved.summary.ocean_volume_km3);
}

TEST_CASE("worldgen: a changed or incomplete atlas is refused", "[worldgen]") {
    const Folder folder("damage");
    save_atlas(small_atlas(), folder.path.string());

    SECTION("one byte changed") {
        std::fstream f(folder.path / "physical" / "elevation_m.bin",
                       std::ios::in | std::ios::out | std::ios::binary);
        char byte = 0;
        f.read(&byte, 1);
        f.seekp(0);
        byte = static_cast<char>(byte ^ 1);
        f.write(&byte, 1);
    }
    SECTION("column missing") {
        fs::remove(folder.path / "physical" / "plate.bin");
    }
    SECTION("column cut short") {
        fs::resize_file(folder.path / "physical" / "cell.bin", 100);
    }
    SECTION("no manifest") {
        fs::remove(folder.path / "manifest.json");
    }
    REQUIRE_THROWS_AS(load_atlas(folder.path.string()), WorldGenError);
}

TEST_CASE("worldgen: cells are found by index and by position", "[worldgen]") {
    const WorldAtlas atlas = small_atlas();
    for (std::size_t i = 0; i < atlas.cell_count(); i += 53) {
        REQUIRE(atlas.index_of(atlas.physical.cell[i]) == i);
        REQUIRE(atlas.index_at(static_cast<double>(atlas.physical.latitude_deg[i]),
                               static_cast<double>(atlas.physical.longitude_deg[i])) == i);
    }
    REQUIRE_THROWS_AS(atlas.index_of(0), WorldGenError);
}

TEST_CASE("worldgen: maps and tables are written", "[worldgen]") {
    const Folder folder("map");
    fs::create_directories(folder.path);
    const WorldAtlas atlas = small_atlas();
    for (const char* name : {"natural", "elevation", "temperature", "precipitation", "plates",
                             "boundaries", "crust_age", "insolation"}) {
        const MapImage image = render_map(atlas, map_layer_from_name(name), 128);
        REQUIRE(image.height == 64);
        REQUIRE(image.rgb.size() == 128u * 64u * 3u);
    }
    REQUIRE_THROWS_AS(map_layer_from_name("prices"), WorldGenError);

    const fs::path png = folder.path / "map.png";
    write_png(render_map(atlas, MapLayer::elevation, 128), png.string());
    std::ifstream in(png, std::ios::binary);
    std::string start(8, '\0');
    in.read(start.data(), 8);
    REQUIRE(start == "\x89PNG\r\n\x1a\n");

    const fs::path csv = folder.path / "cells.csv";
    export_csv(atlas, csv.string());
    std::ifstream table(csv);
    std::string line;
    std::size_t lines = 0;
    while (std::getline(table, line))
        ++lines;
    REQUIRE(lines == atlas.cell_count() + 1);
}
