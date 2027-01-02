#pragma once

// The stages of the physical layer, in the order generator.cpp runs them.

#include <array>
#include <cstdint>
#include <vector>

#include "climate.h"
#include "grid.h"
#include "worldgen/geology.h"
#include "worldgen/world_atlas.h"
#include "worldgen/world_spec.h"

namespace worldgen {

// An enclosed area smaller than this share of the planet is a basin, not an
// ocean. On Earth it is about 1 million km2: more than the Caspian Sea, less
// than the Mediterranean.
inline constexpr double kSmallestOceanShare = 0.002;

// The time over which gorges are followed. Walls wear back by some tenths of a
// millimetre to a millimetre a year, so an older cut is many kilometres wide: a broad
// valley, which cut_valleys has made.
inline constexpr std::size_t kGorgeSteps = 10;
inline constexpr double kGorgeStepMyr = 1.0;

// Rivers cut in proportion to slope and to the square root of their flow (the
// stream-power law). With a flow of 1 m a year from the area above, a common
// rate for hard rock is 2e-6 of slope times the root of that area, a year.
inline constexpr double kCutPerYear = 2.0e-6;

// Rivers too small to follow from cell to cell are left to the small valleys.
inline constexpr double kSmallestRiverM3s = 2.0;
// Real winds vary about the mean of a month by so much, in m/s.
inline constexpr double kGustMs = 7.0;

struct RockStrength {
    double cut;             // how fast a river cuts it, against hard rock
    double back_mm_a_year;  // how fast its walls wear back
};
RockStrength strength_of(Rock rock);

// How strongly each process has worked on a cell, 0 to about 1. Relief knows this
// while it raises the land; geology reads it afterwards. Not part of the atlas.
struct Traces {
    std::vector<double> arc;        // volcanoes above a diving plate
    std::vector<double> squeezed;   // height gained, as a share of the most that can stand
    std::vector<double> old_belt;   // thickening left from belts of long ago
    std::vector<double> stretched;  // share of the crust's thickness lost
    std::vector<double> foreland;   // bent down beside a belt
    std::vector<double> margin;     // thinned edge of a continent
    std::vector<double> plume_km;   // height built by mantle plumes
    // Metres that the ground rose in each of the last kGorgeSteps steps, the oldest first.
    std::array<std::vector<double>, kGorgeSteps> risen_m;
};

// A continent that is pulled apart thins in a band about so wide, and breaks when the crust in it
// is down to a quarter: sea floor grows between the halves from then on (McKenzie 1978 for the
// thinning; margins on Earth end at a third to a fifth).
inline constexpr double kRiftWidthKm = 260.0;
inline constexpr double kBreaksAt = 0.25;
// How far two plates have to move apart for that.
inline constexpr double kBreaksAfterKm = kRiftWidthKm * (1.0 - kBreaksAt);
// How long ago two plates began to move as they do now, in Myr.
double moving_myr(uint64_t seed, uint16_t plate, uint16_t other);

// Fills plates, plate, crust, boundary, closing_rate and ocean_crust_age.
void build_plates(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills crust_thickness, elevation (relative to sea level), surface and summary.
Traces build_relief(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills insolation and the solar constant.
void build_insolation(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);

// Fills the climate columns. Reads elevation and insolation.
Climate build_climate(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas,
                      double cooler_k = 0.0);

// Lowers elevation where rivers cut and fills hollows with what they carry.
void cut_valleys(const Grid& grid, const Climate& climate, WorldAtlas& atlas);

// Craters at least this many cells wide are part of the cells' own heights.
inline constexpr double kSteersRivers = 2.0;
// Lets comets and asteroids fall since the crust was made, and time wear down what they leave:
// fills craters and crater_m, and adds the latter to elevation. Takes the climate zones.
void strike(const WorldSpec& spec, const Grid& grid, WorldAtlas& atlas);
// Lets mud and water gather in them, once the rivers run.
void fill_craters(const Grid& grid, const Climate& climate, WorldAtlas& atlas);

// Lets rain run off through the year: fills water_level, downstream and the flow
// of rivers.
void build_rivers(const Grid& grid, const Climate& climate, WorldAtlas& atlas);

// Fills rock, rock_age, sediment and setting.
void build_geology(const WorldSpec& spec, const Grid& grid, const Traces& traces,
                   WorldAtlas& atlas);

// Cells, each after the one its water runs to.
std::vector<uint32_t> from_the_mouths_up(const PhysicalLayer& layer);

// Lets rivers cut down through land that has risen of late: fills the gorge columns.
void cut_gorges(const Grid& grid, const Traces& traces, WorldAtlas& atlas);

// Follows the ice ages. Takes the climate of today, rivers and rock.
struct IceAges;
IceAges follow_ice_ages(const WorldSpec& spec, const Grid& grid, const Climate& warm,
                        const WorldAtlas& atlas);
// Leaves the ground as low as it still is after the ice, and lets the sea in: changes elevation
// and surface and fills still_low and old_shore. Rivers run anew after that.
void let_rise(const Grid& grid, const IceAges& ages, WorldAtlas& atlas);
// What ice has carved along the rivers: fills the ice and trough columns.
void carve_ice(const Grid& grid, const IceAges& ages, WorldAtlas& atlas);

// Lets rivers build land where they reach the sea. Everything else about the ground has to
// be there already.
void build_deltas(const Climate& climate, WorldAtlas& atlas);

// Whether a type can form in a cell: the only rule for where deposits may lie.
bool can_form(const DepositType& type, const WorldSpec& spec, const PhysicalLayer& layer,
              std::size_t cell);

// Fills deposit_types and deposits. Reads the physical layer and changes nothing.
void build_deposits(const WorldSpec& spec, const Grid& grid, const std::vector<DepositType>& types,
                    WorldAtlas& atlas);

}  // namespace worldgen
