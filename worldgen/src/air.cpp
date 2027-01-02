#include "air.h"

#include <algorithm>
#include <cmath>

#include "growth.h"
#include "vec3.h"

namespace worldgen {

namespace {

constexpr double kEarthKm = 6371.0;
constexpr double kEarthDayH = 24.0;
constexpr double kYearH = 365.25 * 24.0;
constexpr double kEarthGravity = 9.81;

// Earth's belts of pressure, fitted to ERA5 with the rest of seasons.cpp.
constexpr double kCalmHpa = 1012.9;  // where air rises
constexpr double kCalmTo = 5.66;     // degrees from there; the rising air wanders by day
constexpr double kHighHpa = 1018.2, kHighAt = 36.8;
constexpr double kStormHpa = 996.6, kStormAt = 62.9;
constexpr double kPoleHpa = 1004.7;

// Earth's air keeps the ground 34.9 K warmer than the 254.6 K that sunlight alone gives. In
// grey air the ground's warmth to the 4th grows evenly with how opaque the air is. Twice the
// nitrogen adds 4.4 K (Goldblatt and others 2009), so that opaqueness grows with the 0.207th
// power of the pressure: each molecule of carbon dioxide and vapour catches a little more.
constexpr double kEarthBareK = 254.6, kEarthGreenhouseK = 34.9;
constexpr double kOpaquePower = 0.207;

// How well storms even out warmth between sunny and dark latitudes before it is lost to space
// (Komacek, Jansen, Wolf and Abbot 2019, with the eddies of Barry, Craig and Thuburn 2002).
// Their climate models agree broadly from half Earth's spin to 8 times, and from 0.25 to 1 bar.
constexpr double kSpinPower = -0.8, kAirPower = 0.4, kSizePower = -1.2;
// 0.2, less 1.2 because strong gravity makes the air lie lower.
constexpr double kGravityPower = -1.0;

constexpr double kDegree = kPi / 180.0;

// Cooling of rising wet air, K a metre, at 15 C.
double wet_lapse(double gravity, double bar) {
    constexpr double kWarmK = 288.15, kLatent = 2.466e6, kHeat = 1004.0;
    constexpr double kDryGas = 287.0, kVapourGas = 461.5, kVapourHpa = 17.04;
    const double mixed = 0.622 * kVapourHpa / (1013.25 * bar - kVapourHpa);
    return gravity * (1.0 + kLatent * mixed / (kDryGas * kWarmK)) /
           (kHeat + kLatent * kLatent * mixed / (kVapourGas * kWarmK * kWarmK));
}

// Speed of the ground at the equator, next to Earth.
double whirl(const PlanetSpec& planet) {
    return spin_of(planet) * planet.radius_km / kEarthKm;
}

}  // namespace

double spin_of(const PlanetSpec& planet) {
    return (1.0 / planet.day_hours + 1.0 / (24.0 * planet.year_days)) /
           (1.0 / kEarthDayH + 1.0 / kYearH);
}

double lapse_k_per_km(const PlanetSpec& planet) {
    return kLapseKPerKm * wet_lapse(planet.surface_gravity_ms2, planet.air_bar) /
           wet_lapse(kEarthGravity, 1.0);
}

double thick_air_warms_k(const PlanetSpec& planet, double bare_k) {
    const double earth = std::pow(1.0 + kEarthGreenhouseK / kEarthBareK, 4.0) - 1.0;
    const double here = earth * std::pow(planet.air_bar, kOpaquePower);
    return bare_k * (std::pow(1.0 + here, 0.25) - std::pow(1.0 + earth, 0.25));
}

double carries_warmth(const PlanetSpec& planet) {
    return std::pow(spin_of(planet), kSpinPower) * std::pow(planet.air_bar, kAirPower) *
           std::pow(planet.radius_km / kEarthKm, kSizePower) *
           std::pow(planet.surface_gravity_ms2 / kEarthGravity, kGravityPower);
}

double storms_mix(const PlanetSpec& planet) {
    // Warmth is carried by the square of the way, and lost the slower the more air there is.
    const double size = planet.radius_km / kEarthKm;
    return carries_warmth(planet) * size * size / planet.air_bar *
           (planet.surface_gravity_ms2 / kEarthGravity);
}

double sinks_at(const PlanetSpec& planet, double earth_deg) {
    // Air that moves poleward keeps its spin and gets ahead of the ground, by more the further
    // it goes, until such winds break up into storms (Held 2000). That wind grows as
    // W sin^2/cos and the limit as cos/(W sin^2), W being the speed of the ground: so
    // sin^2/cos goes as 1/W.
    const double s = std::sin(earth_deg * kDegree), c = std::cos(earth_deg * kDegree);
    const double reach = s * s / c / whirl(planet);
    return std::acos((std::sqrt(reach * reach + 4.0) - reach) / 2.0) / kDegree;
}

double rises_at(const PlanetSpec& planet, double warmest_deg) {
    // Goes as W^-2/3 (Hill, Bordoni and Mitchell 2021), and to the pole where W is small.
    return std::atan(std::tan(warmest_deg * kDegree) * std::pow(whirl(planet), -2.0 / 3.0)) /
           kDegree;
}

double Belts::operator()(double degrees) const {
    if (degrees <= at_deg.front())
        return hpa.front();
    for (std::size_t k = 1; k < at_deg.size(); ++k) {
        if (degrees < at_deg[k]) {
            const double t = (degrees - at_deg[k - 1]) / (at_deg[k] - at_deg[k - 1]);
            return hpa[k - 1] + (0.5 - 0.5 * std::cos(kPi * t)) * (hpa[k] - hpa[k - 1]);
        }
    }
    return hpa.back();
}

Belts belts_of(const PlanetSpec& planet) {
    // Winds near the ground are about as strong however fast the planet turns: storms pass on
    // less push where it is fast, but to a narrower belt. Pressure holds a wind up against the
    // turning, so a belt's step in pressure goes as W, its width, the sine of its latitude and
    // the weight of the air.
    Belts out;
    const double w = whirl(planet) * planet.air_bar;
    const auto hold = [](double from, double to) {
        return (to - from) * std::sin(0.5 * (from + to) * kDegree);
    };
    const auto add = [&](double to, double earth_step, double earth_from, double earth_to) {
        const double from = out.at_deg.back();
        out.hpa.push_back(out.hpa.back() +
                          earth_step * w * hold(from, to) / hold(earth_from, earth_to));
        out.at_deg.push_back(to);
    };
    const double high = sinks_at(planet, kHighAt);
    out.at_deg = {kCalmTo * high / kHighAt};
    out.hpa = {kCalmHpa};
    add(high, kHighHpa - kCalmHpa, kCalmTo, kHighAt);
    // Beyond it storms make jets, as far apart as the eddies can grow before the change in the
    // turning stops them (Rhines 1975): W^-1/2. A whole number of them fits before the pole.
    const double width = (kStormAt - kHighAt) / std::sqrt(whirl(planet));
    const int count = std::max(1, static_cast<int>(std::lround((90.0 - high) / width)));
    for (int k = 1; k <= count; ++k) {
        const double to = k == count ? 90.0 : high + k * width;
        // Where there is less room than a storm needs, those that fit are smaller, and push
        // the air along by the square of their size. On long days hardly any are left
        // (Kaspi and Showman 2015), and the air sinks at the pole.
        if (k == 1)
            add(to, (kStormHpa - kHighHpa) * std::pow(std::min(1.0, (90.0 - high) / width), 2.0),
                kHighAt, kStormAt);
        else  // as strong as Earth's last one
            add(to, (k % 2 == 0 ? 1.0 : -1.0) * (kPoleHpa - kStormHpa), kStormAt, 90.0);
    }
    return out;
}

}  // namespace worldgen
