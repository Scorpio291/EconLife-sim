#include "deltas.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <utility>

#include "random.h"
#include "worldgen/terrain.h"

namespace worldgen {

namespace {

constexpr int kSide = 128;
constexpr int kMouthX = kSide / 4, kMouthY = kSide / 2;
constexpr double kCellsBuilt = 1600.0;  // about as many, which sets the spacing
constexpr int kSteps = 240;
constexpr int kLooksEvery = 4;   // steps; the coast moves little in the century between
constexpr int kLooksAgain = 10;  // steps until the last mouth, if shut in, seeks a way out again

// A bed of sand stays in place where its slope times its depth stays at this many times the
// weight and size of a grain: 1.86 on average in sand-bed rivers in flood (Parker and others
// 2007), for grains of 0.2 mm, 1.65 times heavier than the water they push away.
constexpr double kSlopeTimesDepthM = 1.86 * 1.65 * 0.0002;
// A river breaks out when its bed has risen by this share of its depth.
constexpr double kBreaksOut = 0.5;
constexpr double kLeastShare = 0.05;  // a branch with less silts up
constexpr double kKeeps = 0.35;       // of its flow, in a branch when another opens
constexpr double kBankM = 0.7;
// Water on a way to the sea that is so many times shorter falls so much steeper that it cuts
// itself a new bed there, even if the old one has not silted up (Slingerland and Smith 2004).
constexpr double kShortcut = 5.0;
// Waves on water less wide than this carry a twentieth of the sand that those of the open sea
// do (from the same formulas as in delta_stage.cpp), and their work is left out.
constexpr double kShelteredKm = 10.0;
constexpr double kAhead = 1.6;  // a jet carries so much farther ahead than to the sides
constexpr int kNewBanks = 3;    // cells
constexpr double kWaveBaseM = 8.0;
constexpr std::size_t kBendsAbove = 6;  // cells of the river above its old mouth
constexpr int kSmooth = 12;             // rounds, until bends are some four cells long
// A branch splits around the bar at its own mouth after some 10 widths (Jerolmack and
// Swenson 2007).
constexpr double kBarWidths = 10.0;
constexpr double kSand = 0.15;   // of the load; waves carry mud away with ease
constexpr double kSpills = 0.3;  // of the load: floods lay it down in sheltered water

struct Branch {
    std::vector<int> way;  // cells, from where it leaves its parent to its mouth
    int parent = -1;
    std::size_t leaves = 0;  // where on the parent's way
    double share = 1.0;      // of the flow
    double dx = 1.0, dy = 0.0;
    double began_km = 0.0;    // the length of the whole river when this way was new
    double unsplit_km = 0.0;  // since its last split
    double waits_km3 = 0.0;   // brought, not yet enough for a cell
    bool open = true;         // has a mouth of its own
    int shut_until = 0;       // the step
};

class Growth {
   public:
    Growth(const DeltaInput& in, double spacing_km)
        : in_(in),
          km_(spacing_km),
          depth_m_(river_depth_m(in.flow_m3s)),
          slope_(kSlopeTimesDepthM / depth_m_),
          ground_(kSide * kSide),
          dry_(kSide * kSide),
          built_(kSide * kSide, 0),
          near_(kSide * kSide, 0),
          around_(kSide * kSide, 0) {
        // Looked up at every other point, and the middle between them for the rest.
        std::vector<double> looked;
        if (in.square_m)
            looked = in.square_m(kSide / 2, kMouthX / 2, kMouthY / 2, 2.0 * km_);
        for (int b = 0; b < kSide; b += 2)
            for (int a = 0; a < kSide; a += 2)
                ground_[at(b * kSide + a)] =
                    in.square_m ? looked[at(b / 2 * (kSide / 2) + a / 2)]
                                : in.ground_m((a - kMouthX) * km_, (b - kMouthY) * km_);
        for (int b = 0; b < kSide; ++b) {
            for (int a = 0; a < kSide; ++a) {
                const int a0 = a - a % 2, b0 = b - b % 2;
                const int a1 = std::min(a0 + 2 * (a % 2), kSide - 2);
                const int b1 = std::min(b0 + 2 * (b % 2), kSide - 2);
                const int i = b * kSide + a;
                if (a != a0 || b != b0)
                    ground_[at(i)] =
                        0.25 * (ground_[at(b0 * kSide + a0)] + ground_[at(b0 * kSide + a1)] +
                                ground_[at(b1 * kSide + a0)] + ground_[at(b1 * kSide + a1)]);
                if (ground_[at(i)] >= 0.0)
                    turn(i, true);
            }
        }
        const int mouth = kMouthY * kSide + kMouthX;
        if (dry_[at(mouth)] == 0)
            turn(mouth, true);
        // The last of the river, which the delta can bend, and above it the river itself, on its
        // way here: no branch of it can cross that.
        river_.assign(kSide * kSide, 0);
        Branch first;
        first.way = {mouth};
        const auto inside = [](int a, int b) {
            return a + kMouthX >= 3 && a + kMouthX < kSide - 3 && b + kMouthY >= 3 &&
                   b + kMouthY < kSide - 3;
        };
        for (std::size_t k = 0; k + 1 < in.river_km.size(); ++k) {
            const auto [x0, y0] = in.river_km[k];
            const auto [x1, y1] = in.river_km[k + 1];
            const bool above = first.way.size() > kBendsAbove || begins_ < k;
            const int steps = 1 + static_cast<int>(2.0 * std::hypot(x1 - x0, y1 - y0) / km_);
            for (int j = 0; j <= steps; ++j) {
                const double t = static_cast<double>(j) / steps;
                const auto a = static_cast<int>(std::lround((x0 + (x1 - x0) * t) / km_));
                const auto b = static_cast<int>(std::lround((y0 + (y1 - y0) * t) / km_));
                if (!inside(a, b))
                    continue;
                const int cell = (b + kMouthY) * kSide + a + kMouthX;
                if (above)
                    river_[at(cell)] = first.way.back() == cell ? 0 : 1;
                else if (first.way.back() != cell)
                    first.way.push_back(cell);
            }
            if (!above && inside(static_cast<int>(std::lround(x1 / km_)),
                                 static_cast<int>(std::lround(y1 / km_))))
                begins_ = k + 1;
        }
        std::reverse(first.way.begin(), first.way.end());
        branches_.push_back(first);
        look_around();
    }

