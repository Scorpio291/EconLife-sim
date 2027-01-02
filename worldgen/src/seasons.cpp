// Seasons: how sea and land follow the sun, the winds that follow from it, and the
// ocean currents that the winds drive.

#include <algorithm>
#include <cmath>
#include <complex>

#include "air.h"
#include "balance.h"
#include "climate.h"
#include "stages.h"
#include "sunlight.h"

namespace worldgen {

namespace {

// Numbers without a source here are fitted together: the model ran on Earth's own map and
// was compared with the ERA5 reanalysis, 1990 to 2019, month by month. See README.md.

constexpr double kTurnPerS = 7.292e-5;  // Earth's

// Energy balance with seasons and continents, after North, Mengel and Short (1983).
constexpr double kAbsorbed = 0.70;
constexpr double kLossWm2K = 5.59;     // heat lost to space and to the air above, for each degree
constexpr double kSpreadWm2K = 0.751;  // heat carried down a temperature slope, on a unit sphere
constexpr double kLandWyr = 0.129;     // heat kept, W years per m2 and K: soil and air
// Dry ground cannot cool itself by drying, so more of the sunlight warms it and the air
// over it.
constexpr double kDryHeats = 0.086;    // of sunlight
constexpr double kStirsMs = 4.42;      // wind that doubles the depth of sea that warms and cools
constexpr double kSeaWyr = 2.26;       // the top 17 m of a calm sea; wind stirs in more
constexpr double kIceWyr = 0.815;      // sea ice
constexpr double kFrozenC = -4.6;      // colder than this over the year, ice and snow last
constexpr double kIceAbsorbs = 0.094;  // of sunlight, over ice
constexpr double kIceCoolsK = 3.89;    // over the year, because it reflects
constexpr double kIceMeltsC = 2.81;    // ice on land grows where no month is warmer than this
constexpr double kMeltingC = 0.5;      // no warmer than this over melting ice
// Air and sea carry heat from sunny to dark latitudes, so 1 W/m2 more of sunlight
// over the year leaves a place this much warmer. Fitted to ERA5 over the sea.
constexpr double kKelvinPerWm2 = 0.162;
constexpr double kToSpaceWm2K = 2.09;  // heat lost to space for each degree (North 1981)
constexpr double kAirHeat = 1.0e7;     // J per m2 and K of the whole column of air
constexpr double kWindShare = 0.185;   // of it that moves with the wind near the ground

// Air warmed more than the rest of its latitude by the ground below rises and draws in air from
// around. The wind settles between that pull, the turning of the planet and drag (Gill 1980).
constexpr double kDrawDrag = 7.4e-6;     // per second
constexpr double kDrawReachM2 = 3.1e-9;  // loss of the pull, s/m2
constexpr double kDrawnByHeat = 4.0e-7;  // for each K
// A month's wind is the mean of many days whose lows and highs lie elsewhere.
constexpr double kGustKm = 410.0;
constexpr double kHeatKm = 2000.0;  // over which the air above shares its warmth
constexpr double kAirDensity = 1.2;
constexpr double kDrag = 2.1e-5;  // per second
// Rising air follows the warmest latitude. Places this much cooler matter e times less.
constexpr double kWarmestK = 11.5;
constexpr double kLongitudeReach = 31.5;  // degrees to each side

constexpr double kSeaDensity = 1025.0;
constexpr double kSeaHeat = 4.1e6;       // J per m3 and K
constexpr double kWindGrip = 1.3e-3;     // drag coefficient of wind on water
constexpr double kStormyK = 5.46;        // K in 1,000 km, times the sine of the latitude
constexpr double kWestEdgeKm = 130.0;    // width of the swift currents along western shores
constexpr double kWarmShare = 0.3;       // of a current lies above the cold deep water
constexpr double kSeaToAirWm2K = 30.0;   // heat a warm sea gives the air
constexpr double kSeaStirring = 1000.0;  // m2/s by eddies, over the top
constexpr double kSeaDepthM = 300.0;     // that moves
constexpr double kDeepColderK = 2.0;     // water drawn up along a coast

constexpr int kRounds = 15;    // of the solver
constexpr int kAirRounds = 4;  // enough for what the air evens out anyway

using Complex = std::complex<double>;

// Earth's numbers above, as they are on this planet.
struct Air {
    double turn_per_s, density, heat;  // per second, kg/m3, J per m2 and K
    double carries;                    // warmth, next to Earth
    double spin;                       // next to Earth
    const PlanetSpec& planet;
    Belts belts;

