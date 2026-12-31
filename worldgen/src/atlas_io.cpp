#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string_view>
#include <type_traits>

#include "worldgen/world_atlas.h"

namespace worldgen {

using nlohmann::json;
namespace fs = std::filesystem;

static_assert(std::endian::native == std::endian::little,
              "atlas files are little-endian; add byte swapping for this platform");

namespace {

// The single list of stored columns. Saving, loading, hashing and CSV export
// all go through it, so none of them can forget a column.
template <typename Layer, typename Visitor>
void for_each_column(Layer& p, Visitor&& visit) {
    visit("cell", p.cell);
    visit("latitude_deg", p.latitude_deg);
    visit("longitude_deg", p.longitude_deg);
    visit("area_km2", p.area_km2);
    visit("plate", p.plate);
    visit("crust", p.crust);
    visit("boundary", p.boundary);
    visit("surface", p.surface);
    visit("closing_rate_cm_per_year", p.closing_rate_cm_per_year);
    visit("crust_thickness_km", p.crust_thickness_km);
    visit("ocean_crust_age_myr", p.ocean_crust_age_myr);
    visit("elevation_m", p.elevation_m);
    visit("insolation_wm2", p.insolation_wm2);
    visit("temperature_c", p.temperature_c);
    visit("precipitation_mm", p.precipitation_mm);
    visit("water_level_m", p.water_level_m);
    visit("downstream", p.downstream);
    visit("discharge_m3s", p.discharge_m3s);
}

template <typename T>
const char* type_name() {
    if constexpr (std::is_same_v<T, uint8_t>)
        return "u8";
    else if constexpr (std::is_same_v<T, uint16_t>)
        return "u16";
    else if constexpr (std::is_same_v<T, uint32_t>)
        return "u32";
    else if constexpr (std::is_same_v<T, uint64_t>)
        return "u64";
    else if constexpr (std::is_same_v<T, float>)
        return "f32";
    else {
        static_assert(std::is_same_v<T, double>);
        return "f64";
    }
}

class Fnv1a {
   public:
    void add(const void* data, std::size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < bytes; ++i)
            hash_ = (hash_ ^ p[i]) * 0x100000001B3ULL;
    }
    void add(const std::string& s) {
        const uint64_t size = s.size();
        add(&size, sizeof(size));
        add(s.data(), s.size());
    }
    uint64_t value() const { return hash_; }

