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
    visit("coldest_month_c", p.coldest_month_c);
    visit("warmest_month_c", p.warmest_month_c);
    visit("precipitation_mm", p.precipitation_mm);
    visit("driest_month_mm", p.driest_month_mm);
    visit("wettest_month_mm", p.wettest_month_mm);
    visit("climate_zone", p.climate_zone);
    visit("water_level_m", p.water_level_m);
    visit("downstream", p.downstream);
    visit("discharge_m3s", p.discharge_m3s);
    visit("low_flow_m3s", p.low_flow_m3s);
    visit("high_flow_m3s", p.high_flow_m3s);
    visit("rock", p.rock);
    visit("rock_age_myr", p.rock_age_myr);
    visit("sediment_km", p.sediment_km);
    visit("setting", p.setting);
    visit("gorge_depth_m", p.gorge_depth_m);
    visit("gorge_side_km", p.gorge_side_km);
    visit("ice_age_ice_m", p.ice_age_ice_m);
    visit("still_low_m", p.still_low_m);
    visit("old_shore_m", p.old_shore_m);
    visit("trough_depth_m", p.trough_depth_m);
    visit("trough_bed_m", p.trough_bed_m);
    visit("trough_water_m", p.trough_water_m);
    visit("river_ends", p.river_ends);
    visit("river_meets_m", p.river_meets_m);
    visit("through_lake", p.through_lake);
    visit("side_ends", p.side_ends);
    visit("side_meets_m", p.side_meets_m);
    visit("drowned_to", p.drowned_to);
    visit("drowned_m3s", p.drowned_m3s);
    visit("crater_m", p.crater_m);
}

template <typename Layer, typename Visitor>
void for_each_deposit_column(Layer& d, Visitor&& visit) {
    visit("type", d.type);
    visit("cell", d.cell);
    visit("latitude_deg", d.latitude_deg);
    visit("longitude_deg", d.longitude_deg);
    visit("ore_tonnes", d.ore_tonnes);
    visit("grade", d.grade);
    visit("depth_m", d.depth_m);
}

// In three tables: one row for each delta, each cell of its land and each piece of a channel.
template <typename Layer, typename Visitor>
void for_each_delta_column(Layer& d, Visitor&& visit) {
    visit("cell", d.cell);
    visit("latitude_deg", d.latitude_deg);
    visit("longitude_deg", d.longitude_deg);
    visit("seaward_deg", d.seaward_deg);
    visit("water_level_m", d.water_level_m);
    visit("load_mt_a_year", d.load_mt_a_year);
    visit("waves_mt_a_year", d.waves_mt_a_year);
    visit("spacing_km", d.spacing_km);
    visit("left", d.left);
    visit("bottom", d.bottom);
    visit("wide", d.wide);
    visit("tall", d.tall);
    visit("first_ground", d.first_ground);
    visit("first_channel", d.first_channel);
}
template <typename Layer, typename Visitor>
void for_each_delta_ground_column(Layer& d, Visitor&& visit) {
    visit("height_m", d.height_m);
}
template <typename Layer, typename Visitor>
void for_each_delta_channel_column(Layer& d, Visitor&& visit) {
    visit("from_x_km", d.from_x_km);
    visit("from_y_km", d.from_y_km);
    visit("to_x_km", d.to_x_km);
    visit("to_y_km", d.to_y_km);
    visit("from_level_m", d.from_level_m);
    visit("to_level_m", d.to_level_m);
    visit("flow_m3s", d.flow_m3s);
}
template <typename Layer, typename Visitor>
void for_each_meander_column(Layer& m, Visitor&& visit) {
    visit("x", m.x);
    visit("y", m.y);
}
template <typename Layer, typename Visitor>
void for_each_oxbow_column(Layer& m, Visitor&& visit) {
    visit("oxbow", m.oxbow);
    visit("x", m.oxbow_x);
    visit("y", m.oxbow_y);
    visit("age", m.oxbow_age);
}