    // False if the square is too small.
    bool run() {
        const double step = in_.years / kSteps;
        for (int k = 0; k < kSteps && fits_; ++k) {
            now_ = k;
            if (k % kLooksEvery == 0)
                look_around();
            for (std::size_t b = 0; b < branches_.size(); ++b)
                while (branches_[b].open && shorten(b)) {
                }
            const std::size_t count = branches_.size();
            const double load = in_.load_km3_a_year * step;
            spills_km3_ += kSpills * load;
            spill();
            for (std::size_t b = 0; b < count; ++b)
                if (branches_[b].open)
                    bring(b, branches_[b].share * (1.0 - kSpills) * load);
            waves_wait_km3_ += in_.waves_km3_a_year * step;
            reshape();
        }
        look_around();
        for (std::size_t b = 0; b < branches_.size() && fits_; ++b)
            if (branches_[b].open && !comes_out(b))
                give_up(b);
        return fits_;
    }

    DeltaShape shape() const;

   private:
    static std::size_t at(int i) { return static_cast<std::size_t>(i); }
    static int x(int i) { return i % kSide - kMouthX; }
    static int y(int i) { return i / kSide - kMouthY; }
    static bool edge(int i) {
        const int a = i % kSide, b = i / kSide;
        return a < 3 || b < 3 || a >= kSide - 3 || b >= kSide - 3;
    }
    double random(uint64_t what) { return random_unit(in_.seed, Stage::deltas, what, drawn_++); }
    double volume(int i) const {  // km3 to fill a cell up to dry land
        return (kBankM - ground_[at(i)]) / 1000.0 * km_ * km_;
    }
    // Makes a cell land or water, and keeps count of the land around every cell: in the
    // eight cells next to it, and in the 24 within two.
    void turn(int i, bool dry) {
        dry_[at(i)] = dry ? 1 : 0;
        changed_ = true;
        for (int b = -2; b <= 2; ++b) {
            for (int a = -2; a <= 2; ++a) {
                const int c = i % kSide + a, d = i / kSide + b;
                if ((a == 0 && b == 0) || c < 0 || d < 0 || c >= kSide || d >= kSide)
                    continue;
                const auto k = at(d * kSide + c);
                around_[k] += dry ? 1 : -1;
                if (std::abs(a) < 2 && std::abs(b) < 2)
                    near_[k] += dry ? 1 : -1;
            }
        }
    }
    void fill(int i) {
        if (i % kSide < 6 || i % kSide >= kSide - 6 || i / kSide < 6 || i / kSide >= kSide - 6)
            fits_ = false;
        low_x_ = std::max(3, std::min(low_x_, i % kSide - 3));
        high_x_ = std::min(kSide - 4, std::max(high_x_, i % kSide + 3));
        low_y_ = std::max(3, std::min(low_y_, i / kSide - 3));
        high_y_ = std::min(kSide - 4, std::max(high_y_, i / kSide + 3));
        ground_[at(i)] = kBankM;
        turn(i, true);
        built_[at(i)] = 1;
    }
    double length_km(std::size_t b) const;  // of the river, down to this mouth
    void bring(std::size_t b, double km3);
    void break_out(std::size_t b);
    // All water below a place on a channel, or most of it, takes another way from there.
    void turn_off(std::size_t k, std::size_t i, const std::vector<int>& way, double keeps_share);
    bool shorten(std::size_t b);
    static void spread_out(std::vector<int>& far);
    void look_around();
    bool comes_out(std::size_t b);
    bool give_up(std::size_t b);
    void split(std::size_t b);
    void spill();
    void reshape();
    std::vector<uint8_t> in_use() const;  // cells of channels that still carry water
    std::vector<int> way_out(const int* from, std::size_t count, double level_m);