    explicit Air(const PlanetSpec& p)
        : turn_per_s(kTurnPerS * spin_of(p)),
          density(kAirDensity * p.air_bar),
          heat(kAirHeat * p.air_bar * 9.81 / p.surface_gravity_ms2),
          carries(carries_warmth(p)),
          spin(spin_of(p)),
          planet(p),
          belts(belts_of(p)) {}
};

// The ground around each cell, worked out once.
struct Frame {
    const Grid& grid;
    std::vector<Vec3> east, north;
    std::vector<float> link_east, link_north;  // direction to each neighbour
    double step_m = 0.0;
    double curve = 0.0;  // Laplacian on the unit sphere = curve * sum of differences

    explicit Frame(const Grid& g) : grid(g) {
        const std::size_t n = g.size();
        east.resize(n);
        north.resize(n);
        link_east.resize(g.neighbor.size());
        link_north.resize(g.neighbor.size());
        step_m = g.spacing_km * 1000.0;
        const double angle = g.spacing_km / g.radius_km;
        curve = 2.0 / 3.0 / (angle * angle);
        for (std::size_t i = 0; i < n; ++i) {
            const Vec3& at = g.center[i];
            const double c = std::max(1e-9, std::hypot(at.x, at.y));
            east[i] = {-at.y / c, at.x / c, 0.0};
            north[i] = cross(at, east[i]);
            for (uint32_t e = g.first_neighbor[i]; e < g.first_neighbor[i + 1]; ++e) {
                const Vec3 line = g.center[g.neighbor[e]] - at;
                const double x = dot(line, east[i]), y = dot(line, north[i]);
                const double len = std::hypot(x, y);
                link_east[e] = static_cast<float>(x / len);
                link_north[e] = static_cast<float>(y / len);
            }
        }
    }
    // Slope of a field towards east and north, per metre.
    template <typename Field>
    std::pair<double, double> slope(const Field& f, std::size_t i) const {
        double x = 0.0, y = 0.0;
        const uint32_t from = grid.first_neighbor[i], to = grid.first_neighbor[i + 1];
        for (uint32_t e = from; e < to; ++e) {
            const double rise =
                static_cast<double>(f[grid.neighbor[e]]) - static_cast<double>(f[i]);
            x += rise * static_cast<double>(link_east[e]);
            y += rise * static_cast<double>(link_north[e]);
        }
        const double per = 2.0 / (static_cast<double>(to - from) * step_m);
        return {x * per, y * per};
    }
};

struct Wind {
    std::vector<double> east, north;
};

// How strongly the wind brings neighbour e's air to cell i, per second.
double upwind(const Frame& f, const Wind& wind, std::size_t i, uint32_t e) {
    const double towards = wind.east[i] * static_cast<double>(f.link_east[e]) +
                           wind.north[i] * static_cast<double>(f.link_north[e]);
    return std::max(0.0, -towards) * (2.0 / 3.0) / f.step_m;
}

// One turn of the year, or half of one, as an amplitude and a delay. `turns` in Earth's year.
std::vector<Complex> swing(const Frame& f, const Air& air, const std::vector<double>& keeps,
                           const std::vector<double>& absorbed, const std::vector<Complex>& light,
                           const std::vector<Complex>& also, const Wind& wind, double turns) {
    const double carries = kSpreadWm2K * air.carries * f.curve;
    Balance<Complex> heat(f.grid);
    for (std::size_t i = 0; i < f.grid.size(); ++i) {
        heat.loss[i] = Complex(kLossWm2K, 2.0 * kPi * turns * keeps[i]);
        heat.gain[i] = absorbed[i] * light[i] + also[i];
        for (uint32_t e = f.grid.first_neighbor[i]; e < f.grid.first_neighbor[i + 1]; ++e)
            heat.pull[e] = carries + kWindShare * air.heat * upwind(f, wind, i, e);
    }
    return solve(heat, f.grid, kRounds);
}

// The latitude where air rises, for each of 72 stretches of longitude.
constexpr int kStretches = 72;
std::array<double, kStretches> rising_latitude(const Grid& grid, const Air& air,
                                               const std::vector<float>& warmth) {
    // Mean warmth in boxes of 2 by 5 degrees.
    constexpr int kRows = 90;
    std::vector<double> sum(kRows * kStretches, 0.0), count(kRows * kStretches, 0.0);
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const int row = std::clamp(static_cast<int>((grid.latitude_deg[i] + 90.0) / 2.0), 0, 89);
        const int column =
            std::clamp(static_cast<int>((grid.longitude_deg[i] + 180.0) / 5.0), 0, 71);
        const auto box = static_cast<std::size_t>(row * kStretches + column);
        sum[box] += static_cast<double>(warmth[i]);
        count[box] += 1.0;
    }
    std::array<double, kStretches> out{};
    const int reach = static_cast<int>(kLongitudeReach / 5.0);
    for (int c = 0; c < kStretches; ++c) {
        std::array<double, kRows> by_row{};
        double warmest = -300.0;
        for (int row = 22; row < 68; ++row) {
            double s = 0.0, m = 0.0;
            for (int d = -reach; d <= reach; ++d) {
                const auto box =
                    static_cast<std::size_t>(row * kStretches + (c + d + kStretches) % kStretches);
                const double w = 1.0 - std::abs(d) / (reach + 1.0);
                s += w * sum[box];
                m += w * count[box];
            }
            by_row[static_cast<std::size_t>(row)] = m > 0.0 ? s / m : -300.0;
            warmest = std::max(warmest, by_row[static_cast<std::size_t>(row)]);
        }
        double at = 0.0, total = 0.0;
        for (int row = 22; row < 68; ++row) {
            const double latitude = 2.0 * row - 89.0;
            const double w =
                std::cos(latitude * kPi / 180.0) *
                std::exp((by_row[static_cast<std::size_t>(row)] - warmest) / kWarmestK);
            at += w * latitude;
            total += w;
        }
        out[static_cast<std::size_t>(c)] = rises_at(air.planet, at / total);
    }
    return out;
}

// How far each value lies from the mean of its latitude.
std::vector<double> apart_from_latitude(const Grid& grid, const std::vector<float>& values) {
    const std::size_t n = grid.size();
    std::array<double, 181> sum{}, count{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
        for (std::size_t r = row > 2 ? row - 2 : 0; r <= std::min<std::size_t>(180, row + 2); ++r) {
            sum[r] += static_cast<double>(values[i]);
            count[r] += 1.0;
        }
    }
    std::vector<double> apart(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
        apart[i] = static_cast<double>(values[i]) - sum[row] / count[row];
    }
    return apart;
}

// Each value shared with the ground around it, over about `km`. As spread(), but solved in
// one go, which pays off over long distances.
std::vector<double> shared(const Frame& f, const std::vector<double>& values, double km) {
    Balance<double> even(f.grid);
    const double pull = (2.0 / 3.0) * 0.5 * km * km / (f.grid.spacing_km * f.grid.spacing_km);
    for (std::size_t i = 0; i < values.size(); ++i) {
        even.gain[i] = values[i];
        even.loss[i] = 1.0;
        for (uint32_t e = f.grid.first_neighbor[i]; e < f.grid.first_neighbor[i + 1]; ++e)
            even.pull[e] = pull;
    }
    return solve(even, f.grid, kAirRounds);
}

// The wind that flows to where the air is heated most.
Wind drawn_to_heat(const Frame& f, const Air& air, const std::vector<float>& warmth) {
    const Grid& grid = f.grid;
    const std::size_t n = grid.size();
    std::vector<double> heat = apart_from_latitude(grid, warmth);
    for (double& h : heat)
        h *= kDrawnByHeat;
    heat = shared(f, heat, kHeatKm);
    const auto turn = [&](std::size_t i) { return 2.0 * air.turn_per_s * grid.center[i].z; };
    const auto gives_way = [&](std::size_t i) {
        return kDrawDrag / (kDrawDrag * kDrawDrag + turn(i) * turn(i));
    };
    Balance<double> low(grid);
    for (std::size_t i = 0; i < n; ++i) {
        const double z = grid.center[i].z, now = gives_way(i);
        const double beta = 2.0 * air.turn_per_s * std::sqrt(std::max(0.0, 1.0 - z * z)) /
                            (grid.radius_km * 1000.0);
        // Towards the pole the same pull gives another wind, so lows drift west.
        const double drift = beta * (kDrawDrag * kDrawDrag - turn(i) * turn(i)) * now * now /
                             (kDrawDrag * kDrawDrag);
        low.gain[i] = -heat[i];
        low.loss[i] = kDrawReachM2;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            low.pull[e] = (2.0 / 3.0) / f.step_m *
                          (0.5 * (now + gives_way(grid.neighbor[e])) / f.step_m +
                           std::max(0.0, -drift * static_cast<double>(f.link_east[e])));
    }
    const std::vector<double> pull = solve(low, grid, kAirRounds);
    Wind wind{std::vector<double>(n), std::vector<double>(n)};
    for (std::size_t i = 0; i < n; ++i) {
        const auto [x, y] = f.slope(pull, i);
        const double per = gives_way(i) / kDrawDrag;
        wind.east[i] = -(kDrawDrag * x + turn(i) * y) * per;
        wind.north[i] = -(kDrawDrag * y - turn(i) * x) * per;
    }
    return wind;
}

// Wind from pressure: the belts about the rising air, and what draws it aside.
Wind blow(const Frame& f, const Air& air, const std::vector<float>& warmth) {
    const Grid& grid = f.grid;
    const std::size_t n = grid.size();
    const std::array<double, kStretches> rising = rising_latitude(grid, air, warmth);
    std::vector<double> pressure(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = (grid.longitude_deg[i] + 180.0) / 5.0 - 0.5;
        const double floor = std::floor(x);
        const auto c =
            static_cast<std::size_t>((static_cast<int>(floor) + kStretches) % kStretches);
        const double at = rising[c] + (x - floor) * (rising[(c + 1) % kStretches] - rising[c]);
        const double from = grid.latitude_deg[i] - at;
        const double belt = 90.0 * std::abs(from) / (from > 0.0 ? 90.0 - at : 90.0 + at);
        pressure[i] = 100.0 * air.belts(belt);
    }
    Wind wind{std::vector<double>(n), std::vector<double>(n)};
    for (std::size_t i = 0; i < n; ++i) {
        const auto [px, py] = f.slope(pressure, i);
        const double turn = 2.0 * air.turn_per_s * grid.center[i].z;
        const double ax = -px / air.density, ay = -py / air.density;
        const double per = 1.0 / (kDrag * kDrag + turn * turn);
        wind.east[i] = (kDrag * ax + turn * ay) * per;
        wind.north[i] = (kDrag * ay - turn * ax) * per;
    }
    wind.east = spread(grid, std::move(wind.east), kGustKm);
    wind.north = spread(grid, std::move(wind.north), kGustKm);
    const Wind aside = drawn_to_heat(f, air, warmth);
    for (std::size_t i = 0; i < n; ++i) {
        wind.east[i] += aside.east[i];
        wind.north[i] += aside.north[i];
    }
    return wind;
}

// What currents add to the sea's yearly warmth. The wind turns the water round
// each ocean (Stommel 1948): swift warm currents poleward along western shores,
// slow cool ones back along the eastern, where the wind also draws up cold water.
std::vector<double> ocean_currents(const Frame& f, const Air& air, const Ground& ground,
                                   const Wind& wind, const std::vector<double>& yearly_c) {
    const Grid& grid = f.grid;
    const std::size_t n = grid.size();
    std::vector<double> pull_east(n), pull_north(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double speed = std::hypot(wind.east[i], wind.north[i], kGustMs);
        pull_east[i] = air.density * kWindGrip * speed * wind.east[i] / kSeaDensity;
        pull_north[i] = air.density * kWindGrip * speed * wind.north[i] / kSeaDensity;
    }
    const double lap = (2.0 / 3.0) / (f.step_m * f.step_m);
    std::vector<double> twist(n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        twist[i] = f.slope(pull_north, i).first - f.slope(pull_east, i).second;
    const double edge = std::max(kWestEdgeKm * 1000.0, f.step_m);
    Balance<double> turning(grid);
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] == 0) {
            turning.hold(i, 0.0);
            continue;
        }
        const double c = std::sqrt(std::max(0.03, 1.0 - grid.center[i].z * grid.center[i].z));
        const double beta = 2.0 * air.turn_per_s * c / (grid.radius_km * 1000.0);
        turning.gain[i] = -twist[i] / beta * f.step_m;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            turning.pull[e] = edge * lap * f.step_m +
                              std::max(0.0, static_cast<double>(f.link_east[e])) * (2.0 / 3.0);
    }
    const std::vector<double> stream = solve(turning, grid, kRounds);
    // m2/s, all the water that moves.
    Wind flow{std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] == 0)
            continue;
        const auto [x, y] = f.slope(stream, i);
        flow.east[i] = -y;
        flow.north[i] = x;
    }
    std::vector<double> drawn(n, 0.0);  // W/m2 taken by cold water from below
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] == 0)
            continue;
        double off = 0.0;
        const double sine = grid.center[i].z;
        const double turn =
            2.0 * air.turn_per_s * (sine < 0.0 ? std::min(sine, -0.17) : std::max(sine, 0.17));
        // The top of the sea moves to the right of the wind in the north.
        const double x = pull_north[i] / turn, y = -pull_east[i] / turn;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            if (ground.ocean[grid.neighbor[e]] == 0)
                off += std::max(0.0, -(x * static_cast<double>(f.link_east[e]) +
                                       y * static_cast<double>(f.link_north[e])));
        }
        drawn[i] = kSeaHeat * off * (2.0 / 3.0) / f.step_m * kDeepColderK;
    }
    Balance<double> heat(grid);
    const auto sea = [&](std::size_t i) { return std::max(-1.8, yearly_c[i]); };
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] == 0) {
            heat.hold(i, 0.0);
            continue;
        }
        heat.loss[i] = kSeaToAirWm2K;
        heat.gain[i] = -drawn[i];
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e) {
            const uint32_t j = grid.neighbor[e];
            if (ground.ocean[j] == 0)
                continue;
            heat.pull[e] =
                kSeaHeat * (kWarmShare * upwind(f, flow, i, e) + kSeaStirring * kSeaDepthM * lap);
            heat.gain[i] += heat.pull[e] * (sea(j) - sea(i));
        }
    }
    return solve(heat, grid, kRounds);
}

}  // namespace