template <typename Layer, typename Visitor>
void for_each_crater_column(Layer& c, Visitor&& visit) {
    visit("cell", c.cell);
    visit("latitude_deg", c.latitude_deg);
    visit("longitude_deg", c.longitude_deg);
    visit("across_km", c.across_km);
    visit("depth_m", c.depth_m);
    visit("rim_m", c.rim_m);
    visit("left", c.left);
    visit("age_myr", c.age_myr);
    visit("impactor_m", c.impactor_m);
    visit("iron", c.iron);
    visit("mud_m", c.mud_m);
    visit("water_m", c.water_m);
}

template <typename T>
const char* type_name() {
    if constexpr (std::is_same_v<T, uint8_t>)
        return "u8";
    else if constexpr (std::is_same_v<T, uint16_t>)
        return "u16";
    else if constexpr (std::is_same_v<T, int16_t>)
        return "i16";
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
            {"largest_river_m3s", s.largest_river_m3s},
            {"inland_drainage_fraction", s.inland_drainage_fraction}};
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
    hash.add(deposit_types_to_csv(atlas.deposit_types));
    const auto add = [&](const char* name, const auto& column) {
        using T = typename std::decay_t<decltype(column)>::value_type;
        hash.add(name);
        hash.add(type_name<T>());
        hash.add(column.data(), column.size() * sizeof(T));
    };
    for_each_column(atlas.physical, add);
    for_each_deposit_column(atlas.deposits, add);
    for_each_delta_column(atlas.deltas, add);
    for_each_delta_ground_column(atlas.deltas, add);
    for_each_delta_channel_column(atlas.deltas, add);
    for_each_meander_column(atlas.meanders, add);
    for_each_oxbow_column(atlas.meanders, add);
    for_each_crater_column(atlas.craters, add);
    return hash.value();
}

