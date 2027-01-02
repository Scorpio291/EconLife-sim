#include "worldgen/export.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

#include "png.h"
#include "share_out.h"
#include "vec3.h"
#include "worldgen/map_image.h"

namespace worldgen {

namespace {

constexpr std::array<const char*, kGroundTypes> kTypeNames = {
    "bed", "sand", "dry_grass", "grass", "tundra", "forest", "rock", "snow"};
constexpr uint32_t kLargest = 8129;  // the largest that Unreal's guide recommends
constexpr uint32_t kStrip = 32;      // rows that one thread makes at a time
constexpr double kSteps = 65535.0;

// What the files hold, in rows from the north.
struct Samples {
    Samples(uint32_t w, uint32_t h)
        : width(w),
          height(h),
          ground_m(std::size_t{w} * h),
          surface_m(ground_m.size()),
          water(ground_m.size()),
          rgb(ground_m.size() * 3),
          shares(ground_m.size()) {}
    uint32_t width, height;
    std::vector<float> ground_m, surface_m;  // of the land or the bed, and of what lies open
    std::vector<uint8_t> water, rgb;
    std::vector<std::array<uint8_t, kGroundTypes>> shares;  // together 255
};

// Rounds so that the sum stays 255: each type gets the step between two rounded sums.
std::array<uint8_t, kGroundTypes> in_bytes(const GroundShares& shares) {
    double all = 0.0;
    for (const float s : shares)
        all += static_cast<double>(s);
    std::array<uint8_t, kGroundTypes> out{};
    double sum = 0.0;
    int before = 0;
    for (std::size_t t = 0; t < kGroundTypes; ++t) {
        sum += static_cast<double>(shares[t]);
        const int now = static_cast<int>(std::lround(255.0 * sum / all));
        out[t] = static_cast<uint8_t>(now - before);
        before = now;
    }
    return out;
}

void keep(Samples& to, uint32_t top, const MapImage& image, const GroundSamples& samples) {
    const std::size_t from = std::size_t{top} * to.width;
    std::copy(image.rgb.begin(), image.rgb.end(),
              to.rgb.begin() + static_cast<std::ptrdiff_t>(from * 3));
    for (std::size_t k = 0; k < samples.points.size(); ++k) {
        const GroundPoint& g = samples.points[k];
        const bool wet = g.water != Water::none;
        to.ground_m[from + k] = static_cast<float>(g.elevation_m);
        to.surface_m[from + k] =
            static_cast<float>(wet ? std::max(g.water_level_m, g.elevation_m) : g.elevation_m);
        to.water[from + k] = wet ? 255 : 0;
        to.shares[from + k] = in_bytes(samples.shares[k]);
    }
}

// How heights are written: 0 is the lowest and 65535 the highest.
struct Scale {
    double lowest_m = 0.0, highest_m = 0.0;
    double step() const { return (highest_m - lowest_m) / kSteps; }
};

Scale scale_of(const Samples& s) {
    const double low = static_cast<double>(*std::min_element(s.ground_m.begin(), s.ground_m.end()));
    const double high =
        static_cast<double>(*std::max_element(s.surface_m.begin(), s.surface_m.end()));
    // Whole metres are easier to type, and a flat sea still needs some height.
    return {std::floor(low), std::max(std::ceil(high), std::floor(low) + 1.0)};
}

std::vector<uint8_t> in_steps(const std::vector<float>& heights, const Scale& scale,
                              bool high_byte_first) {
    std::vector<uint8_t> out;
    out.reserve(heights.size() * 2);
    for (const float h : heights) {
        const auto v = static_cast<uint32_t>(
            std::lround((static_cast<double>(h) - scale.lowest_m) / scale.step()));
        const auto high = static_cast<uint8_t>(v >> 8), low = static_cast<uint8_t>(v & 0xFFu);
        out.push_back(high_byte_first ? high : low);
        out.push_back(high_byte_first ? low : high);
    }
    return out;
}

std::string fixed(int digits, double value) {
    std::array<char, 64> out{};
    std::snprintf(out.data(), out.size(), "%.*f", digits, value);
    return out.data();
}
std::string shortest(int digits, double value) {
    std::array<char, 64> out{};
    std::snprintf(out.data(), out.size(), "%.*g", digits, value);
    return out.data();
}

struct Spot {
    bool inside = false;
    double x = 0.0, y = 0.0;  // in points from the north-western one
};

std::vector<uint8_t> bytes_of(const std::string& s) {
    return {s.begin(), s.end()};
}

// Ends at the edge of the land: deposits elsewhere are left out.
template <typename Where>
std::string deposit_list(const WorldAtlas& atlas, const Samples& s, const Where& where) {
    const DepositLayer& d = atlas.deposits;
    std::string out = "x,y,latitude_deg,longitude_deg,name,commodity,ore_tonnes,grade,depth_m\n";
    for (std::size_t i = 0; i < d.size(); ++i) {
        const Spot at = where(d.latitude_deg[i], d.longitude_deg[i]);
        if (!at.inside || at.x < 0.0 || at.y < 0.0 || at.x > s.width - 1.0 || at.y > s.height - 1.0)
            continue;
        const DepositType& type = atlas.deposit_types[d.type[i]];
        out += fixed(2, at.x) + "," + fixed(2, at.y) + "," + fixed(6, d.latitude_deg[i]) + "," +
               fixed(6, d.longitude_deg[i]) + "," + type.name + "," + type.commodity + "," +
               shortest(6, d.ore_tonnes[i]) + "," + shortest(6, static_cast<double>(d.grade[i])) +
               "," + fixed(1, static_cast<double>(d.depth_m[i])) + "\n";
    }
    return out;
}

// The pictures. Returns the ground types that occur.
std::vector<std::string> pictures(const Samples& s, const Scale& scale, const TakeFile& take) {
    const auto grey = [&](uint32_t bits, const std::vector<uint8_t>& pixels) {
        return png_file(s.width, s.height, 1, bits, pixels);
    };
    take("height.r16", in_steps(s.ground_m, scale, false));
    take("height.png", grey(16, in_steps(s.ground_m, scale, true)));
    take("surface.r16", in_steps(s.surface_m, scale, false));
    take("surface.png", grey(16, in_steps(s.surface_m, scale, true)));
    take("water.png", grey(8, s.water));
    take("color.png", png_file(s.width, s.height, 3, 8, s.rgb));
    std::vector<std::string> found;
    std::vector<uint8_t> one(s.shares.size());
    for (std::size_t t = 0; t < kGroundTypes; ++t) {
        bool any = false;
        for (std::size_t k = 0; k < one.size(); ++k) {
            one[k] = s.shares[k][t];
            any = any || one[k] != 0;
        }
        if (!any)
            continue;
        found.emplace_back(kTypeNames[t]);
        take("ground_" + found.back() + ".png", grey(8, one));
    }
    return found;
}

nlohmann::ordered_json described(const WorldAtlas& atlas, const Samples& s, const Scale& scale,
                                 const std::vector<std::string>& types) {
    nlohmann::ordered_json j;
    j["format"] = "worldgen-export";
    j["version"] = 1;
    j["seed"] = atlas.spec.seed;
    j["planet_radius_km"] = atlas.spec.planet.radius_km;
    j["width"] = s.width;
    j["height"] = s.height;
    j["first_row"] = "north";
    j["first_column"] = "west";
    // height_m = lowest_m + value * meters_per_step, in the height and surface files
    j["lowest_m"] = scale.lowest_m;
    j["highest_m"] = scale.highest_m;
    j["meters_per_step"] = scale.step();
    j["sea_level_m"] = 0.0;
    j["r16_byte_order"] = "little_endian";
    j["ground_types"] = types;
    return j;
}

std::string guide(Engine engine, const Samples& s, const Scale& scale, double spacing_m) {
    const double across = spacing_m * (s.width - 1.0);
    const std::string points = std::to_string(s.width);
    std::string out =
        "height     the ground, and the bed under water\n"
        "surface    the same with the water on top; differs from height where there is water\n"
        "water      white where there is water\n"
        "color      the land from above, without light and shade\n"
        "ground_*   how much of each place is of that type; all of them together are white\n"
        "deposits   ore, fuel and salt, by place in the pictures\n"
        "export     the numbers of this file, for programs\n\n"
        "The first row is the north edge, the first column the west edge.\n"
        "Heights run from " +
        fixed(0, scale.lowest_m) + " m (black) to " + fixed(0, scale.highest_m) +
        " m (white). The sea stands at 0 m.\n" + points + " x " + std::to_string(s.height) +
        " points";
    if (spacing_m > 0.0)
        out += ", " + shortest(6, spacing_m) + " m apart, " + shortest(6, across) + " m across";
    out += ".\n";
    switch (engine) {
        case Engine::any:
            break;
        case Engine::unity:
            out +=
                "\nUnity: choose the terrain, Terrain Settings, Import Raw, height.r16\n"
                "  Depth            Bit 16\n"
                "  Resolution       " +
                points +
                "\n"
                "  Byte Order       Windows\n"
                "  Flip Vertically  on\n"
                "  Terrain Size     X " +
                shortest(6, across) + ", Y " + shortest(6, 65536.0 * scale.step()) + ", Z " +
                shortest(6, across) +
                "\n"
                "Put the terrain at Y " +
                shortest(6, scale.lowest_m) + ". The sea is then at Y 0.\n";
            break;
        case Engine::unreal: {
            // Unreal reads 32768 as 0 and 128 steps as a unit, which is a centimetre at scale 1.
            const double z = scale.step() * 100.0 * 128.0;
            const double middle = 100.0 * (scale.lowest_m + 32768.0 * scale.step());
            const std::string xy = shortest(8, spacing_m * 100.0);
            out +=
                "\nUnreal Engine: Landscape Mode, Import from File, height.png\n"
                "  Location  Z " +
                shortest(8, middle) +
                "\n"
                "  Scale     X " +
                xy + ", Y " + xy + ", Z " + shortest(8, z) +
                "\n"
                "The sea is then at Z 0. Each layer of the landscape's material takes one\n"
                "ground_ file.\n";
            break;
        }
        case Engine::godot:
            out +=
                "\nGodot, with the Terrain3D add-on: addons/terrain_3d/tools/importer.tscn\n"
                "  Height File Name   height.r16\n"
                "  Color File Name    color.png\n"
                "  R16 Range          " +
                shortest(6, scale.lowest_m) + ", " + shortest(6, scale.highest_m) +
                "\n"
                "  R16 Size           " +
                points + ", " + points +
                "\n"
                "  Vertex Spacing     " +
                shortest(6, spacing_m) +
                "\n"
                "The sea is then at Y 0. Terrain3D cannot read the ground_ files.\n";
            break;
        case Engine::blender:
            out +=
                "\nBlender: open blender_import.py in the Text Editor and press Run Script.\n"
                "It makes the land and the water in true size, 1 unit to a kilometre.\n";
            break;
    }
    return out;
}

constexpr const char* kBlenderScript =
    R"py(# Makes the land and its water from the files beside this script. Run it in Blender.
import json
import os

import bpy
import numpy

here = os.path.dirname(os.path.abspath(bpy.context.space_data.text.filepath
                                       if getattr(bpy.context, "space_data", None)
                                       and getattr(bpy.context.space_data, "text", None)
                                       else __file__))
MOST = 1025  # points along a side; more make Blender slow

with open(os.path.join(here, "export.json"), encoding="utf-8") as file:
    about = json.load(file)
n = about["width"]
every = max(1, -(-(n - 1) // (MOST - 1)))
rows = numpy.arange(0, n, every)
if rows[-1] != n - 1:
    rows = numpy.append(rows, n - 1)
m = len(rows)
half = (n - 1) / 2
km = about["spacing_m"] / 1000


def heights(name):
    steps = numpy.fromfile(os.path.join(here, name), dtype="<u2").reshape(n, n)
    return (about["lowest_m"] + steps[numpy.ix_(rows, rows)] * about["meters_per_step"]) / 1000


def sheet(name, z, wanted):
    x, y = numpy.meshgrid((rows - half) * km, (half - rows) * km)
    points = numpy.stack([x, y, z], axis=-1).reshape(-1, 3)
    at = numpy.arange(m * m).reshape(m, m)
    faces = numpy.stack([at[1:, :-1], at[1:, 1:], at[:-1, 1:], at[:-1, :-1]], axis=-1)
    faces = faces.reshape(-1, 4)
    faces = faces[wanted.reshape(-1)[faces].any(axis=1)]
    if len(faces) == 0:
        return None
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(points, [], faces)
    across = numpy.stack(numpy.meshgrid((rows + 0.5) / n, 1 - (rows + 0.5) / n), axis=-1)
    uv = mesh.uv_layers.new(name="UVMap")
    uv.data.foreach_set("uv", across.reshape(-1, 2)[faces.reshape(-1)].astype("f4").reshape(-1))
    thing = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(thing)
    return thing


def material(name):
    made = bpy.data.materials.new(name)
    made.use_nodes = True
    return made, made.node_tree.nodes.get("Principled BSDF")


ground, surface = heights("height.r16"), heights("surface.r16")
land = sheet("Land", ground, numpy.ones_like(ground, dtype=bool))
earth, shader = material("Land")
picture = earth.node_tree.nodes.new("ShaderNodeTexImage")
picture.image = bpy.data.images.load(os.path.join(here, "color.png"))
earth.node_tree.links.new(picture.outputs["Color"], shader.inputs["Base Color"])
shader.inputs["Roughness"].default_value = 0.9
land.data.materials.append(earth)
# Water lies a little below dry land, so that only real water shows.
wet = surface > ground
water = sheet("Water", numpy.where(wet, surface, ground - 0.002), wet)
if water is not None:
    sea, shader = material("Water")
    shader.inputs["Base Color"].default_value = (0.02, 0.08, 0.14, 1)
    shader.inputs["Roughness"].default_value = 0.1
    water.data.materials.append(sea)
)py";

void check_size(Engine engine, uint32_t points) {
    const std::string got = ", not " + std::to_string(points);
    if (engine == Engine::unity) {
        if (points < 33 || points > 4097 || ((points - 1) & (points - 2)) != 0)
            throw WorldGenError("Unity takes 33, 65, 129, 257, 513, 1025, 2049 or 4097 points" +
                                got);
    } else if (engine == Engine::unreal) {
        static constexpr std::array<uint32_t, 7> kSizes = {127, 253, 505, 1009, 2017, 4033, 8129};
        if (std::find(kSizes.begin(), kSizes.end(), points) == kSizes.end())
            throw WorldGenError("Unreal takes 127, 253, 505, 1009, 2017, 4033 or 8129 points" +
                                got);
    } else if (points < 33 || points > kLargest) {
        throw WorldGenError("an export has 33 to " + std::to_string(kLargest) + " points a side" +
                            got);
    }
}

}  // namespace

Engine engine_from_name(const std::string& name) {
    static constexpr std::array<const char*, 5> kNames = {"any", "unity", "unreal", "godot",
                                                          "blender"};
    for (std::size_t k = 0; k < kNames.size(); ++k) {
        if (name == kNames[k])
            return static_cast<Engine>(k);
    }
    throw WorldGenError("unknown engine '" + name + "'; use unity, unreal, godot, blender or any");
}

void export_area(const Terrain& terrain, const ExportArea& area, const ExportOptions& options,
                 const TakeFile& take) {
    const WorldAtlas& atlas = terrain.atlas();
    const double radius_km = atlas.spec.planet.radius_km;
    uint32_t points = options.points;
    if (points == 0)
        points = options.engine == Engine::unreal  ? 1009
                 : options.engine == Engine::godot ? 1024
                                                   : 1025;
    check_size(options.engine, points);
    // Further out, land laid flat would be stretched by more than some 7%.
    if (!(area.across_km > 0.0 && area.across_km <= 0.5 * radius_km))
        throw WorldGenError("an export must be more than 0 and at most " +
                            fixed(0, 0.5 * radius_km) + " km across");
    if (!(std::abs(area.latitude_deg) <= 90.0) || !(std::abs(area.longitude_deg) <= 360.0))
        throw WorldGenError("an export needs a real place");

    const double spacing_km = area.across_km / (points - 1);
    // Terrain3D sets its points 0.25 to 100 m apart, and quietly moves what lies outside that.
    if (options.engine == Engine::godot && (spacing_km > 0.1 || spacing_km < 0.00025))
        throw WorldGenError("for Godot, " + std::to_string(points) + " points reach " +
                            shortest(4, 0.00025 * (points - 1)) + " to " +
                            shortest(4, 0.1 * (points - 1)) + " km across");
    View view;
    view.latitude_deg = area.latitude_deg;
    view.longitude_deg = area.longitude_deg;
    view.width = view.height = points;
    view.half_width = 0.5 * points * spacing_km / radius_km;

    Samples s(points, points);
    share_out((points + kStrip - 1) / kStrip, options.threads, [&](uint32_t strip) {
        View part = view;
        part.top = strip * kStrip;
        part.rows = std::min(kStrip, points - part.top);
        GroundSamples samples;
        const MapImage image = render_view(terrain, MapLayer::ground, part, {}, &samples);
        keep(s, part.top, image, samples);
    });

    const Scale scale = scale_of(s);
    const std::vector<std::string> types = pictures(s, scale, take);
    const double lat = area.latitude_deg * kPi / 180.0, lng = area.longitude_deg * kPi / 180.0;
    const Vec3 up{std::cos(lat) * std::cos(lng), std::cos(lat) * std::sin(lng), std::sin(lat)};
    const Vec3 east{-std::sin(lng), std::cos(lng), 0.0}, north = cross(up, east);
    take("deposits.csv", bytes_of(deposit_list(atlas, s, [&](double lat_deg, double lng_deg) {
             const double a = lat_deg * kPi / 180.0, b = lng_deg * kPi / 180.0;
             const Vec3 at{std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)};
             const double half = 0.5 * (points - 1);
             return Spot{dot(at, up) > 0.0, half + dot(at, east) * radius_km / spacing_km,
                         half - dot(at, north) * radius_km / spacing_km};
         })));
    nlohmann::ordered_json j = described(atlas, s, scale, types);
    j["kind"] = "area";
    j["latitude_deg"] = area.latitude_deg;
    j["longitude_deg"] = area.longitude_deg;
    j["across_km"] = area.across_km;
    j["spacing_m"] = spacing_km * 1000.0;
    take("export.json", bytes_of(j.dump(2) + "\n"));
    take("README.txt", bytes_of(guide(options.engine, s, scale, spacing_km * 1000.0)));
    if (options.engine == Engine::blender)
        take("blender_import.py", bytes_of(kBlenderScript));
}

void export_planet(const Terrain& terrain, uint32_t width, const TakeFile& take) {
    if (width < 64 || width > 8192 || width % 2 != 0)
        throw WorldGenError("a whole planet is an even 64 to 8192 points wide");
    Samples s(width, width / 2);
    {
        GroundSamples samples;
        const MapImage image = render_map(terrain, MapLayer::ground, width, {}, &samples);
        keep(s, 0, image, samples);
    }
    const Scale scale = scale_of(s);
    const std::vector<std::string> types = pictures(s, scale, take);
    take("deposits.csv",
         bytes_of(deposit_list(terrain.atlas(), s, [&](double lat_deg, double lng_deg) {
             const double x = (lng_deg + 180.0) / 360.0 * s.width - 0.5;
             const double y = (90.0 - lat_deg) / 180.0 * s.height - 0.5;
             // The outermost half points reach across the edge of the map.
             return Spot{true, std::clamp(x, 0.0, s.width - 1.0),
                         std::clamp(y, 0.0, s.height - 1.0)};
         })));
    nlohmann::ordered_json j = described(terrain.atlas(), s, scale, types);
    j["kind"] = "planet";
    j["projection"] = "equirectangular";
    take("export.json", bytes_of(j.dump(2) + "\n"));
    take("README.txt", bytes_of(guide(Engine::any, s, scale, 0.0)));
}

}  // namespace worldgen