    const DeltaInput& in_;
    double km_, depth_m_, slope_;
    std::vector<double> ground_;
    std::vector<uint8_t> dry_, built_, river_;
    std::vector<int> near_, around_;
    std::vector<uint8_t> sea_, rough_;  // the widest water, and where waves are high
    std::vector<int> inland_;           // cells from that over land
    std::vector<Branch> branches_;
    double waves_wait_km3_ = 0.0, spills_km3_ = 0.0;
    uint64_t drawn_ = 0;
    int now_ = 0;             // step
    std::size_t begins_ = 0;  // where on `river_km` its first channel does
    // What the river has built, and three cells around it.
    int low_x_ = kSide, high_x_ = 0, low_y_ = kSide, high_y_ = 0;
    bool fits_ = true, changed_ = true;  // the latter since it last looked around
};

double Growth::length_km(std::size_t b) const {
    double sum = 0.0;
    std::size_t last = branches_[b].way.size() - 1;
    for (int k = static_cast<int>(b); k >= 0;) {
        const Branch& branch = branches_[at(k)];
        for (std::size_t i = 0; i < last; ++i)
            sum += std::hypot(x(branch.way[i + 1]) - x(branch.way[i]),
                              y(branch.way[i + 1]) - y(branch.way[i]));
        k = branch.parent;
        if (k >= 0)
            last = std::min(branch.leaves, branches_[at(k)].way.size() - 1);
    }
    return sum * km_;
}

// Cells from the nearest one that is 0, as the crow walks along rows and columns.
void Growth::spread_out(std::vector<int>& far) {
    for (int i = 0; i < kSide * kSide; ++i) {
        int& here = far[at(i)];
        if (i % kSide > 0)
            here = std::min(here, far[at(i - 1)] + 1);
        if (i >= kSide)
            here = std::min(here, far[at(i - kSide)] + 1);
    }
    for (int i = kSide * kSide; i-- > 0;) {
        int& here = far[at(i)];
        if (i % kSide < kSide - 1)
            here = std::min(here, far[at(i + 1)] + 1);
        if (i < kSide * (kSide - 1))
            here = std::min(here, far[at(i + kSide)] + 1);
    }
}

// Which water is the sea and how far the land is from it, and where that is wide enough for waves.
void Growth::look_around() {
    if (!changed_)
        return;
    changed_ = false;
    const auto rim = [](int i) {
        return i % kSide == 0 || i % kSide == kSide - 1 || i < kSide || i >= kSide * (kSide - 1);
    };
    std::vector<int> row, widest;
    std::vector<uint8_t> seen = dry_;
    for (int i = 0; i < kSide * kSide; ++i) {
        if (seen[at(i)] != 0)
            continue;
        row.assign(1, i);
        seen[at(i)] = 1;
        for (std::size_t k = 0; k < row.size(); ++k) {
            if (rim(row[k]))
                continue;
            for (const int step : {-1, 1, -kSide, kSide})
                if (const int next = row[k] + step; seen[at(next)] == 0) {
                    seen[at(next)] = 1;
                    row.push_back(next);
                }
        }
        if (row.size() > widest.size())
            widest.swap(row);
    }
    sea_.assign(kSide * kSide, 0);
    inland_.assign(kSide * kSide, kSide * kSide);
    for (const int i : widest) {
        sea_[at(i)] = 1;
        inland_[at(i)] = 0;
    }
    spread_out(inland_);
    rough_ = sea_;
    const int half = static_cast<int>(0.5 * kShelteredKm / km_);
    if (half < 1)
        return;
    std::vector<int> land(kSide * kSide);  // cells from water to the nearest land
    for (int i = 0; i < kSide * kSide; ++i)
        land[at(i)] = dry_[at(i)] != 0 ? 0 : kSide;
    spread_out(land);
    // As far from wide water as that is from its shore.
    std::vector<int> off(kSide * kSide, kSide);
    row.clear();
    for (const int i : widest)
        if (land[at(i)] > half) {
            off[at(i)] = 0;
            row.push_back(i);
        }
    for (std::size_t k = 0; k < row.size(); ++k) {
        if (rim(row[k]) || off[at(row[k])] > half)
            continue;
        for (const int step : {-1, 1, -kSide, kSide})
            if (const int next = row[k] + step; off[at(next)] == kSide && dry_[at(next)] == 0) {
                off[at(next)] = off[at(row[k])] + 1;
                row.push_back(next);
            }
    }
    for (const int i : widest)
        rough_[at(i)] = off[at(i)] < kSide ? 1 : 0;
}

// Cuts the way of a mouth short where the sea is much closer than along the channel. False if
// there is no such place.
bool Growth::shorten(std::size_t b) {
    double come = 0.0, best = kShortcut;
    std::size_t k = b, i = branches_[b].way.size() - 1, from_k = 0, from_i = 0;
    for (;;) {
        // A flood has to come over the bank first, and over the slack water behind it.
        const double ratio = come / (inland_[at(branches_[k].way[i])] + kNewBanks);
        if (ratio > best) {
            best = ratio;
            from_k = k;
            from_i = i;
        }
        if (i == 0) {
            if (branches_[k].parent < 0)
                break;
            i = branches_[k].leaves;
            k = at(branches_[k].parent);
            i = std::min(i, branches_[k].way.size() - 1);
            continue;
        }
        come += std::hypot(x(branches_[k].way[i]) - x(branches_[k].way[i - 1]),
                           y(branches_[k].way[i]) - y(branches_[k].way[i - 1]));
        --i;
    }
    if (best <= kShortcut)
        return false;
    const std::vector<int> way =
        way_out(&branches_[from_k].way[from_i], 1, kBreaksOut * depth_m_ + come * km_ * slope_);
    const double old = best * (inland_[at(branches_[from_k].way[from_i])] + kNewBanks);
    if (way.size() < 2 || static_cast<double>(way.size()) * 2.0 > old)
        return false;
    turn_off(from_k, from_i, way, 0.0);
    return true;
}

// Water has to get to the sea: where others have filled it in front of a mouth, the channel
// goes on through the new mud. False if it finds no way.
bool Growth::comes_out(std::size_t b) {
    Branch& me = branches_[b];
    const int mouth = me.way.back();
    if (near_[at(mouth)] < 8)
        return true;
    const std::vector<int> way = way_out(&mouth, 1, kBreaksOut * depth_m_);
    if (way.size() < 2)
        return false;
    me.way.insert(me.way.end(), way.begin() + 1, way.end());
    const int end = way.back(), prior = way[way.size() - 2];
    const double dx = x(end) - x(prior), dy = y(end) - y(prior);
    me.dx = dx / std::hypot(dx, dy);
    me.dy = dy / std::hypot(dx, dy);
    return true;
}

// A channel without a way out silts up, and the others take its water. Not if it is the last.
bool Growth::give_up(std::size_t b) {
    double rest = 0.0;
    for (std::size_t c = 0; c < branches_.size(); ++c)
        rest += branches_[c].open && c != b ? branches_[c].share : 0.0;
    if (rest <= 0.0)
        return false;
    const double lost = branches_[b].share;
    spills_km3_ += branches_[b].waits_km3;
    branches_[b].open = false;
    branches_[b].share = branches_[b].waits_km3 = 0.0;
    for (Branch& other : branches_)
        if (other.open)
            other.share += lost * other.share / rest;
    return true;
}

void Growth::bring(std::size_t b, double km3) {
    if (now_ < branches_[b].shut_until) {  // what it brings goes over its banks
        spills_km3_ += km3;
        return;
    }
    branches_[b].waits_km3 += km3;
    if (!comes_out(b)) {
        break_out(b);
        return;
    }
    while (fits_ && branches_[b].open) {
        Branch& me = branches_[b];
        const int mouth = me.way.back();
        // What the jet drops lands around the mouth: ahead of it, and beside the last of the
        // channel, whose banks are as new.
        const int middle =
            me.way[me.way.size() - std::min<std::size_t>(me.way.size(), 1 + kNewBanks)];
        int best = -1;
        constexpr int kReach = 7;
        double least = kReach;
        for (int dy = -kReach; dy <= kReach; ++dy) {
            for (int dx = -kReach; dx <= kReach; ++dx) {
                const int i = middle + dy * kSide + dx;
                if (i < kSide || i >= kSide * (kSide - 1) || dry_[at(i)] != 0)
                    continue;
                if (near_[at(i)] == 0)
                    continue;
                double ahead = dx * me.dx + dy * me.dy;
                const double beside = dy * me.dx - dx * me.dy;
                ahead = ahead > 0.0 ? ahead / kAhead : ahead;
                const double far =
                    std::hypot(ahead, beside) *
                    (1.0 + 0.3 * random_unit(in_.seed, Stage::deltas, 1, static_cast<uint64_t>(i)));
                if (far < least) {
                    least = far;
                    best = i;
                }
            }
        }
        if (best < 0) {  // shut in
            break_out(b);
            return;
        }
        if (edge(best)) {
            fits_ = false;
            return;
        }
        if (volume(best) > me.waits_km3)
            return;
        me.waits_km3 -= volume(best);
        fill(best);
        const double dx = x(best) - x(mouth), dy = y(best) - y(mouth);
        if (std::abs(dx) > 1.0 || std::abs(dy) > 1.0 || dx * me.dx + dy * me.dy < 0.5)
            continue;
        // (Not between two cells of another channel that lie corner to corner.)
        if (std::abs(dx) + std::abs(dy) > 1.5) {
            const std::vector<uint8_t> used = in_use();
            if (used[at(mouth + static_cast<int>(dx))] != 0 &&
                used[at(mouth + static_cast<int>(dy) * kSide)] != 0)
                continue;
        }
        // The mouth moves out. A jet keeps its way, more or less.
        me.way.push_back(best);
        const double turn = 0.9 * (random(2) - 0.5);
        const double nx = 0.8 * me.dx + 0.2 * dx - turn * me.dy;
        const double ny = 0.8 * me.dy + 0.2 * dy + turn * me.dx;
        me.dx = nx / std::hypot(nx, ny);
        me.dy = ny / std::hypot(nx, ny);
        me.unsplit_km += km_ * std::hypot(dx, dy);
        if ((length_km(b) - me.began_km) * 1000.0 * slope_ > kBreaksOut * depth_m_) {
            break_out(b);
            return;
        }
        // Waves wear such a bar away where they can carry what this mouth brings.
        if (kSand * me.share * in_.load_km3_a_year > in_.waves_km3_a_year &&
            me.unsplit_km > kBarWidths * river_width_km(me.share * in_.flow_m3s) &&
            me.unsplit_km > 3.0 * km_) {
            split(b);
            return;
        }
    }
}

std::vector<uint8_t> Growth::in_use() const {
    std::vector<uint8_t> used = river_;
    for (const Branch& b : branches_) {
        if (!b.open)
            continue;
        std::size_t last = b.way.size();
        for (const Branch* here = &b;; here = &branches_[at(here->parent)]) {
            for (std::size_t i = 0; i < last; ++i)
                used[at(here->way[i])] = 1;
            if (here->parent < 0)
                break;
            // (Waves may have cut the other one back.)
            last = std::min(here->leaves + 1, branches_[at(here->parent)].way.size());
        }
    }
    return used;
}

// Floods fill water that the land has closed in, the most sheltered first.
void Growth::spill() {
    for (;;) {
        int best = -1, most = 15;
        for (int b = low_y_; b <= high_y_; ++b) {
            for (int i = b * kSide + low_x_; i <= b * kSide + high_x_; ++i) {
                if (dry_[at(i)] != 0)
                    continue;
                const int n = around_[at(i)];
                if (n > most && near_[at(i)] > 2) {
                    bool ours = false;
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx)
                            ours = ours || built_[at(i + dy * kSide + dx)] != 0;
                    if (ours) {
                        most = n;
                        best = i;
                    }
                }
            }
        }
        if (best < 0 || volume(best) > spills_km3_)
            break;
        spills_km3_ -= volume(best);
        fill(best);
    }
    // What finds no sheltered water goes out with the rest.
    for (Branch& b : branches_)
        if (b.open)
            b.waits_km3 += 0.5 * spills_km3_ * b.share;
    spills_km3_ *= 0.5;
}

// The cheapest way over dry land to the water, from one of these cells of a river that stands
// at a level in flood.
std::vector<int> Growth::way_out(const int* from, std::size_t count, double level_m) {
    std::vector<double> cost(kSide * kSide, 1.0e18);
    std::vector<int> before(kSide * kSide, -1);
    const std::vector<uint8_t> taken = in_use();
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    for (std::size_t k = 0; k < count; ++k) {
        cost[at(from[k])] = 0.0;
        open.emplace(0.0, from[k]);
    }
    const uint64_t draw = drawn_++;
    while (!open.empty()) {
        const auto [c, i] = open.top();
        open.pop();
        if (c > cost[at(i)])
            continue;
        if (dry_[at(i)] == 0 && sea_[at(i)] != 0) {
            std::vector<int> way;
            for (int k = before[at(i)]; k >= 0; k = before[at(k)])
                way.push_back(k);
            std::reverse(way.begin(), way.end());
            return way;
        }
        if (edge(i))
            continue;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int k = i + dy * kSide + dx;
                if (k == i || taken[at(k)] != 0)
                    continue;
                // Nor can it slip between two cells of a channel that lie corner to corner.
                if (dx != 0 && dy != 0 && taken[at(i + dx)] != 0 && taken[at(i + dy * kSide)] != 0)
                    continue;
                // It cannot climb the old land, and seldom takes to what is nearly as high.
                const double up = built_[at(k)] != 0 || dry_[at(k)] == 0
                                      ? 0.0
                                      : std::max(0.0, ground_[at(k)]) / depth_m_;
                if (up * depth_m_ > level_m)
                    continue;
                // Floods leave the most beside a channel, so its banks stand higher.
                double banks = 0.0;
                for (const int beside : {-1, 1, -kSide, kSide, -2, 2, -2 * kSide, 2 * kSide})
                    banks += taken[at(std::clamp(k + beside, 0, kSide * kSide - 1))];
                const double rough =
                    1.0 + up + banks +
                    random_unit(in_.seed, Stage::deltas, 1000 + draw, static_cast<uint64_t>(k));
                const double next = c + std::hypot(dx, dy) * rough;
                if (next < cost[at(k)]) {
                    cost[at(k)] = next;
                    before[at(k)] = i;
                    open.emplace(next, k);
                }
            }
        }
    }
    return {};
}

