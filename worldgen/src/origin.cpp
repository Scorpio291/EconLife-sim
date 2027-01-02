#include "worldgen/origin.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "vec3.h"

namespace worldgen {

namespace {

constexpr double kNewton = 6.674e-11;
constexpr double kEarthKg = 5.972e24, kSunKg = 1.989e30, kMoonKg = 7.342e22;
constexpr double kEarthM = 6.371e6, kAuM = 1.496e11;
constexpr double kDayS = 86400.0, kYearDays = 365.25;

// Rock gives way under its own weight (Zeng, Sasselov and Jacobsen 2016, for 1 to 8 Earths
// with a core like Earth's). Venus and Mars lie within 3% of it.
constexpr double kSizePower = 1.0 / 3.7;
// Light of a star by its mass, and its far ultraviolet by its light (Zahnle and Catling 2017).
constexpr double kLightPower = 3.75, kHarshPower = 0.4;
// A star like the Sun burns for so long, and others in proportion to mass over light.
constexpr double kSunLastsGyr = 10.0;
// In more sunlight than this, next to Earth's, vapour keeps in all the heat that the sun gives
// and the seas boil away. Fitted to 0.99, 1.107 and 1.188 for a tenth, one and five Earths
// (Kopparapu and others 2014).
constexpr double kBoils = 1.107, kBoilsPower = 0.0485;
// Far ultraviolet blows air away. What is left divides the worlds with air from those without
// along escape speed to the 4th (the same). Mars, with its last 0.6%, stands for that line.
constexpr double kMarsMass = 0.1074, kMarsSize = 0.532, kMarsAu = 1.524;

// Tides lag behind what raises them, by friction. In all by as much as took the Moon to where
// it is in the time there was, with Earth's give (both from Barnes 2017). In rock alone by far
// less (Ray, Eanes and Lemoine 2001); the rest is water's friction, and goes as its share.
constexpr double kGives = 0.3, kLag = 1.0 / 34.0, kRockLag = 1.0 / 280.0;
constexpr double kEarthSea = 0.71;
constexpr double kInertia = 0.33;        // of mass times radius squared, Earth's
constexpr double kMoonDensity = 3340.0;  // kg/m3
// A moon gathers outside the Roche limit, and is lost beyond about half the Hill radius
// (Domingos, Winter and Yokoyama 2006).
constexpr double kRoche = 2.46, kHillShare = 0.49;
// Two closer than so many of their common Hill radii come to cross paths (Gladman 1993).
constexpr double kApart = 3.46;

std::string digits(double value, int places) {
    char out[40];
    std::snprintf(out, sizeof out, "%.*f", places, value);
    return out;
}

struct Orbit {
    double kg, far_m;
};
struct Spinning {
    double turn;  // radians a second
    std::vector<Orbit> moons;
    // The moon that the planet always shows the same side, if any.
    int faces = -1;
};
struct Change {
    double turn = 0.0;  // a second
    std::vector<double> far;
};

// The moons and the suns brake the planet, and what spin it loses lifts the moons.
struct Braking {
    double planet_kg, size_m, suns_kg, sun_m, lag;

