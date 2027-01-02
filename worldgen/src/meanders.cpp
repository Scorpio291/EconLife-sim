#include "meanders.h"

#include <algorithm>
#include <cmath>

#include "random.h"

namespace worldgen {

namespace {

constexpr double kApart = 0.5;   // widths, from point to point along the river
constexpr double kDepth = 0.03;  // of a river, as a share of its width
constexpr double kFriction = 0.01;
// The push of a bend itself counts -1 and that of all bends upstream 2.5 (Howard and Knutson).
constexpr double kHere = -1.0, kUpstream = 2.5;
// The sides of the valley are higher and harder than its floor of river sand.
constexpr double kFloor = 4.0, kSides = 3.0;  // widths from the middle, and until half as soft
constexpr double kStep = 0.05;                // widths that the fastest bank moves in one step
constexpr int kSteps = 6000, kLooks = 5;      // looks for cuts once in so many steps
constexpr double kCutsAt = 1.3;  // widths between two bends when the river cuts through
constexpr double kLongestLoop = 100.0;
constexpr double kSharpest = 1.5;  // the least radius of a bend, in widths (Hickin and Nanson)
constexpr int kEvens = 2000;
constexpr double kPlugs = 1.6;        // an oxbow lake is filled up this near to the river
constexpr int kSiltsUp = 900;         // steps
constexpr std::size_t kShortest = 8;  // points of an oxbow lake worth showing

struct Spot {
    double x = 0.0, y = 0.0;
};
double wrapped(double x) {
    return x - kMeanderLength * std::round(x / kMeanderLength);
}
double size_of(const Spot& a) {
    return std::sqrt(a.x * a.x + a.y * a.y);
}

// Finds points by their place down the valley.
class Bins {
   public:
    std::size_t of(double x) const {
        const double b = std::floor((x - kMeanderLength * std::floor(x / kMeanderLength)) / kWide);
        return std::min(static_cast<std::size_t>(std::max(0.0, b)), held_.size() - 1);
    }
    void add(double x, std::size_t i) { held_[of(x)].push_back(i); }
    template <typename Visitor>
    void near(double x, Visitor&& visit) const {
        const std::size_t b = of(x), n = held_.size();
        for (const std::size_t c : {(b + n - 1) % n, b, (b + 1) % n})
            for (const std::size_t i : held_[c])
                visit(i);
    }

