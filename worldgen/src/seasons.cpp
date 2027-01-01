// Seasons: how sea and land follow the sun, the winds that follow from it, and the
// ocean currents that the winds drive.

#include <algorithm>
#include <cmath>
#include <complex>

#include "balance.h"
#include "climate.h"
#include "sunlight.h"

namespace worldgen {

namespace {

// Numbers without a source here are fitted together: the model ran on Earth's own map and
// was compared with the ERA5 reanalysis, 1990 to 2019, month by month. See README.md.

constexpr double kEarthKm = 6371.0;
constexpr double kDayS = 86400.0;
constexpr double kYearS = 3.156e7;
constexpr double kTurnPerS = 7.292e-5;  // Earth's; not a setting yet

// Energy balance with seasons and continents, after North, Mengel and Short (1983).
constexpr double kAbsorbed = 0.70;
constexpr double kLossWm2K = 1.4;     // heat lost to space for each degree
constexpr double kSpreadWm2K = 1.2;   // heat carried down a temperature slope, on a unit sphere
constexpr double kLandWyr = 0.1;      // heat kept, W years per m2 and K: soil and air
constexpr double kSeaWyr = 9.7;       // the top 75 m of the sea
constexpr double kIceWyr = 1.5;       // sea ice
constexpr double kFrozenC = -7.0;     // colder than this over the year, ice and snow last
constexpr double kIceAbsorbs = 0.42;  // of sunlight, over ice
constexpr double kIceCoolsK = 6.0;    // over the year, because it reflects
constexpr double kMeltingC = 0.5;     // no warmer than this over melting ice
// Air and sea carry heat from sunny to dark latitudes, so 1 W/m2 more of sunlight
// over the year leaves a place this much warmer. Fitted to ERA5 over the sea.
constexpr double kKelvinPerWm2 = 0.165;
constexpr double kAirHeat = 1.0e7;   // J per m2 and K of the whole column of air
constexpr double kWindShare = 0.38;  // of it that moves with the wind near the ground

// Pressure at sea level over an even planet, hPa: low where air rises at the
// warmest latitude and in the belt of storms, high where it sinks.
constexpr double kCalmHpa = 1010.0;  // where it rises
constexpr double kCalmTo = 7.7;      // degrees from there; the rising air wanders by day
constexpr double kHighHpa = 1015.0, kHighAt = 32.0;
constexpr double kStormHpa = 992.0, kStormAt = 63.0;
constexpr double kPoleHpa = 1004.0;
// Warm air is light: 1 K over the lowest 2 km, where the sea's and the land's
// own warmth reaches, takes this much off the pressure.
constexpr double kHpaPerK = 0.1;
// A month's wind is the mean of many days whose lows and highs lie elsewhere.
constexpr double kGustKm = 500.0;
constexpr double kHeatKm = 600.0;  // over which the air above shares its warmth
constexpr double kAirDensity = 1.2;
constexpr double kDrag = 2.0e-5;  // per second
// Rising air follows the warmest latitude. Places this much cooler matter e times less.
constexpr double kWarmestK = 5.5;
constexpr double kLongitudeReach = 16.0;  // degrees to each side

constexpr double kSeaDensity = 1025.0;
constexpr double kSeaHeat = 4.1e6;       // J per m3 and K
constexpr double kWindGrip = 1.3e-3;     // drag coefficient of wind on water
constexpr double kGust = 7.0;            // m/s: real winds vary about their mean
constexpr double kStormyK = 5.6;         // K in 1,000 km, times the sine of the latitude
constexpr double kWestEdgeKm = 130.0;    // width of the swift currents along western shores
constexpr double kWarmShare = 0.3;       // of a current lies above the cold deep water
constexpr double kSeaToAirWm2K = 30.0;   // heat a warm sea gives the air
constexpr double kSeaStirring = 1000.0;  // m2/s by eddies, over the top
constexpr double kSeaDepthM = 300.0;     // that moves
constexpr double kDeepColderK = 2.0;     // water drawn up along a coast

constexpr int kRounds = 15;  // of the solver

using Complex = std::complex<double>;

double belt_pressure(double a) {
    const auto between = [a](double from, double low, double to, double high) {
        const double t = std::clamp((a - from) / (to - from), 0.0, 1.0);
        return low + (0.5 - 0.5 * std::cos(kPi * t)) * (high - low);
    };
    if (a < kHighAt)
        return between(kCalmTo, kCalmHpa, kHighAt, kHighHpa);
    if (a < kStormAt)
        return between(kHighAt, kHighHpa, kStormAt, kStormHpa);
    return between(kStormAt, kStormHpa, 90.0, kPoleHpa);
}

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

// One turn of the year, or half of one, as an amplitude and a delay.
std::vector<Complex> swing(const Frame& f, const std::vector<double>& keeps,
                           const std::vector<double>& absorbed, const std::vector<Complex>& light,
                           const Wind& wind, double turns) {
    const double carries = kSpreadWm2K * f.curve * std::pow(kEarthKm / f.grid.radius_km, 2.0);
    Balance<Complex> heat(f.grid);
    for (std::size_t i = 0; i < f.grid.size(); ++i) {
        heat.loss[i] = Complex(kLossWm2K, 2.0 * kPi * turns * keeps[i]);
        heat.gain[i] = absorbed[i] * light[i];
        for (uint32_t e = f.grid.first_neighbor[i]; e < f.grid.first_neighbor[i + 1]; ++e)
            heat.pull[e] = carries + kWindShare * kAirHeat * upwind(f, wind, i, e);
    }
    return solve(heat, f.grid, kRounds);
}

// The latitude where air rises, for each of 72 stretches of longitude.
constexpr int kStretches = 72;
std::array<double, kStretches> rising_latitude(const Grid& grid, const std::vector<float>& warmth) {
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
        out[static_cast<std::size_t>(c)] = at / total;
    }
    return out;
}

// Wind from pressure: the belts about the rising air, and the warmth of sea and land.
Wind blow(const Frame& f, const std::vector<float>& warmth) {
    const Grid& grid = f.grid;
    const std::size_t n = grid.size();
    const std::array<double, kStretches> rising = rising_latitude(grid, warmth);
    // Warmth apart from what the latitude explains.
    std::array<double, 181> sum{}, count{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
        for (std::size_t r = row > 2 ? row - 2 : 0; r <= std::min<std::size_t>(180, row + 2); ++r) {
            sum[r] += static_cast<double>(warmth[i]);
            count[r] += 1.0;
        }
    }
    std::vector<double> apart(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto row = static_cast<std::size_t>(grid.latitude_deg[i] + 90.5);
        apart[i] = static_cast<double>(warmth[i]) - sum[row] / count[row];
    }
    apart = spread(grid, std::move(apart), kHeatKm);
    std::vector<double> pressure(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = (grid.longitude_deg[i] + 180.0) / 5.0 - 0.5;
        const double floor = std::floor(x);
        const auto c =
            static_cast<std::size_t>((static_cast<int>(floor) + kStretches) % kStretches);
        const double at = rising[c] + (x - floor) * (rising[(c + 1) % kStretches] - rising[c]);
        const double from = grid.latitude_deg[i] - at;
        const double belt = 90.0 * std::abs(from) / (from > 0.0 ? 90.0 - at : 90.0 + at);
        pressure[i] = 100.0 * (belt_pressure(belt) - kHpaPerK * apart[i]);
    }
    Wind wind{std::vector<double>(n), std::vector<double>(n)};
    for (std::size_t i = 0; i < n; ++i) {
        const auto [px, py] = f.slope(pressure, i);
        const double turn = 2.0 * kTurnPerS * grid.center[i].z;
        const double ax = -px / kAirDensity, ay = -py / kAirDensity;
        const double per = 1.0 / (kDrag * kDrag + turn * turn);
        wind.east[i] = (kDrag * ax + turn * ay) * per;
        wind.north[i] = (kDrag * ay - turn * ax) * per;
    }
    wind.east = spread(grid, std::move(wind.east), kGustKm);
    wind.north = spread(grid, std::move(wind.north), kGustKm);
    return wind;
}

// What currents add to the sea's yearly warmth. The wind turns the water round
// each ocean (Stommel 1948): swift warm currents poleward along western shores,
// slow cool ones back along the eastern, where the wind also draws up cold water.
std::vector<double> ocean_currents(const Frame& f, const Ground& ground, const Wind& wind,
                                   const std::vector<double>& yearly_c) {
    const Grid& grid = f.grid;
    const std::size_t n = grid.size();
    std::vector<double> pull_east(n), pull_north(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double speed = std::hypot(wind.east[i], wind.north[i], kGust);
        pull_east[i] = kAirDensity * kWindGrip * speed * wind.east[i] / kSeaDensity;
        pull_north[i] = kAirDensity * kWindGrip * speed * wind.north[i] / kSeaDensity;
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
        const double beta = 2.0 * kTurnPerS * c / (grid.radius_km * 1000.0);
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
            2.0 * kTurnPerS * (sine < 0.0 ? std::min(sine, -0.17) : std::max(sine, 0.17));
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
                      double mean_c) {
    const std::size_t n = grid.size();
    // On a sunnier planet the same share of difference in light counts for less.
    const double sun = solar_constant_wm2 / 4.0;
    std::vector<double> yearly_c(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t =
            mean_c + kKelvinPerWm2 * 340.0 / sun * (static_cast<double>(insolation_wm2[i]) - sun);
        yearly_c[i] = t - kIceCoolsK / (1.0 + std::exp((t - kFrozenC) / 1.5));
    }
    const Frame f(grid);
    Seasons s;

    // Sunlight by month, and its yearly and half-yearly swing.
    const double sin_tilt = std::sin(spec.planet.axial_tilt_degrees * kPi / 180.0);
    std::vector<Complex> once(n), twice(n);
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
        }
    }
    std::vector<float> year(n);
    for (std::size_t i = 0; i < n; ++i)
        year[i] = static_cast<float>(yearly_c[i]);
    Wind wind = blow(f, year);
    const std::vector<double> current = ocean_currents(f, ground, wind, yearly_c);

