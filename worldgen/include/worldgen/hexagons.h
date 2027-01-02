#pragma once

// A planet in hexagons, for games that are played on them: H3 cells of any size, from some
// 1,300 km down to less than a metre a side on a planet like Earth. Each splits into seven.
// Twelve of every size are pentagons, and split into six.

#include <cstdint>
#include <string>
#include <vector>

#include "worldgen/geology.h"
#include "worldgen/terrain.h"

namespace worldgen {

inline constexpr int kFinestHexagons = 15;  // H3 resolutions run from 0 to this

// A hexagon is the ground of the seven that it splits into, and of all those that they split
// into. Seven small ones don't make a straight-sided hexagon, so the finer one looks, the more
// its sides are crinkled, while its corners stay where they are. Drawn with straight sides, the
// lines of each size would cross those of the next; drawn `finer` splits down, a side of a
// large hexagon lies exactly on sides of small ones, and stays there however near the view comes.

// Sides of hexagons, each given once: as unit vectors, x to 0 N 0 E and z to the north pole,
// from one end to the other. Long ones come in pieces, so that they follow the ground.
struct HexagonLines {
    std::vector<double> ends;    // x, y and z of both ends of each piece
    std::vector<uint8_t> sizes;  // the resolution of the largest hexagons that the piece parts
};
// Of all hexagons within `reach_deg` of a place, and some beyond.
HexagonLines hexagon_lines(double latitude_deg, double longitude_deg, double reach_deg,
                           int resolution, int finer = 0);

// The outline of one, as pieces that follow each other.
std::vector<double> hexagon_outline(uint64_t cell, int finer = 0);

// The one whose ground a place is on: the same as for the finest, so a place is never in a
// small hexagon and outside the one that this was split from.
uint64_t hexagon_at(double latitude_deg, double longitude_deg, int resolution);
std::string hexagon_name(uint64_t cell);  // H3's own, by which other programs know it
uint64_t hexagon_from_name(const std::string& name);

// What is in one, read from the ground at some 340 places all over it.
struct Hexagon {
    uint64_t cell = 0;
    uint64_t parent = 0;  // the one that it was split from, or 0
    int resolution = 0;
    bool pentagon = false;
    double latitude_deg = 0.0, longitude_deg = 0.0;  // of its middle
    double area_km2 = 0.0;
    double land = 0.0;  // share of it that is neither sea nor lake
    // Of the land, or where there is none, of the bottom.
    double lowest_m = 0.0, mean_m = 0.0, highest_m = 0.0;
    double temperature_c = 0.0;  // yearly means
    double precipitation_mm = 0.0;
    ClimateZone climate = ClimateZone::sea;  // the most common on land
    Rock rock = Rock::sea_floor;             // the most common
    double river_m3s = 0.0;                  // flow of the largest river or stream in it
    std::vector<uint32_t> deposits;          // positions in the deposit columns
};
Hexagon look_at_hexagon(const Terrain& terrain, uint64_t cell);

}  // namespace worldgen