    double around(const Orbit& moon) const {  // radians a second
        return std::sqrt(kNewton * (planet_kg + moon.kg) / std::pow(moon.far_m, 3.0));
    }
    double year_turn() const { return std::sqrt(kNewton * suns_kg / std::pow(sun_m, 3.0)); }
    double inertia() const { return kInertia * planet_kg * size_m * size_m; }
    // Turning force of a body on the bulge it raises, N m.
    double torque(double kg, double metres) const {
        return 1.5 * kGives * lag * kNewton * kg * kg * std::pow(size_m, 5.0) /
               std::pow(metres, 6.0);
    }
    Change change(const Spinning& now) const {
        Change out;
        // The planet turns ahead of its suns until it stops for them, where after() ends.
        double brakes = torque(suns_kg, sun_m);
        double swung = 0.0;  // N m s that a moon gains for each metre
        for (std::size_t k = 0; k < now.moons.size(); ++k) {
            const Orbit& moon = now.moons[k];
            const double n = around(moon);
            const double reduced = moon.kg * planet_kg / (planet_kg + moon.kg);
            const double gains = 0.5 * reduced * n * moon.far_m;
            if (static_cast<int>(k) == now.faces) {
                swung = gains;
                out.far.push_back(0.0);
                continue;
            }
            const double force = std::copysign(torque(moon.kg, moon.far_m), now.turn - n);
            brakes += force;
            out.far.push_back(force / gains);
        }
        if (now.faces < 0) {
            out.turn = -brakes / inertia();
            return out;
        }
        // Planet and moon turn as one, and lose together what the others take.
        const Orbit& held = now.moons[static_cast<std::size_t>(now.faces)];
        const double slows = -1.5 * around(held) / held.far_m;
        const double moves = -brakes / (swung + inertia() * slows);
        out.far[static_cast<std::size_t>(now.faces)] = moves;
        out.turn = slows * moves;
        return out;
    }
    // Whether tides can hold the planet's turning to this moon's way around.
    bool holds(const Spinning& now, std::size_t k) const {
        const Orbit& moon = now.moons[k];
        const double reduced = moon.kg * planet_kg / (planet_kg + moon.kg);
        double others = torque(suns_kg, sun_m);
        for (std::size_t j = 0; j < now.moons.size(); ++j)
            if (j != k)
                others += torque(now.moons[j].kg, now.moons[j].far_m);
        // Nearer than this a moon that gains height slows more than the planet does.
        return reduced * moon.far_m * moon.far_m > 3.0 * inertia() &&
               torque(moon.kg, moon.far_m) > others;
    }
    double nearest() const {
        const double density = planet_kg / (4.0 / 3.0 * kPi * std::pow(size_m, 3.0));
        return kRoche * size_m * std::cbrt(density / kMoonDensity);
    }
    double furthest() const { return kHillShare * sun_m * std::cbrt(planet_kg / (3.0 * suns_kg)); }