void Growth::break_out(std::size_t b) {
    // The bed rises most within the reach of the sea's still water: the depth over the slope
    // upstream of the mouth. There the river breaks out, or at the head of the delta.
    const double whole = depth_m_ / slope_ / 1000.0;
    double left = whole;
    std::size_t k = b, i = branches_[b].way.size() - 1;
    while (left > 0.0) {
        if (i == 0) {
            if (branches_[k].parent < 0)
                break;
            i = branches_[k].leaves;
            k = static_cast<std::size_t>(branches_[k].parent);
            i = std::min(i, branches_[k].way.size() - 1);
            continue;
        }
        left -= km_ * std::hypot(x(branches_[k].way[i]) - x(branches_[k].way[i - 1]),
                                 y(branches_[k].way[i]) - y(branches_[k].way[i - 1]));
        --i;
    }
    branches_[b].began_km = length_km(b);
    // Its bed has risen, and its water with it.
    const double over = kBreaksOut * depth_m_;
    std::vector<int> way =
        way_out(&branches_[k].way[i], 1, over + (whole - std::max(0.0, left)) * 1000.0 * slope_);
    // Where other channels leave no room, it breaks out farther down its own way.
    if (way.size() < 2) {
        k = b;
        const std::vector<int>& own = branches_[b].way;
        way = way_out(own.data(), own.size(), over);
        if (way.size() < 2) {
            if (give_up(b))
                return;
            branches_[b].shut_until = now_ + kLooksAgain;
            spills_km3_ += branches_[b].waits_km3;
            branches_[b].waits_km3 = 0.0;
            return;
        }
        i = static_cast<std::size_t>(std::find(own.begin(), own.end(), way[0]) - own.begin());
    }
    turn_off(k, i, way, kKeeps);
}

