// Command-line front end, so a game in any language can use the generator.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>

#include "worldgen/generator.h"
#include "worldgen/habitation.h"
#include "worldgen/map_image.h"
#include "worldgen/network.h"

namespace {

constexpr const char* kUsage =
    "worldgen generate --out DIR [--spec FILE] [--seed N] [--resolution N]\n"
    "                  [--deposit-types FILE.csv]\n"
    "worldgen info DIR\n"
    "worldgen map DIR --out FILE.png [--layer NAME] [--width N]\n"
    "             [--period NAME]           with farmland, villages and towns\n"
    "worldgen view DIR --out FILE.png --at LAT,LNG --across KM [--layer NAME] [--width N]\n"
    "             [--period NAME]\n"
    "worldgen csv DIR --out FILE.csv\n"
    "worldgen deposits DIR --out FILE.csv\n"
    "worldgen people DIR --period NAME [--out CITIES.csv] [--periods FILE.csv]\n"
    "worldgen deposit-types            print the list of deposit types\n"
    "worldgen spec                     print the default settings\n"
    "\n"
    "layers: natural, elevation, temperature, precipitation, rocks, people, roads,\n"
    "        plates, boundaries, crust_age, insolation\n";

struct Arguments {
    std::string command;
    std::string directory;
    std::map<std::string, std::string> options;