   private:
    uint64_t hash_ = 0xCBF29CE484222325ULL;
};

std::string hex(uint64_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}

json plates_json(const WorldAtlas& atlas) {
    json out = json::array();
    for (const Plate& p : atlas.plates) {
        out.push_back({{"axis", {p.axis_x, p.axis_y, p.axis_z}},
                       {"speed_cm_per_year", p.speed_cm_per_year},
                       {"area_km2", p.area_km2},
                       {"continental_fraction", p.continental_fraction}});
    }
    return out;
}

json summary_json(const PlanetSummary& s) {
    return {{"surface_area_km2", s.surface_area_km2},
            {"land_fraction", s.land_fraction},
            {"ocean_volume_km3", s.ocean_volume_km3},
            {"max_elevation_m", s.max_elevation_m},
            {"min_elevation_m", s.min_elevation_m},
            {"mean_land_elevation_m", s.mean_land_elevation_m},
            {"solar_constant_wm2", s.solar_constant_wm2},
            {"mean_temperature_c", s.mean_temperature_c},
            {"mean_land_precipitation_mm", s.mean_land_precipitation_mm},
            {"lake_area_km2", s.lake_area_km2},
            {"largest_river_m3s", s.largest_river_m3s}};
}

void write_file(const fs::path& path, const void* data, std::size_t bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
    out.close();
    if (!out)
        throw WorldGenError("cannot write " + path.string());
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw WorldGenError("cannot read " + path.string());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

uint64_t content_hash(const WorldAtlas& atlas) {
    Fnv1a hash;
    hash.add(&atlas.schema_version, sizeof(atlas.schema_version));
    hash.add(spec_to_json(atlas.spec));
    hash.add(plates_json(atlas).dump());
    hash.add(summary_json(atlas.summary).dump());
    for_each_column(atlas.physical, [&](const char* name, const auto& column) {
        using T = typename std::decay_t<decltype(column)>::value_type;
        hash.add(name);
        hash.add(type_name<T>());
        hash.add(column.data(), column.size() * sizeof(T));
    });
    return hash.value();
}

void save_atlas(const WorldAtlas& atlas, const std::string& directory) {
    const fs::path root(directory);
    std::error_code error;
    fs::create_directories(root / "physical", error);
    if (error)
        throw WorldGenError("cannot create " + root.string() + ": " + error.message());

    json columns = json::array();
    for_each_column(atlas.physical, [&](const char* name, const auto& column) {
        using T = typename std::decay_t<decltype(column)>::value_type;
        const std::string file = std::string("physical/") + name + ".bin";
        write_file(root / file, column.data(), column.size() * sizeof(T));
        columns.push_back({{"name", name}, {"type", type_name<T>()}, {"file", file}});
    });
    const std::string plates = plates_json(atlas).dump(2) + "\n";
    write_file(root / "plates.json", plates.data(), plates.size());

    // The manifest goes last: an interrupted save has none and will not load.
    const json manifest = {
        {"schema_version", atlas.schema_version},
        {"content_hash", hex(content_hash(atlas))},
        {"cell_count", atlas.cell_count()},
        {"byte_order", "little"},
        {"spec", json::parse(spec_to_json(atlas.spec))},
        {"summary", summary_json(atlas.summary)},
        {"layers", {{"physical", columns}}},
        {"codes",
         {{"crust", {"oceanic", "continental"}},
          {"surface", {"ocean", "land", "basin"}},
          {"boundary",
           {"none", "divergent", "transform", "collision", "subduction_upper",
            "subduction_lower"}}}},
    };
    const std::string text = manifest.dump(2) + "\n";
    write_file(root / "manifest.json", text.data(), text.size());
}

WorldAtlas load_atlas(const std::string& directory) {
    const fs::path root(directory);
    WorldAtlas atlas;
    std::string expected_hash;
    try {
        const json manifest = json::parse(read_file(root / "manifest.json"));
        atlas.schema_version = manifest.at("schema_version").get<uint32_t>();
        if (atlas.schema_version != kAtlasSchemaVersion)
            throw WorldGenError("atlas version " + std::to_string(atlas.schema_version) +
                                " is not supported");
        expected_hash = manifest.at("content_hash").get<std::string>();
        atlas.spec = spec_from_json(manifest.at("spec").dump());
        const json& s = manifest.at("summary");
        s.at("surface_area_km2").get_to(atlas.summary.surface_area_km2);
        s.at("land_fraction").get_to(atlas.summary.land_fraction);
        s.at("ocean_volume_km3").get_to(atlas.summary.ocean_volume_km3);
        s.at("max_elevation_m").get_to(atlas.summary.max_elevation_m);
        s.at("min_elevation_m").get_to(atlas.summary.min_elevation_m);
        s.at("mean_land_elevation_m").get_to(atlas.summary.mean_land_elevation_m);
        s.at("solar_constant_wm2").get_to(atlas.summary.solar_constant_wm2);
        s.at("mean_temperature_c").get_to(atlas.summary.mean_temperature_c);
        s.at("mean_land_precipitation_mm").get_to(atlas.summary.mean_land_precipitation_mm);
        s.at("lake_area_km2").get_to(atlas.summary.lake_area_km2);
        s.at("largest_river_m3s").get_to(atlas.summary.largest_river_m3s);
        const auto cells = manifest.at("cell_count").get<std::size_t>();

        for (const json& p : json::parse(read_file(root / "plates.json"))) {
            Plate plate;
            p.at("axis").at(0).get_to(plate.axis_x);
            p.at("axis").at(1).get_to(plate.axis_y);
            p.at("axis").at(2).get_to(plate.axis_z);
            p.at("speed_cm_per_year").get_to(plate.speed_cm_per_year);
            p.at("area_km2").get_to(plate.area_km2);
            p.at("continental_fraction").get_to(plate.continental_fraction);
            atlas.plates.push_back(plate);
        }
        // File names come from this list, never from the manifest, so a manifest
        // cannot point the loader outside its own folder.
        for_each_column(atlas.physical, [&](const char* name, auto& column) {
            using T = typename std::decay_t<decltype(column)>::value_type;
            const fs::path file = root / "physical" / (std::string(name) + ".bin");
            const std::string bytes = read_file(file);
            if (bytes.size() / sizeof(T) != cells || bytes.size() % sizeof(T) != 0)
                throw WorldGenError(file.string() + " has the wrong size");
            column.resize(cells);
            if (cells > 0)
                std::memcpy(column.data(), bytes.data(), bytes.size());
        });
    } catch (const json::exception& e) {
        throw WorldGenError("damaged atlas in " + root.string() + ": " + e.what());
    }
    if (hex(content_hash(atlas)) != expected_hash)
        throw WorldGenError("atlas in " + root.string() + " does not match its content hash");
    return atlas;
}

void export_csv(const WorldAtlas& atlas, const std::string& file) {
    std::ofstream out(file, std::ios::trunc);
    const char* separator = "";
    for_each_column(atlas.physical, [&](const char* name, const auto&) {
        out << separator << name;
        separator = ",";
    });
    out << '\n';
    for (std::size_t i = 0; i < atlas.cell_count(); ++i) {
        separator = "";
        for_each_column(atlas.physical, [&](const char* name, const auto& column) {
            using T = typename std::decay_t<decltype(column)>::value_type;
            out << separator;
            separator = ",";
            if (std::string_view(name) == "cell")
                out << hex(static_cast<uint64_t>(column[i]));  // as H3 tools write it
            else if constexpr (std::is_floating_point_v<T>)
                out << std::setprecision(std::numeric_limits<T>::max_digits10) << column[i];
            else
                out << static_cast<uint64_t>(column[i]);
        });
        out << '\n';
    }
    out.close();
    if (!out)
        throw WorldGenError("cannot write " + file);
}

}  // namespace worldgen