Seasons build_seasons(const WorldSpec& spec, const Grid& grid, const Ground& ground,
                      const std::vector<float>& insolation_wm2, double solar_constant_wm2,
                      double mean_c, double lapse_k_per_km, const Monthly& dry) {
    const std::size_t n = grid.size();
    const Frame f(grid);
    const Air air(spec.planet);
    // On a sunnier planet the same share of difference in light counts for less.
    const double sun = solar_constant_wm2 / 4.0;
    // The contrast is what is lost to space and what is carried off between them.
    const double warms = kKelvinPerWm2 / (1.0 + (1.0 - kKelvinPerWm2 * kToSpaceWm2K / kAbsorbed) *
                                                    (air.carries - 1.0));
    std::vector<double> bare_c(n), yearly_c(n);  // without ice, and with it
    for (std::size_t i = 0; i < n; ++i) {
        const double t =
            mean_c + warms * 340.0 / sun * (static_cast<double>(insolation_wm2[i]) - sun);
        bare_c[i] = t;
        yearly_c[i] = t - kIceCoolsK / (1.0 + std::exp((t - kFrozenC) / 1.5));
    }
    Seasons s;
    s.storms_mix = storms_mix(spec.planet);
    s.air_bar = spec.planet.air_bar;
    s.month_days = spec.planet.year_days / kMonths;
    s.sunlight = sun / (1361.0 / 4.0);

    // Sunlight by month, and its yearly and half-yearly swing.
    const double sin_tilt = std::sin(spec.planet.axial_tilt_degrees * kPi / 180.0);
    std::vector<Complex> once(n), twice(n), dry_once(n), dry_twice(n);
    std::vector<double> dry_year(n, 0.0);
    for (int m = 0; m < kMonths; ++m) {
        const auto month = static_cast<std::size_t>(m);
        s.sunlight_wm2[month].assign(n, 0.0f);
        // Ten days after midwinter the year begins, as on Earth.
        constexpr int kSamples = 6;
        for (int d = 0; d < kSamples; ++d) {
            const double turn = 2.0 * kPi * ((m + (d + 0.5) / kSamples) / kMonths + 10.0 / 365.0);
            const double sin_declination = -sin_tilt * std::cos(turn);
            for (std::size_t i = 0; i < n; ++i) {
                const double light = solar_constant_wm2 *
                                     daily_sunlight(grid.center[i].z, sin_declination) / kSamples;
                s.sunlight_wm2[month][i] += static_cast<float>(light);
            }
        }
        const double at = 2.0 * kPi * (m + 0.5) / kMonths;
        for (std::size_t i = 0; i < n; ++i) {
            const auto light = static_cast<double>(s.sunlight_wm2[month][i]);
            once[i] += std::polar(light * 2.0 / kMonths, -at);
            twice[i] += std::polar(light * 2.0 / kMonths, -2.0 * at);
            if (dry[month].empty())
                continue;
            const double heats = kDryHeats * light * static_cast<double>(dry[month][i]);
            dry_year[i] += heats / kMonths;
            dry_once[i] += std::polar(heats * 2.0 / kMonths, -at);
            dry_twice[i] += std::polar(heats * 2.0 / kMonths, -2.0 * at);
        }
    }
    std::vector<float> year(n);
    for (std::size_t i = 0; i < n; ++i)
        year[i] = static_cast<float>(yearly_c[i]);
    Wind wind = blow(f, air, year);
    const std::vector<double> current = ocean_currents(f, air, ground, wind, yearly_c);

    // The land takes on some of what the sea beside it gained or lost, and winds
    // carry the sea's warmth ashore.
    const double carries = kSpreadWm2K * air.carries * f.curve;
    Balance<double> ashore(grid);
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] != 0) {
            ashore.hold(i, current[i]);
            continue;
        }
        ashore.loss[i] = kLossWm2K;
        ashore.gain[i] = dry_year[i];
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            ashore.pull[e] = carries + kWindShare * air.heat * upwind(f, wind, i, e);
    }
    const std::vector<double> settled = solve(ashore, grid, kRounds);
    s.current.resize(n);
    std::vector<double> mean(n), keeps(n), absorbed(n);
    for (std::size_t i = 0; i < n; ++i) {
        s.current[i] = static_cast<float>(settled[i]);
        mean[i] = bare_c[i] + settled[i];
        absorbed[i] = kAbsorbed;
        const double stirs = std::hypot(wind.east[i], wind.north[i]) / kStirsMs;
        keeps[i] = ground.ocean[i] == 0 ? kLandWyr : kSeaWyr * (1.0 + stirs * stirs);
        if (ground.ocean[i] == 0)
            continue;
        mean[i] = yearly_c[i] + settled[i];
        if (mean[i] < kFrozenC) {
            keeps[i] = kIceWyr;
            absorbed[i] = kIceAbsorbs;
        }
    }
    // Ground and sea have less time to warm and cool in a short year.
    const double turns = 365.25 / spec.planet.year_days;
    std::vector<Complex> a = swing(f, air, keeps, absorbed, once, dry_once, wind, turns);
    std::vector<Complex> b = swing(f, air, keeps, absorbed, twice, dry_twice, wind, 2.0 * turns);
    // On land snow melts in any summer warm enough, however cold the winter. Only where
    // none is does ice build up, as on Greenland and Antarctica.
    bool ice = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] != 0)
            continue;
        double warmest = -1e9;
        for (int m = 0; m < kMonths; ++m) {
            const double at = 2.0 * kPi * (m + 0.5) / kMonths;
            warmest = std::max(warmest, (a[i] * std::polar(1.0, at)).real() +
                                            (b[i] * std::polar(1.0, 2.0 * at)).real());
        }
        warmest += mean[i] - lapse_k_per_km * ground.height_km[i];
        if (warmest >= kIceMeltsC)
            continue;
        ice = true;
        mean[i] -= kIceCoolsK;
        keeps[i] = kIceWyr;
        absorbed[i] = kIceAbsorbs;
    }
    if (ice) {
        a = swing(f, air, keeps, absorbed, once, dry_once, wind, turns);
        b = swing(f, air, keeps, absorbed, twice, dry_twice, wind, 2.0 * turns);
    }
    for (int m = 0; m < kMonths; ++m) {
        const auto month = static_cast<std::size_t>(m);
        const double at = 2.0 * kPi * (m + 0.5) / kMonths;
        std::vector<float>& t = s.sea_level_c[month];
        t.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            t[i] = static_cast<float>(mean[i] + (a[i] * std::polar(1.0, at)).real() +
                                      (b[i] * std::polar(1.0, 2.0 * at)).real());
        for (std::size_t i = 0; i < n; ++i)
            if (absorbed[i] < kAbsorbed) {
                // Melting ice holds the air on it at this; t is the same air at sea level.
                const double higher = lapse_k_per_km * ground.height_km[i];
                t[i] = std::min(t[i], static_cast<float>(kMeltingC + higher));
            }
        wind = blow(f, air, t);
        s.east_ms[month].assign(wind.east.begin(), wind.east.end());
        s.north_ms[month].assign(wind.north.begin(), wind.north.end());
        // Storms feed on the contrast between warm and cold air where the planet's
        // turning is felt.
        s.storms[month].resize(n);
        std::vector<double> x(n), y(n);
        std::array<double, 181> sum{}, count{};
        for (std::size_t i = 0; i < n; ++i) {
            const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
            for (std::size_t r = row > 6 ? row - 6 : 0; r <= std::min<std::size_t>(180, row + 6);
                 ++r) {
                sum[r] += f.slope(t, i).second;
                count[r] += 1.0;
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
            const double drive =
                std::abs(sum[row] / count[row]) * 1.0e6 * air.spin * std::abs(grid.center[i].z);
            s.storms[month][i] =
                static_cast<float>(1.0 - std::exp(-drive * drive / (kStormyK * kStormyK)));
        }
    }
    return s;
}

}  // namespace worldgen