void Growth::turn_off(std::size_t k, std::size_t i, const std::vector<int>& way,
                      double keeps_share) {
    double given = 0.0, waits = 0.0;
    // Every mouth below the break loses most of its water.
    for (std::size_t c = 0; c < branches_.size(); ++c) {
        Branch& other = branches_[c];
        if (!other.open)
            continue;
        bool below = false;
        std::size_t here = c, upto = other.way.size();
        for (;;) {
            if (here == k) {
                below = upto > i;
                break;
            }
            if (branches_[here].parent < 0)
                break;
            upto = branches_[here].leaves;
            here = static_cast<std::size_t>(branches_[here].parent);
        }
        if (!below)
            continue;
        const double keeps =
            other.share * keeps_share > kLeastShare ? other.share * keeps_share : 0.0;
        given += other.share - keeps;
        waits += other.waits_km3;
        other.waits_km3 = 0.0;
        other.share = keeps;
        other.open = keeps > 0.0;
    }
    Branch fresh;
    fresh.way = way;
    fresh.parent = static_cast<int>(k);
    fresh.leaves = i;
    fresh.share = given;
    fresh.waits_km3 = waits;
    const int end = way.back(), prior = way[way.size() - 2];
    const double dx = x(end) - x(prior), dy = y(end) - y(prior);
    fresh.dx = dx / std::hypot(dx, dy);
    fresh.dy = dy / std::hypot(dx, dy);
    branches_.push_back(fresh);
    branches_.back().began_km = length_km(branches_.size() - 1);
}