    std::string need(const std::string& name) const {
        const auto it = options.find(name);
        if (it == options.end())
            throw worldgen::WorldGenError("missing --" + name);
        return it->second;
    }
};

uint64_t whole_number(const std::string& name, const std::string& text) {
    if (text.empty() || text.size() > 19 ||
        text.find_first_not_of("0123456789") != std::string::npos)
        throw worldgen::WorldGenError("--" + name + " must be a whole number, 0 or more");
    return std::stoull(text);
}

// Reads one number and moves past it.
double number(const std::string& name, const char*& at) {
    char* end = nullptr;
    const double value = std::strtod(at, &end);
    if (end == at || !std::isfinite(value))
        throw worldgen::WorldGenError("--" + name + " is not a number");
    at = end;
    return value;
}

Arguments parse(int argc, char** argv) {
    static const std::map<std::string, std::string> kAllowed = {
        {"generate", " out spec seed resolution deposit-types "},
        {"info", " "},
        {"map", " out layer width period periods "},
        {"view", " out at across layer width period periods "},
        {"csv", " out "},
        {"deposits", " out "},
        {"people", " period periods out "},
        {"deposit-types", " "},
        {"spec", " "},
    };
    Arguments a;
    a.command = argv[1];
    const auto allowed = kAllowed.find(a.command);
    if (allowed == kAllowed.end())
        throw worldgen::WorldGenError("unknown command '" + a.command + "'\n\n" + kUsage);
    const bool takes_directory =
        a.command != "generate" && a.command != "spec" && a.command != "deposit-types";
    for (int i = 2; i < argc; ++i) {
        const std::string word = argv[i];
        if (word.rfind("--", 0) != 0) {
            if (!takes_directory || !a.directory.empty())
                throw worldgen::WorldGenError("unexpected argument '" + word + "'");
            a.directory = word;
            continue;
        }
        const std::string name = word.substr(2);
        if (name.empty() || allowed->second.find(" " + name + " ") == std::string::npos)
            throw worldgen::WorldGenError("unknown option '" + word + "' for " + a.command);
        if (i + 1 >= argc)
            throw worldgen::WorldGenError(word + " needs a value");
        a.options[name] = argv[++i];
    }
    if (takes_directory && a.directory.empty())
        throw worldgen::WorldGenError(a.command + " needs the folder of a generated world");
    return a;
}

std::string contents(const std::string& file) {
    std::ifstream in(file);
    if (!in)
        throw worldgen::WorldGenError("cannot read " + file);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// What the planet holds of each commodity, by-products included.
void print_resources(const worldgen::WorldAtlas& atlas) {
    std::map<std::string, std::pair<std::size_t, double>> found;
    const worldgen::DepositLayer& d = atlas.deposits;
    for (std::size_t i = 0; i < d.size(); ++i) {
        const worldgen::DepositType& type = atlas.deposit_types[d.type[i]];
        std::pair<std::size_t, double>& main = found[type.commodity];
        ++main.first;
        main.second += d.ore_tonnes[i] * static_cast<double>(d.grade[i]);
        for (const worldgen::ByProduct& b : type.by_products)
            found[b.commodity].second += d.ore_tonnes[i] * b.grade;
    }
    std::printf("\n%-16s %9s %14s\n", "commodity", "deposits", "tonnes");
    for (const auto& [name, sum] : found)
        std::printf("%-16s %9zu %14.3g\n", name.c_str(), sum.first, sum.second);
}

const worldgen::Period& chosen_period(const Arguments& a) {
    static const std::vector<worldgen::Period> periods =
        a.options.count("periods") != 0 ? worldgen::periods_from_csv(contents(a.need("periods")))
                                        : worldgen::default_periods();
    return worldgen::period_named(periods, a.need("period"));
}

void print_people(const worldgen::WorldAtlas& atlas, const Arguments& a) {
    const worldgen::Terrain terrain(atlas);
    worldgen::Places places(terrain, worldgen::settle(atlas, chosen_period(a)));
    const worldgen::Habitation& h = places.habitation();
    double farmers = 0.0, cities = 0.0, large = 0.0, farmland = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < h.farmers.size(); ++i) {
        const auto city = static_cast<double>(h.city_people[i]);
        farmers += static_cast<double>(h.farmers[i]);
        farmland += static_cast<double>(h.farmland_share[i]) * atlas.physical.area_km2[i];
        cities += city;
        large += city >= 10000.0 ? city : 0.0;
        count += city >= 10000.0 ? 1 : 0;
    }
    std::printf("period           %s\n", h.period.name.c_str());
    std::printf("people           %.4g million\n", h.population / 1e6);
    std::printf("good land        %.4g million km2\n", h.good_land_km2 / 1e6);
    std::printf("farmland         %.4g million km2\n", farmland / 1e6);
    std::printf("farm families    %.1f %%\n", 100.0 * farmers / h.population);
    std::printf("lost in haulage  %.1f %%\n", 100.0 * (1.0 - h.population / h.fed));
    std::printf("in large towns   %.1f %%\n", 100.0 * cities / h.population);
    std::printf("over 10,000      %zu towns with %.1f %% of the people\n", count,
                100.0 * large / h.population);
    const worldgen::Network network = worldgen::connect(atlas, h);
    std::printf("main roads       %.4g thousand km\n", network.main_road_km / 1e3);
    std::printf("motorways        %.4g thousand km\n", network.motorway_km / 1e3);
    std::printf("railways         %.4g thousand km\n", network.railway_km / 1e3);
    std::printf("all links        %zu between cells\n\n", network.legs.size());
    for (const worldgen::Place& c : places.cities(12))
        std::printf("%-18s %11.0f  %7.2f %8.2f\n", c.name.c_str(), c.population, c.latitude_deg,
                    c.longitude_deg);
    if (a.options.count("out") == 0)
        return;
    std::ofstream out(a.need("out"), std::ios::trunc);
    out << "id,name,latitude_deg,longitude_deg,population\n";
    for (const worldgen::Place& c : places.cities(h.farmers.size()))
        out << c.id << ',' << c.name << ',' << c.latitude_deg << ',' << c.longitude_deg << ','
            << std::llround(c.population) << '\n';
    out.close();
    if (!out)
        throw worldgen::WorldGenError("cannot write " + a.need("out"));
}

void print_info(const worldgen::WorldAtlas& atlas) {
    const worldgen::PlanetSummary& s = atlas.summary;
    std::printf("seed             %llu\n", static_cast<unsigned long long>(atlas.spec.seed));
    std::printf("cells            %zu at resolution %d\n", atlas.cell_count(),
                atlas.spec.base_resolution);
    std::printf("surface          %.4g million km2\n", s.surface_area_km2 / 1e6);
    std::printf("land             %.1f %%\n", 100.0 * s.land_fraction);
    std::printf("plates           %zu\n", atlas.plates.size());
    std::printf("highest cell     %.0f m\n", s.max_elevation_m);
    std::printf("deepest cell     %.0f m\n", s.min_elevation_m);
    std::printf("mean land height %.0f m\n", s.mean_land_elevation_m);
    std::printf("ocean volume     %.4g million km3\n", s.ocean_volume_km3 / 1e6);
    std::printf("mean temperature %.1f C\n", s.mean_temperature_c);
    std::printf("rain on land     %.0f mm a year\n", s.mean_land_precipitation_mm);
    std::printf("lakes            %.4g million km2\n", s.lake_area_km2 / 1e6);
    std::printf("largest river    %.0f m3/s\n", s.largest_river_m3s);
    std::printf("content hash     %016llx\n",
                static_cast<unsigned long long>(worldgen::content_hash(atlas)));
    print_resources(atlas);
}

int run(int argc, char** argv) {
    const Arguments a = parse(argc, argv);
    if (a.command == "spec") {
        std::cout << worldgen::spec_to_json(worldgen::WorldSpec{});
        return 0;
    }
    if (a.command == "deposit-types") {
        std::cout << worldgen::deposit_types_to_csv(worldgen::default_deposit_types());
        return 0;
    }
    if (a.command == "generate") {
        const std::string out = a.need("out");
        worldgen::WorldSpec spec;
        if (a.options.count("spec") != 0) {
            spec = worldgen::spec_from_json(contents(a.need("spec")));
        }
        if (a.options.count("seed") != 0)
            spec.seed = whole_number("seed", a.need("seed"));
        if (a.options.count("resolution") != 0) {
            const uint64_t r = whole_number("resolution", a.need("resolution"));
            spec.base_resolution = r > 15 ? 16 : static_cast<int>(r);  // validate() refuses it
        }
        const worldgen::WorldAtlas atlas = worldgen::generate(
            spec, a.options.count("deposit-types") != 0
                      ? worldgen::deposit_types_from_csv(contents(a.need("deposit-types")))
                      : worldgen::default_deposit_types());
        worldgen::save_atlas(atlas, out);
        print_info(atlas);
        return 0;
    }
    const worldgen::WorldAtlas atlas = worldgen::load_atlas(a.directory);
    if (a.command == "info") {
        print_info(atlas);
    } else if (a.command == "people") {
        print_people(atlas, a);
    } else if (a.command == "deposits") {
        worldgen::export_deposits_csv(atlas, a.need("out"));
    } else if (a.command == "csv") {
        worldgen::export_csv(atlas, a.need("out"));
    } else {
        const std::string layer = a.options.count("layer") != 0 ? a.need("layer") : "natural";
        const uint64_t width =
            a.options.count("width") != 0 ? whole_number("width", a.need("width")) : 2048;
        const auto checked = static_cast<uint32_t>(width > 16384 ? 16385 : width);
        const worldgen::Terrain terrain(atlas);
        const worldgen::MapLayer drawn = worldgen::map_layer_from_name(layer);
        std::optional<worldgen::Places> people;
        if (a.options.count("period") != 0)
            people.emplace(terrain, worldgen::settle(atlas, chosen_period(a)));
        worldgen::Places* settled = people ? &*people : nullptr;
        std::optional<worldgen::Ways> ways;
        if (people)
            ways.emplace(*people, worldgen::connect(atlas, people->habitation()));
        worldgen::Ways* built = ways ? &*ways : nullptr;
        if (a.command == "map") {
            worldgen::write_png(worldgen::render_map(terrain, drawn, checked, settled, built),
                                a.need("out"));
            return 0;
        }
        worldgen::View view;
        const std::string place = a.need("at"), across = a.need("across");
        const char* text = place.c_str();
        view.latitude_deg = number("at", text);
        if (*text++ != ',')
            throw worldgen::WorldGenError("--at must be latitude,longitude");
        view.longitude_deg = number("at", text);
        text = across.c_str();
        view.half_width = 0.5 * number("across", text) / atlas.spec.planet.radius_km;
        view.width = view.height = checked;
        worldgen::write_png(worldgen::render_view(terrain, drawn, view, settled, built),
                            a.need("out"));
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || std::string(argv[1]) == "--help") {
        std::fputs(kUsage, argc < 2 ? stderr : stdout);
        return argc < 2 ? 2 : 0;
    }
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "worldgen: %s\n", e.what());
        return 1;
    }
}
