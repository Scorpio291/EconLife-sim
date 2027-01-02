#pragma once

// What the length of the day and the thickness of the air do to wind and warmth. Everything
// is 1, or Earth's own number, on a planet like Earth.

#include <vector>

#include "worldgen/world_spec.h"

namespace worldgen {

// How fast the planet turns against the stars, next to Earth.
double spin_of(const PlanetSpec& planet);

// It gets this much colder with each km of height. Rising air cools by gravity, less the heat
// that its vapour gives up; thick air holds less vapour for its weight, so it cools faster.
double lapse_k_per_km(const PlanetSpec& planet);

// Warmth that the thickness of the air adds to Earth's greenhouse, when the planet would be
// this warm without air. More nitrogen, the same carbon dioxide.
double thick_air_warms_k(const PlanetSpec& planet, double bare_k);

// How well storms carry warmth from sunny to dark latitudes before it is lost to space, next
// to Earth.
double carries_warmth(const PlanetSpec& planet);
// How fast they mix the air itself, next to Earth.
double storms_mix(const PlanetSpec& planet);

// The latitude to which air that rose at the equator travels before it sinks, if it is
// `earth_deg` on Earth. Never more than 90.
double sinks_at(const PlanetSpec& planet, double earth_deg);

// The latitude at which air rises in summer, if the warmth of the ground asks for this one.
double rises_at(const PlanetSpec& planet, double warmest_deg);

// Pressure at sea level over an even planet, in hPa, at latitudes counted from the rising air:
// low there, high where it sinks, and low and high by turns from there to the pole. Between
// the corners it follows half a cosine.
struct Belts {
    std::vector<double> at_deg, hpa;
    double operator()(double degrees) const;
};
Belts belts_of(const PlanetSpec& planet);

}  // namespace worldgen