    // One that comes too near breaks up, one that gets too far goes its own way, and two whose
    // paths cross become one.
    void clear(std::vector<Orbit>& moons) const {
        std::erase_if(moons, [&](const Orbit& m) {
            return m.far_m < nearest() * (1.0 - 1e-9) || m.far_m > furthest();
        });
        std::sort(moons.begin(), moons.end(),
                  [](const Orbit& a, const Orbit& b) { return a.far_m < b.far_m; });
        for (std::size_t k = 0; k + 1 < moons.size();) {
            const Orbit a = moons[k], b = moons[k + 1];
            const double hill =
                0.5 * (a.far_m + b.far_m) * std::cbrt((a.kg + b.kg) / (3.0 * planet_kg));
            if (b.far_m - a.far_m > kApart * hill) {
                ++k;
                continue;
            }
            const double kg = a.kg + b.kg;
            const double root = (a.kg * std::sqrt(a.far_m) + b.kg * std::sqrt(b.far_m)) / kg;
            moons[k] = {kg, root * root};
            moons.erase(moons.begin() + static_cast<std::ptrdiff_t>(k) + 1);
            k = 0;
        }
    }
    Spinning after(Spinning now, double seconds) const {
        clear(now.moons);
        const auto ahead = [this](const Spinning& s, std::size_t k) {
            return s.turn > around(s.moons[k]);
        };
        while (seconds > 0.0 && now.turn > year_turn()) {
            constexpr double kShare = 0.002;  // of each, in a step
            const Change first = change(now);
            double s = seconds;
            if (first.turn != 0.0)
                s = std::min(s, kShare * now.turn / std::abs(first.turn));
            for (std::size_t k = 0; k < now.moons.size(); ++k)
                s = std::min(s, kShare * now.moons[k].far_m / std::abs(first.far[k]));
            const auto moved = [&now](const Change& way, double time) {
                Spinning out{now.turn, {}, now.faces};
                out.moons.assign(now.moons.begin(), now.moons.end());
                out.turn += time * way.turn;
                for (std::size_t k = 0; k < out.moons.size(); ++k)
                    out.moons[k].far_m += time * way.far[k];
                return out;
            };
            Spinning next = moved(change(moved(first, 0.5 * s)), s);
            for (std::size_t k = 0; now.faces < 0 && k < now.moons.size(); ++k)
                if (ahead(now, k) != ahead(next, k) && holds(next, k))
                    next.faces = static_cast<int>(k);
            if (next.faces >= 0 && !holds(next, static_cast<std::size_t>(next.faces)))
                next.faces = -1;
            seconds -= s;
            const std::size_t count = next.moons.size();
            clear(next.moons);
            if (next.moons.size() != count)
                next.faces = -1;
            now = std::move(next);
        }
        return now;
    }
};

// To the digits that are worth showing, so that Earth's causes give Earth's own numbers.
double to_step(double value, double step) {
    return std::round(value / step) * step;
}

}  // namespace

Followed follow(const OriginSpec& origin, const WorldSpec& rest) {
    validate(origin);
    Followed out;
    PlanetSpec& planet = out.planet;
    planet = rest.planet;
    const double mass = origin.mass_earths;
    const double size = std::pow(mass, kSizePower);
    const double gravity = mass / (size * size);
    planet.radius_km = 6371.0 * size;
    planet.surface_gravity_ms2 = 9.81 * gravity;
    // Gases come with the rock, so there is more above each square metre of a heavy planet,
    // and it weighs more (Kopparapu and others 2014).
    planet.air_bar = origin.air_share * gravity * gravity;

    double light = 0.0, harsh = 0.0, suns = 0.0;
    std::vector<std::string> problems;
    for (const double sun : {origin.sun_mass, origin.second_sun_mass}) {
        if (sun <= 0.0)
            continue;
        const double shines = std::pow(sun, kLightPower);
        light += shines;
        harsh += std::pow(shines, kHarshPower);
        suns += sun;
        if (origin.age_gyr > kSunLastsGyr * sun / shines)
            problems.push_back("so heavy a sun burns out after " +
                               digits(kSunLastsGyr * sun / shines, 1) + " billion years");
    }
    const double au = origin.distance_au;
    planet.star_luminosity_solar = light;
    planet.solar_distance_au = au;
    planet.year_days = kYearDays * std::sqrt(au * au * au / suns);

    const double bears = kBoils * std::pow(mass, kBoilsPower);
    if (light / (au * au) > bears)
        problems.push_back("so near its suns the seas would boil away: it has to be at least " +
                           digits(std::ceil(100.0 * std::sqrt(light / bears)) / 100.0, 2) +
                           " times as far out as Earth");
    const double holds = std::pow(mass / size / (kMarsMass / kMarsSize), 2.0) / (kMarsAu * kMarsAu);
    if (harsh / (au * au) > holds)
        problems.push_back("its suns would have blown its air away: it is too light to be so near");

    const double at_birth = 2.0 * kPi / (origin.birth_day_hours * 3600.0);
    const double sea = (1.0 - rest.surface.land_fraction) / kEarthSea;
    const Braking braking{mass * kEarthKg, size * kEarthM, suns * kSunKg, au * kAuM,
                          kRockLag + (kLag - kRockLag) * sea};
    Spinning birth{at_birth, {}};
    for (const MoonSpec& moon : origin.moons)
        if (moon.mass > 0.0)
            birth.moons.push_back({moon.mass * kMoonKg, moon.born_at_km > 0.0
                                                            ? moon.born_at_km * 1000.0
                                                            : braking.nearest()});
    const Spinning now =
        braking.after(std::move(birth), origin.age_gyr * 1.0e9 * kYearDays * kDayS);
    const double year_turn = 2.0 * kPi / (planet.year_days * kDayS);
    const double noons = now.turn - year_turn;  // the sun goes around a little slower than stars
    planet.day_hours = noons > 0.0 ? to_step(2.0 * kPi / noons / 3600.0, 0.01) : 1.0e9;
    if (planet.day_hours > kLongestDayHours)
        problems.push_back(
            planet.day_hours > 24.0 * planet.year_days
                ? std::string(
                      "tides would have stopped its turning, and one side would always have day")
                : "tides would have slowed it to days of " + digits(planet.day_hours / 24.0, 0) +
                      " of ours, too long for a map of months to show. A lighter moon or a "
                      "younger planet turns faster");
    for (const Orbit& moon : now.moons)
        out.moons.push_back(
            {moon.kg / kMoonKg, moon.far_m / 1000.0, 2.0 * kPi / braking.around(moon) / kDayS});
    if (!problems.empty()) {
        std::string all = "no such planet can be made:";
        for (const std::string& p : problems)
            all += "\n  - " + p;
        throw WorldGenError(all);
    }
    return out;
}

}  // namespace worldgen