    // The land takes on some of what the sea beside it gained or lost, and winds
    // carry the sea's warmth ashore.
    const double carries = kSpreadWm2K * f.curve * std::pow(kEarthKm / grid.radius_km, 2.0);
    Balance<double> ashore(grid);
    for (std::size_t i = 0; i < n; ++i) {
        if (ground.ocean[i] != 0) {
            ashore.hold(i, current[i]);
            continue;
        }
        ashore.loss[i] = kLossWm2K;
        for (uint32_t e = grid.first_neighbor[i]; e < grid.first_neighbor[i + 1]; ++e)
            ashore.pull[e] = carries + kWindShare * kAirHeat * upwind(f, wind, i, e);
    }
    const std::vector<double> settled = solve(ashore, grid, kRounds);
    s.current.resize(n);
    std::vector<double> keeps(n), absorbed(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double mean = yearly_c[i] + settled[i];
        s.current[i] = static_cast<float>(settled[i]);
        const bool frozen = mean < kFrozenC;
        keeps[i] = ground.ocean[i] == 0 ? kLandWyr : (frozen ? kIceWyr : kSeaWyr);
        absorbed[i] = frozen ? kIceAbsorbs : kAbsorbed;
    }
    const std::vector<Complex> a = swing(f, keeps, absorbed, once, wind, 1.0);
    const std::vector<Complex> b = swing(f, keeps, absorbed, twice, wind, 2.0);
    for (int m = 0; m < kMonths; ++m) {
        const auto month = static_cast<std::size_t>(m);
        const double at = 2.0 * kPi * (m + 0.5) / kMonths;
        std::vector<float>& t = s.sea_level_c[month];
        t.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            t[i] =
                static_cast<float>(yearly_c[i] + settled[i] + (a[i] * std::polar(1.0, at)).real() +
                                   (b[i] * std::polar(1.0, 2.0 * at)).real());
        for (std::size_t i = 0; i < n; ++i)
            if (absorbed[i] < kAbsorbed)
                t[i] = std::min(t[i], static_cast<float>(kMeltingC));
        // What the sun gives, less what is lost to space and what sea and soil store.
        s.surplus_wm2[month].resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const Complex turn(0.0, 2.0 * kPi * keeps[i]);
            const double stored = (turn * a[i] * std::polar(1.0, at)).real() +
                                  (2.0 * turn * b[i] * std::polar(1.0, 2.0 * at)).real();
            s.surplus_wm2[month][i] =
                static_cast<float>(absorbed[i] * static_cast<double>(s.sunlight_wm2[month][i]) -
                                   kLossWm2K * static_cast<double>(t[i]) - stored);
        }
        wind = blow(f, t);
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
                std::abs(sum[row] / count[row]) * 1.0e6 * std::abs(grid.center[i].z);
            s.storms[month][i] =
                static_cast<float>(1.0 - std::exp(-drive * drive / (kStormyK * kStormyK)));
        }
    }
    return s;
}

}  // namespace worldgen