void Growth::split(std::size_t b) {
    for (const double side : {-1.0, 1.0}) {
        const Branch& me = branches_[b];
        Branch part;
        part.way = {me.way.back()};
        part.parent = static_cast<int>(b);
        part.leaves = me.way.size() - 1;
        part.share = 0.5 * me.share;
        part.began_km = me.began_km;
        part.waits_km3 = 0.5 * me.waits_km3;
        constexpr double kCos = 0.82, kSin = 0.57;  // 35 degrees to either side
        part.dx = kCos * me.dx - side * kSin * me.dy;
        part.dy = kCos * me.dy + side * kSin * me.dx;
        branches_.push_back(part);
    }
    branches_[b].open = false;
    branches_[b].share = 0.0;
}

// Waves take from the capes and fill the bays.
void Growth::reshape() {
    // They carry the more the more the shore turns against them, up to 45 degrees. At this
    // angle they carry off on both sides what the river brings (Nienhuis and others 2015),
    // so a cape that is no sharper stays.
    const double brings = kSand * in_.load_km3_a_year / std::max(1.0e-12, in_.waves_km3_a_year);
    const double angle = 0.5 * std::asin(std::min(1.0, brings));  // of each flank
    // On a straight shore 12 of the 24 cells around and 2 in its own row are dry.
    const int stays = static_cast<int>(std::lround(14.0 - 24.0 * angle / kPi));
    std::vector<uint8_t> used = in_use();
    for (Branch& b : branches_) {  // a mouth that sticks out is cut back
        if (b.open && b.way.size() > 2)
            used[at(b.way.back())] = 0;
    }
    // They cut it down to the depth that they stir.
    const double moved = (kBankM + kWaveBaseM) / 1000.0 * km_ * km_;
    using Place = std::pair<int, int>;  // the land around it, and the cell
    std::vector<Place> capes, bays;
    for (;;) {
        capes.clear();
        bays.clear();
        for (int b = low_y_; b <= high_y_; ++b) {
            for (int i = b * kSide + low_x_; i <= b * kSide + high_x_; ++i) {
                const int n = around_[at(i)];
                const bool waves = rough_[at(i)] != 0 || rough_[at(i - 1)] != 0 ||
                                   rough_[at(i + 1)] != 0 || rough_[at(i - kSide)] != 0 ||
                                   rough_[at(i + kSide)] != 0;
                if (!waves)
                    continue;
                if (built_[at(i)] != 0 && used[at(i)] == 0 && n < stays)
                    capes.emplace_back(n, i);
                else if (dry_[at(i)] == 0 && n > 13)
                    bays.emplace_back(-n, i);
            }
        }
        if (capes.empty())
            return;
        std::sort(capes.begin(), capes.end());
        std::sort(bays.begin(), bays.end());
        std::size_t next = 0;
        for (const auto& [land, cape] : capes) {
            if (waves_wait_km3_ < moved)
                return;
            if (around_[at(cape)] > land)
                continue;
            waves_wait_km3_ -= moved;
            ground_[at(cape)] = -kWaveBaseM;
            turn(cape, false);
            built_[at(cape)] = 0;
            for (Branch& b : branches_) {
                if (b.open && b.way.size() > 2 && b.way.back() == cape) {
                    b.way.pop_back();
                    used[at(b.way.back())] = b.way.size() > 2 ? 0 : 1;
                }
            }
            if (next < bays.size()) {
                const int bay = bays[next].second;
                ground_[at(bay)] += moved * 1000.0 / (km_ * km_);
                if (ground_[at(bay)] >= 0.0) {
                    fill(bay);
                    ++next;
                }
            }
        }
    }
}