void save_atlas(const WorldAtlas& atlas, const std::string& directory) {
    const fs::path root(directory);
    std::error_code error;
    fs::create_directories(root / "physical", error);
    for (const char* folder :
         {"deposits", "deltas", "delta_ground", "delta_channels", "meanders", "oxbows", "craters"})
        if (!error)
            fs::create_directories(root / folder, error);
    if (error)
        throw WorldGenError("cannot create " + root.string() + ": " + error.message());

    json layers;
    const auto save = [&](const char* folder) {
        layers[folder] = json::array();
        return [&, folder](const char* name, const auto& column) {
            using T = typename std::decay_t<decltype(column)>::value_type;
            const std::string file = std::string(folder) + "/" + name + ".bin";
            write_file(root / file, column.data(), column.size() * sizeof(T));
            layers[folder].push_back({{"name", name}, {"type", type_name<T>()}, {"file", file}});
        };
    };
    for_each_column(atlas.physical, save("physical"));
    for_each_deposit_column(atlas.deposits, save("deposits"));
    for_each_delta_column(atlas.deltas, save("deltas"));
    for_each_delta_ground_column(atlas.deltas, save("delta_ground"));
    for_each_delta_channel_column(atlas.deltas, save("delta_channels"));
    for_each_meander_column(atlas.meanders, save("meanders"));
    for_each_oxbow_column(atlas.meanders, save("oxbows"));
    for_each_crater_column(atlas.craters, save("craters"));
    const std::string types = deposit_types_to_csv(atlas.deposit_types);
    write_file(root / "deposit_types.csv", types.data(), types.size());
    const std::string plates = plates_json(atlas).dump(2) + "\n";
    write_file(root / "plates.json", plates.data(), plates.size());

    // The manifest goes last: an interrupted save has none and will not load.
    json zones = json::array();
    for (std::size_t z = 0; z < kClimateZones; ++z)
        zones.push_back(climate_zone_name(static_cast<ClimateZone>(z)));
    const json manifest = {
        {"schema_version", atlas.schema_version},
        {"content_hash", hex(content_hash(atlas))},
        {"cell_count", atlas.cell_count()},
        {"deposit_count", atlas.deposits.size()},
        {"delta_count", atlas.deltas.size()},
        {"delta_ground_count", atlas.deltas.height_m.size()},
        {"delta_channel_count", atlas.deltas.flow_m3s.size()},
        {"meander_count", atlas.meanders.x.size()},
        {"oxbow_count", atlas.meanders.oxbow.size()},
        {"crater_count", atlas.craters.size()},
        {"byte_order", "little"},
        {"spec", json::parse(spec_to_json(atlas.spec))},
        {"summary", summary_json(atlas.summary)},
        {"layers", layers},
        {"codes",
         {{"crust", {"oceanic", "continental"}},
          {"surface", {"ocean", "land", "basin"}},
          {"rock", rock_names()},
          {"climate_zone", zones},
          {"setting_bits", setting_names()},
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
        s.at("inland_drainage_fraction").get_to(atlas.summary.inland_drainage_fraction);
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
        const auto load = [&](const char* folder, std::size_t count) {
            return [&root, folder, count](const char* name, auto& column) {
                using T = typename std::decay_t<decltype(column)>::value_type;
                const fs::path file = root / folder / (std::string(name) + ".bin");
                const std::string bytes = read_file(file);
                if (bytes.size() / sizeof(T) != count || bytes.size() % sizeof(T) != 0)
                    throw WorldGenError(file.string() + " has the wrong size");
                column.resize(count);
                if (count > 0)
                    std::memcpy(column.data(), bytes.data(), bytes.size());
            };
        };
        for_each_column(atlas.physical, load("physical", cells));
        for_each_deposit_column(atlas.deposits,
                                load("deposits", manifest.at("deposit_count").get<std::size_t>()));
        const auto count = [&](const char* name) { return manifest.at(name).get<std::size_t>(); };
        DeltaLayer& d = atlas.deltas;
        for_each_delta_column(d, load("deltas", count("delta_count")));
        for_each_delta_ground_column(d, load("delta_ground", count("delta_ground_count")));
        for_each_delta_channel_column(d, load("delta_channels", count("delta_channel_count")));
        for_each_meander_column(atlas.meanders, load("meanders", count("meander_count")));
        for_each_oxbow_column(atlas.meanders, load("oxbows", count("oxbow_count")));
        for_each_crater_column(atlas.craters, load("craters", count("crater_count")));
        for (const uint32_t c : atlas.craters.cell)
            if (c >= cells)
                throw WorldGenError("a crater in " + root.string() + " has no such cell");
        for (std::size_t i = 0; i < d.size(); ++i) {
            const auto room = static_cast<std::size_t>(std::max<int>(0, d.wide[i])) *
                              static_cast<std::size_t>(std::max<int>(0, d.tall[i]));
            const bool last = i + 1 == d.size();
            if (d.cell[i] >= cells ||
                (last ? d.height_m.size() : d.first_ground[i + 1]) != d.first_ground[i] + room ||
                (last ? d.flow_m3s.size() : d.first_channel[i + 1]) < d.first_channel[i])
                throw WorldGenError("a delta in " + root.string() + " has no such cell or land");
        }
        atlas.deposit_types = deposit_types_from_csv(read_file(root / "deposit_types.csv"));
        for (std::size_t i = 0; i < atlas.deposits.size(); ++i) {
            if (atlas.deposits.type[i] >= atlas.deposit_types.size() ||
                atlas.deposits.cell[i] >= cells)
                throw WorldGenError("a deposit in " + root.string() + " has no such type or cell");
        }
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

void export_deposits_csv(const WorldAtlas& atlas, const std::string& file) {
    std::ofstream out(file, std::ios::trunc);
    out << "type,commodity,latitude_deg,longitude_deg,ore_tonnes,grade,depth_m,cell\n";
    const DepositLayer& d = atlas.deposits;
    for (std::size_t i = 0; i < d.size(); ++i) {
        const DepositType& type = atlas.deposit_types[d.type[i]];
        out << type.key << ',' << type.commodity << ',' << std::setprecision(9) << d.latitude_deg[i]
            << ',' << d.longitude_deg[i] << ',' << std::setprecision(6) << d.ore_tonnes[i] << ','
            << d.grade[i] << ',' << d.depth_m[i] << ',' << hex(atlas.physical.cell[d.cell[i]])
            << '\n';
    }
    out.close();
    if (!out)
        throw WorldGenError("cannot write " + file);
}

}  // namespace worldgen