   private:
    static constexpr double kWide = 2.0;
    std::vector<std::vector<std::size_t>> held_ =
        std::vector<std::vector<std::size_t>>(static_cast<std::size_t>(kMeanderLength / kWide));
};

struct Loop {
    std::vector<Spot> way;
    int cut = 0;
};

// Cuts off the loops whose ends have come together.
void cut_through(std::vector<Spot>& way, std::vector<Loop>& loops, int step) {
    const auto close = static_cast<std::size_t>(4.0 / kApart);
    for (bool again = true; again;) {
        again = false;
        Bins bins;
        const std::size_t n = way.size();
        for (std::size_t i = 0; i < n && !again; ++i) {
            std::size_t meets = n;
            bins.near(way[i].x, [&](std::size_t j) {
                const Spot gap{wrapped(way[i].x - way[j].x), way[i].y - way[j].y};
                if (i - j >= close && n - (i - j) >= close && size_of(gap) < kCutsAt)
                    meets = std::min(meets, j);
            });
            bins.add(way[i].x, i);
            if (meets == n)
                continue;
            again = true;
            const auto from = way.begin() + static_cast<std::ptrdiff_t>(meets);
            const auto to = way.begin() + static_cast<std::ptrdiff_t>(i);
            if (i - meets < n / 2) {
                loops.push_back({{from, to + 1}, step});
                way.erase(from + 1, to);
            } else {  // the loop runs over the end of the list
                Loop loop{{to, way.end()}, step};
                loop.way.insert(loop.way.end(), way.begin(), from + 1);
                loops.push_back(loop);
                way = std::vector<Spot>(from, to + 1);
            }
        }
    }
}

// What the river comes near to is filled up or washed away, so a lake may fall in two.
void fill_up(const std::vector<Spot>& way, std::vector<Loop>& loops, int step) {
    Bins bins;
    for (std::size_t i = 0; i < way.size(); ++i)
        bins.add(way[i].x, i);
    std::vector<Loop> left;
    for (const Loop& loop : loops) {
        if (step - loop.cut > kSiltsUp)
            continue;
        Loop part{{}, loop.cut};
        const auto done = [&] {
            if (part.way.size() >= kShortest)
                left.push_back(part);
            part.way.clear();
        };
        for (const Spot& p : loop.way) {
            bool gone = false;
            bins.near(p.x, [&](std::size_t i) {
                gone = gone || size_of({wrapped(way[i].x - p.x), way[i].y - p.y}) < kPlugs;
            });
            if (gone)
                done();
            else
                part.way.push_back(p);
        }
        done();
    }
    loops.swap(left);
}

}  // namespace

MeanderLayer grow_meanders(uint64_t seed) {
    std::vector<Spot> way, next;
    for (std::size_t i = 0; i < static_cast<std::size_t>(kMeanderLength / kApart); ++i)
        way.push_back({static_cast<double>(i) * kApart,
                       0.2 * (random_unit(seed, Stage::meanders, 0, i) - 0.5)});
    std::vector<Loop> loops;
    std::vector<double> bend, push;
    for (int step = 0; step < kSteps; ++step) {
        const std::size_t n = way.size();
        const auto to = [&](std::size_t i, std::size_t j) {
            return Spot{wrapped(way[j].x - way[i].x), way[j].y - way[i].y};
        };
        bend.assign(n, 0.0);
        for (std::size_t i = 0; i < n; ++i) {
            // One over the radius of the circle through three points.
            const Spot a = to((i + n - 1) % n, i), b = to(i, (i + 1) % n);
            const double all = size_of(a) * size_of(b) * size_of({a.x + b.x, a.y + b.y});
            const double turn = 2.0 * (a.x * b.y - a.y * b.x) / std::max(1.0e-9, all);
            // In very sharp bends the water leaves the bank and presses no harder.
            bend[i] = turn / std::max(1.0, 2.0 * std::abs(turn));
        }
        // A bank feels the bend along about a width of the river.
        for (int round = 0; round < 2; ++round) {
            push = bend;
            for (std::size_t i = 0; i < n; ++i)
                bend[i] = 0.25 * push[(i + n - 1) % n] + 0.5 * push[i] + 0.25 * push[(i + 1) % n];
        }
        // What comes from upstream dies away with the friction of the bed. Twice around, as
        // the end of the river is upstream of its beginning.
        double sum = 0.0, most = 1.0e-9;
        for (int round = 0; round < 2; ++round) {
            for (std::size_t i = 0; i < n; ++i) {
                const double lost = 2.0 * kFriction / kDepth * size_of(to((i + n - 1) % n, i));
                sum = (sum + lost * bend[i]) / (1.0 + lost);
                push[i] = kHere * bend[i] + kUpstream * sum;
            }
        }
        for (const double v : push)
            most = std::max(most, std::abs(v));
        const double by = std::min(kStep / most, 2.0);
        next = way;
        for (std::size_t i = 0; i < n; ++i) {
            const Spot a = to((i + n - 1) % n, (i + 1) % n);
            // A bend to the left moves out to the right.
            const double right = by * push[i] / std::max(1.0e-9, size_of(a));
            const double up = -right * a.x;
            const double out = std::max(0.0, (up > 0.0 ? way[i].y : -way[i].y) - kFloor) / kSides;
            next[i].x += right * a.y / (1.0 + out * out);
            next[i].y += up / (1.0 + out * out);
        }
        way.swap(next);
        if (step % kLooks == 0) {
            cut_through(way, loops, step);
            fill_up(way, loops, step);
        }
        // Keep the points evenly apart.
        next.clear();
        for (std::size_t i = 0; i < way.size(); ++i) {
            const Spot gap = to(i, (i + 1) % way.size());
            const double apart = size_of(gap);
            if (apart < 0.5 * kApart && !next.empty() && i + 1 < way.size())
                continue;
            next.push_back(way[i]);
            if (apart > 1.5 * kApart)
                next.push_back({way[i].x + 0.5 * gap.x, way[i].y + 0.5 * gap.y});
        }
        way.swap(next);
    }
    cut_through(way, loops, kSteps);
    fill_up(way, loops, kSteps);
    MeanderLayer out;
    // Without jumps where the pattern repeats.
    double x = way.front().x;
    for (std::size_t i = 0; i < way.size(); ++i) {
        out.x.push_back(static_cast<float>(x));
        out.y.push_back(static_cast<float>(way[i].y));
        if (i + 1 < way.size())
            x += wrapped(way[i + 1].x - way[i].x);
    }
    for (std::size_t k = 0; k < loops.size(); ++k) {
        x = loops[k].way.front().x;
        for (std::size_t i = 0; i < loops[k].way.size(); ++i) {
            if (i > 0)
                x += wrapped(loops[k].way[i].x - loops[k].way[i - 1].x);
            out.oxbow.push_back(static_cast<uint32_t>(k));
            out.oxbow_x.push_back(static_cast<float>(x));
            out.oxbow_y.push_back(static_cast<float>(loops[k].way[i].y));
            out.oxbow_age.push_back(static_cast<float>(kSteps - loops[k].cut) / kSiltsUp);
        }
    }
    return out;
}

Meanders::Meanders(const MeanderLayer& layer) {
    const std::size_t n = layer.x.size();
    if (n == 0)
        return;
    const auto x_of = [&](std::ptrdiff_t i) {
        const auto count = static_cast<std::ptrdiff_t>(n);
        const std::ptrdiff_t around = i < 0 ? -1 : (i >= count ? 1 : 0);
        return static_cast<double>(layer.x[static_cast<std::size_t>(i - around * count)]) +
               static_cast<double>(around) * kMeanderLength;
    };
    // The middle of the bends around: a mean along the river, weighted like a hill. It must never
    // run back up the valley, or a river with little room, whose bends lie close to it, would turn
    // on the spot there. So where loops are long, the mean takes in more of the river.
    for (std::ptrdiff_t around = 90;; around *= 2) {
        river_.clear();
        bool back = false;
        for (std::size_t i = 0; i < n; ++i) {
            double sum = 0.0, weight = 0.0;
            for (std::ptrdiff_t k = -around; k <= around; ++k) {
                const double t = static_cast<double>(k) / static_cast<double>(around + 1);
                const double w = (1.0 - t * t) * (1.0 - t * t);
                sum += w * x_of(static_cast<std::ptrdiff_t>(i) + k);
                weight += w;
            }
            const double middle = sum / weight;
            back = back || (i > 0 && middle < river_.back().middle);
            river_.push_back({middle, x_of(static_cast<std::ptrdiff_t>(i)) - middle,
                              static_cast<double>(layer.y[i])});
        }
        if (!back || 4 * around > static_cast<std::ptrdiff_t>(n))
            break;
    }
    shape_bends();
    // By whole widths from the first point's middle: the first point that has come as far.
    double come = 0.0;
    for (std::size_t i = 0; i < n && first_.size() < static_cast<std::size_t>(kMeanderLength);) {
        come = std::max(come, river_[i].middle - river_[0].middle);
        if (come >= static_cast<double>(first_.size()))
            first_.push_back(static_cast<std::ptrdiff_t>(i));
        else
            ++i;
    }
    first_.resize(static_cast<std::size_t>(kMeanderLength), static_cast<std::ptrdiff_t>(n));
    for (std::size_t i = 0; i < layer.oxbow.size();) {
        Bow bow{static_cast<uint32_t>(bow_points_.size()), 0, 0.0, 1.0e9, -1.0e9,
                static_cast<double>(layer.oxbow_age[i])};
        double sum = 0.0;
        std::size_t end = i;
        for (; end < layer.oxbow.size() && layer.oxbow[end] == layer.oxbow[i]; ++end)
            sum += static_cast<double>(layer.oxbow_x[end]);
        bow.middle = sum / static_cast<double>(end - i);
        for (; i < end; ++i) {
            const double out_s = static_cast<double>(layer.oxbow_x[i]) - bow.middle;
            bow.low_s = std::min(bow.low_s, out_s);
            bow.high_s = std::max(bow.high_s, out_s);
            bow_points_.push_back({bow.middle, out_s, static_cast<double>(layer.oxbow_y[i])});
        }
        bow.last = static_cast<uint32_t>(bow_points_.size() - 1);
        bows_.push_back(bow);
    }
}

// The bends of a river with less room are smaller, but no sharper than water can follow, and
// where they come together it has cut through more of them.
void Meanders::shape_bends() {
    const std::size_t n = river_.size();
    const auto count = static_cast<std::ptrdiff_t>(n);
    shape_.assign((kGrown + 1) * n, Offset{});
    std::vector<Spot> way(n), next;
    std::vector<std::size_t> left(n);
    for (std::size_t i = 0; i < n; ++i) {
        way[i] = {river_[i].out_s, river_[i].d};
        left[i] = i;
    }
    for (int part = kGrown; part > 0; --part) {
        const auto place = [&](std::ptrdiff_t k) {  // by its number among those left
            const auto all = static_cast<std::ptrdiff_t>(left.size());
            const std::ptrdiff_t rounds = k < 0 ? -1 : k / all;
            const std::size_t i = left[static_cast<std::size_t>(k - rounds * all)];
            return Spot{river_[i].middle + static_cast<double>(rounds) * kMeanderLength + way[i].x,
                        way[i].y};
        };
        for (int round = 0; round < kEvens; ++round) {
            next = way;
            bool sharp = false;
            for (std::size_t k = 0; k < left.size(); ++k) {
                const auto at = static_cast<std::ptrdiff_t>(k);
                const Spot a = place(at - 2), b = place(at), c = place(at + 2);
                const Spot ab{b.x - a.x, b.y - a.y}, bc{c.x - b.x, c.y - b.y};
                const double all = size_of(ab) * size_of(bc) * size_of({c.x - a.x, c.y - a.y});
                const double back = ab.x * bc.x + ab.y * bc.y;
                if (back > 0.0 && 2.0 * std::abs(ab.x * bc.y - ab.y * bc.x) * kSharpest <= all)
                    continue;
                sharp = true;
                const Spot before = place(at - 1), after = place(at + 1);
                next[left[k]].x += 0.5 * (0.5 * (before.x + after.x) - b.x);
                next[left[k]].y += 0.5 * (0.5 * (before.y + after.y) - b.y);
            }
            way.swap(next);
            if (!sharp)
                break;
        }
        for (std::size_t k = 0; k < left.size(); ++k) {
            const Spot here = place(static_cast<std::ptrdiff_t>(k));
            Spot last = here;
            double come = 0.0;
            std::size_t meets = 0;
            for (std::size_t j = 1; come < kLongestLoop && j < left.size(); ++j) {
                const Spot there = place(static_cast<std::ptrdiff_t>(k + j));
                come += size_of({there.x - last.x, there.y - last.y});
                last = there;
                if (come > 4.0 && size_of({there.x - here.x, there.y - here.y}) < kCutsAt)
                    meets = j;
            }
            for (std::size_t j = 1; j < meets; ++j)
                river_[left[(k + j) % left.size()]].cut_off = part;
            k += meets > 0 ? meets - 1 : 0;
        }
        for (std::size_t i = 0; i < n; ++i) {
            shape_[static_cast<std::size_t>(part) * n + i] = {way[i].x, way[i].y};
            const double less = static_cast<double>(part - 1) / part;
            way[i] = {way[i].x * less, way[i].y * less};
        }
        std::erase_if(left, [&](std::size_t i) { return river_[i].cut_off > 0; });
    }
    for (std::ptrdiff_t i = 0; i < count; ++i)
        for (int part = 0; part <= kGrown; ++part)
            far_s_ =
                std::max(far_s_, std::abs(shape_[static_cast<std::size_t>(part * count + i)].s));
}

std::ptrdiff_t Meanders::index(double s) const {
    const double from = (s - river_[0].middle) / kMeanderLength;
    const double rounds = std::floor(from);
    const auto width = static_cast<std::size_t>((from - rounds) * kMeanderLength);
    return first_[std::min(width, first_.size() - 1)] +
           static_cast<std::ptrdiff_t>(rounds) * static_cast<std::ptrdiff_t>(river_.size());
}

Meanders::Offset Meanders::placed(std::ptrdiff_t i, double wound) const {
    const auto n = static_cast<std::ptrdiff_t>(river_.size());
    const std::ptrdiff_t rounds = i >= 0 ? i / n : -((n - 1 - i) / n);
    const auto at = static_cast<std::size_t>(i - rounds * n), all = river_.size();
    const double parts = std::clamp(wound, 0.0, 1.0) * kGrown;
    const auto part = std::min(static_cast<std::size_t>(parts), std::size_t{kGrown - 1});
    const Offset &a = shape_[part * all + at], &b = shape_[(part + 1) * all + at];
    const double t = parts - static_cast<double>(part);
    return {
        river_[at].middle + static_cast<double>(rounds) * kMeanderLength + a.s + t * (b.s - a.s),
        a.d + t * (b.d - a.d)};
}

bool Meanders::lost(std::ptrdiff_t i, double wound) const {
    const auto n = static_cast<std::ptrdiff_t>(river_.size());
    const int cut_off = river_[static_cast<std::size_t>(((i % n) + n) % n)].cut_off;
    return cut_off > 0 && cut_off > wound * kGrown;
}

Meanders::Offset Meanders::from_river(double s, double d, double wound) const {
    const double off = std::abs(d), around = std::clamp(off, 2.0, 12.0) + wound * far_s_;
    const std::ptrdiff_t first = index(s - around), last = index(s + around) + 1;
    // From far off every fourth point will do.
    const std::ptrdiff_t step = off > wound * kMeanderReach + 8.0 ? 4 : 1;
    double least = 1.0e18;
    std::ptrdiff_t best = first;
    for (std::ptrdiff_t i = first; i <= last; i += step) {
        if (lost(i, wound))
            continue;
        const Offset p = placed(i, wound);
        const double far = (p.s - s) * (p.s - s) + (p.d - d) * (p.d - d);
        if (far < least) {
            least = far;
            best = i;
        }
    }
    Offset out{1.0e9, 1.0e9};
    const Offset a = placed(best, wound);
    for (const int side : {-1, 1}) {
        std::ptrdiff_t next = best + side;
        while (lost(next, wound))
            next += side;
        const Offset b = placed(next, wound);
        const double ds = b.s - a.s, dd = b.d - a.d;
        const double t = std::clamp(
            ((s - a.s) * ds + (d - a.d) * dd) / std::max(1.0e-12, ds * ds + dd * dd), 0.0, 1.0);
        const Offset gap{s - a.s - t * ds, d - a.d - t * dd};
        if (gap.s * gap.s + gap.d * gap.d < out.s * out.s + out.d * out.d)
            out = gap;
    }
    return out;
}

Meanders::Offset Meanders::at(double s, double wound) const {
    std::ptrdiff_t i = index(s);
    while (lost(i, wound))
        ++i;
    return placed(i, wound);
}

double Meanders::sharpest(double wound) const {
    std::vector<Spot> way;
    for (std::ptrdiff_t i = 0; i < 2 * static_cast<std::ptrdiff_t>(river_.size()); ++i) {
        if (lost(i, wound))
            continue;
        const Offset p = placed(i, wound);
        // Bends that are only just cut off leave their ends closer together than others.
        if (way.empty() || size_of({p.s - way.back().x, p.d - way.back().y}) > 0.5 * kApart)
            way.push_back({p.s, p.d});
    }
    double least = 1.0e9;
    for (std::size_t i = 2; i + 2 < way.size(); ++i) {
        const Spot a{way[i].x - way[i - 2].x, way[i].y - way[i - 2].y};
        const Spot b{way[i + 2].x - way[i].x, way[i + 2].y - way[i].y};
        const double turns = 2.0 * std::abs(a.x * b.y - a.y * b.x);
        const double all = size_of(a) * size_of(b) * size_of({a.x + b.x, a.y + b.y});
        // Back the way that it came is the sharpest of all.
        least = std::min(least, a.x * b.x + a.y * b.y <= 0.0 ? 0.0 : all / std::max(1e-12, turns));
    }
    return least;
}

Meanders::Offset Meanders::bend(double s, double wound, double side) const {
    constexpr double kNear = 8.0;
    Offset best = at(s, wound);
    const std::ptrdiff_t last = index(s + kNear);
    for (std::ptrdiff_t i = index(s - kNear); i <= last; ++i) {
        const Offset p = placed(i, wound);
        if (!lost(i, wound) && side * p.d > side * best.d)
            best = p;
    }
    return best;
}

double Meanders::in_oxbow(double s, double d, double wound, double least) const {
    double inside = 0.0;
    for (const Bow& bow : bows_) {
        const double along = wrapped(s - bow.middle);
        if (along < bow.low_s - 1.0 || along > bow.high_s + 1.0)
            continue;
        const double half = 0.5 * (1.0 - bow.age);
        if (2.0 * half < least)
            continue;
        for (uint32_t i = bow.first; i < bow.last; ++i) {
            const Point &a = bow_points_[i], &b = bow_points_[i + 1];
            const double ds = wound * (b.out_s - a.out_s), dd = wound * (b.d - a.d);
            const double from_s = along - wound * a.out_s, from_d = d - wound * a.d;
            const double t = std::clamp(
                (from_s * ds + from_d * dd) / std::max(1.0e-12, ds * ds + dd * dd), 0.0, 1.0);
            inside = std::max(inside, half - size_of({from_s - t * ds, from_d - t * dd}));
        }
    }
    return inside;
}

}  // namespace worldgen