DeltaShape Growth::shape() const {
    DeltaShape out;
    out.spacing_km = km_;
    // How far each cell is from the sea, over land.
    std::vector<double> inland(kSide * kSide, 1.0e9);
    std::vector<int> row;
    for (int i = 0; i < kSide * kSide; ++i) {
        if (dry_[at(i)] == 0 && !edge(i)) {
            inland[at(i)] = 0.0;
            row.push_back(i);
        }
    }
    for (std::size_t k = 0; k < row.size(); ++k) {
        for (const int step : {-1, 1, -kSide, kSide}) {
            const int next = row[k] + step;
            if (!edge(next) && inland[at(next)] > 1.0e8) {
                inland[at(next)] = inland[at(row[k])] + km_;
                row.push_back(next);
            }
        }
    }
    // Floods leave mud beside the channels on old land too, where that is low.
    std::vector<uint8_t> used = in_use();
    for (int i = 0; i < kSide * kSide; ++i)
        if (river_[at(i)] != 0)
            used[at(i)] = 0;
    std::vector<uint8_t> laid = built_;
    for (int i = 0; i < kSide * kSide; ++i)
        for (int k = 0; k < 9 && used[at(i)] != 0 && !edge(i); ++k) {
            const auto beside = at(i + (k / 3 - 1) * kSide + k % 3 - 1);
            laid[beside] = dry_[beside];
        }
    int low_x = kSide, high_x = -1, low_y = kSide, high_y = -1;
    for (int i = 0; i < kSide * kSide; ++i) {
        if (laid[at(i)] == 0)
            continue;
        low_x = std::min(low_x, i % kSide);
        high_x = std::max(high_x, i % kSide);
        low_y = std::min(low_y, i / kSide);
        high_y = std::max(high_y, i / kSide);
    }
    if (high_x < 0)
        return out;
    // With room for the damp ground beside its channels.
    const int room = 1 + static_cast<int>(river_reach_km(river_width_km(in_.flow_m3s)) / km_);
    low_x -= room;
    low_y -= room;
    high_x += room;
    high_y += room;
    out.wide = high_x - low_x + 1;
    out.tall = high_y - low_y + 1;
    out.left = low_x - kMouthX;
    out.bottom = low_y - kMouthY;
    for (int b = low_y; b <= high_y; ++b) {
        for (int a = low_x; a <= high_x; ++a) {
            if (a < 0 || b < 0 || a >= kSide || b >= kSide) {
                out.height_m.push_back(0.0F);
                continue;
            }
            const std::size_t i = at(b * kSide + a);
            // (Some land has no sea within the square.)
            const double height =
                kBankM + (inland[i] < 1.0e8 ? slope_ * 1000.0 * (inland[i] - km_) : 0.0);
            out.height_m.push_back(laid[i] != 0 ? static_cast<float>(height) : 0.0F);
        }
    }

    // The flow of each piece is that of all mouths below it. Ways from cell to cell are
    // smoothed: a river does not know the cells. Levels rise from the mouths up.
    struct Node {
        double x, y, flow, level;
    };
    std::vector<std::vector<Node>> nodes;
    for (const Branch& b : branches_) {
        std::vector<Node> way(b.way.size());
        for (std::size_t i = 0; i < way.size(); ++i)
            way[i] = {km_ * x(b.way[i]), km_ * y(b.way[i]), 0.0, 0.0};
        nodes.push_back(way);
    }
    if (!in_.river_km.empty()) {
        nodes[0][0].x = in_.river_km[begins_].first;
        nodes[0][0].y = in_.river_km[begins_].second;
    }
    out.begins = begins_;
    // The place where a branch leaves another is a place of both, and can be the first of that
    // one in its turn.
    const auto leaves = [&](std::size_t b, std::vector<std::vector<Node>>& of) -> Node& {
        std::size_t i = 0;
        while (i == 0 && branches_[b].parent >= 0) {
            const std::size_t last = branches_[at(branches_[b].parent)].way.size() - 1;
            i = std::min(branches_[b].leaves, last);
            b = at(branches_[b].parent);
        }
        return of[b][i];
    };
    for (std::size_t b = branches_.size(); b-- > 0;) {
        std::vector<Node>& way = nodes[b];
        way.back().flow += branches_[b].share * in_.flow_m3s;
        for (std::size_t i = way.size() - 1; i-- > 0;) {
            way[i].flow += way[i + 1].flow;
        }
        if (branches_[b].parent >= 0) {
            leaves(b, nodes).flow += way[0].flow;
        }
    }
    // Every place moves towards those above and below it, and most along the way of most of the
    // water, which cannot turn sharply.
    std::vector<std::vector<Node>> sums = nodes;
    for (int round = 0; round < kSmooth; ++round) {
        for (std::vector<Node>& way : sums)
            for (Node& sum : way)
                sum = {0.0, 0.0, 0.0, 0.0};
        for (std::size_t b = 0; b < branches_.size(); ++b) {
            for (std::size_t i = 0; i + 1 < nodes[b].size(); ++i) {
                const bool first = i == 0 && branches_[b].parent >= 0;
                const Node &up = first ? leaves(b, nodes) : nodes[b][i], &down = nodes[b][i + 1];
                Node& above = first ? leaves(b, sums) : sums[b][i];
                Node& below = sums[b][i + 1];
                const double flow = down.flow;
                above = {above.x + flow * down.x, above.y + flow * down.y, above.flow + flow, 0.0};
                below = {below.x + flow * up.x, below.y + flow * up.y, below.flow + flow, 0.0};
            }
        }
        // The river comes to the delta the way that it has come so far.
        if (in_.river_km.size() > begins_ + 1) {
            const double dx = in_.river_km[begins_ + 1].first - nodes[0][0].x;
            const double dy = in_.river_km[begins_ + 1].second - nodes[0][0].y;
            const double far = std::max(1.0e-9, std::hypot(dx, dy));
            Node& head = sums[0][0];
            const double flow = nodes[0][0].flow;
            head.x += flow * (nodes[0][0].x + km_ * dx / far);
            head.y += flow * (nodes[0][0].y + km_ * dy / far);
            head.flow += flow;
        }
        for (std::size_t b = 0; b < branches_.size(); ++b) {
            for (std::size_t i = branches_[b].parent >= 0 ? 1 : 0; i < nodes[b].size(); ++i) {
                // Its head and its mouths stay.
                if ((b == 0 && i == 0) || (i + 1 == nodes[b].size() && branches_[b].open) ||
                    sums[b][i].flow <= 0.0)
                    continue;
                Node& here = nodes[b][i];
                here.x += 0.5 * (sums[b][i].x / sums[b][i].flow - here.x);
                here.y += 0.5 * (sums[b][i].y / sums[b][i].flow - here.y);
            }
        }
    }
    // Levels rise from the mouths up.
    for (std::size_t b = branches_.size(); b-- > 0;) {
        std::vector<Node>& way = nodes[b];
        if (branches_[b].parent >= 0) {
            way[0].x = leaves(b, nodes).x;
            way[0].y = leaves(b, nodes).y;
        }
        for (std::size_t i = way.size() - 1; i-- > 0;)
            way[i].level = std::max(
                way[i].level,
                way[i + 1].level +
                    slope_ * 1000.0 * std::hypot(way[i].x - way[i + 1].x, way[i].y - way[i + 1].y));
        if (branches_[b].parent >= 0)
            leaves(b, nodes).level = std::max(leaves(b, nodes).level, way[0].level);
    }
    for (std::size_t b = 0; b < branches_.size(); ++b) {
        std::vector<Node>& way = nodes[b];
        if (branches_[b].parent >= 0) {
            way[0].level = leaves(b, nodes).level;
        }
        for (std::size_t i = 0; i + 1 < way.size(); ++i) {
            if (way[i + 1].flow <= 0.0)
                continue;
            DeltaChannel c;
            for (std::size_t e = 0; e < 2; ++e) {
                c.x_km[e] = way[i + e].x;
                c.y_km[e] = way[i + e].y;
                c.level_m[e] = way[i + e].level;
            }
            c.flow_m3s = way[i + 1].flow;
            out.channels.push_back(c);
        }
    }
    return out;
}

}  // namespace

// Where the waves can carry off ten times what the river brings, the flanks of its delta rise
// by less than 3 degrees from the shore, a cell in twenty: nothing to be seen.
bool waves_take_all(double load_km3_a_year, double waves_km3_a_year) {
    return kSand * load_km3_a_year < 0.1 * waves_km3_a_year;
}

void pour(std::vector<DeltaChannel>& channels, double x_km, double y_km, double flow_m3s) {
    struct More {
        double x_km, y_km, flow_m3s;
        std::size_t from;  // channels stand after those that they leave
    };
    std::vector<More> row{{x_km, y_km, flow_m3s, 0}};
    for (std::size_t k = 0; k < row.size(); ++k) {
        const More here = row[k];
        const auto on = [&](const DeltaChannel& c) {
            return c.x_km[0] == here.x_km && c.y_km[0] == here.y_km && c.flow_m3s > 0.0;
        };
        double all = 0.0;
        for (std::size_t i = here.from; i < channels.size(); ++i)
            all += on(channels[i]) ? channels[i].flow_m3s : 0.0;
        for (std::size_t i = here.from; i < channels.size(); ++i) {
            DeltaChannel& c = channels[i];
            if (!on(c))
                continue;
            const double more = here.flow_m3s * c.flow_m3s / all;
            c.flow_m3s += more;
            row.push_back({c.x_km[1], c.y_km[1], more, i + 1});
        }
    }
}

DeltaShape grow_delta(const DeltaInput& in) {
    if (waves_take_all(in.load_km3_a_year, in.waves_km3_a_year))
        return {};
    // How wide it gets: as much as fills the sea as deep as it is some way out.
    double reach = 10.0;
    for (int round = 0; round < 4; ++round) {
        double deep = 0.0;
        for (int k = 1; k <= 12; ++k)
            deep +=
                std::max(2.0, -in.ground_m(reach * k / 12.0, 0.4 * reach * ((k % 3) - 1))) / 12.0;
        reach = std::sqrt(in.load_km3_a_year * in.years / (deep / 1000.0));
    }
    // Where land or older deltas leave little room, it gets longer than that. With too few
    // cells it has no shape: such narrow arms of the sea are left as they are.
    double spacing = reach / std::sqrt(kCellsBuilt);
    for (int round = 0; round < 8; ++round) {
        Growth growth(in, spacing);
        if (growth.run())
            return growth.shape();
        spacing *= 1.4;
    }
    return {};
}

}  // namespace worldgen
