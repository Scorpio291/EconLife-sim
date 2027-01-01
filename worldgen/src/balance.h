#pragma once

// Solves for a value in every cell that balances what its neighbours bring:
// (loss + sum of pulls) * x = gain + sum of pull * neighbour's x.

#include <h3api.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "grid.h"
#include "worldgen/world_spec.h"

namespace worldgen {

template <typename T>
struct Balance {
    std::vector<uint32_t> first;     // as Grid::first_neighbor
    std::vector<uint32_t> neighbor;  // as Grid::neighbor
    std::vector<double> pull;        // for each neighbour
    std::vector<T> loss, gain;

    explicit Balance(const Grid& grid)
        : first(grid.first_neighbor),
          neighbor(grid.neighbor),
          pull(grid.neighbor.size(), 0.0),
          loss(grid.size()),
          gain(grid.size()) {}
    // The cell keeps this value whatever its neighbours bring.
    void hold(std::size_t i, T value) {
        constexpr double kFirmly = 1e12;
        loss[i] = kFirmly;
        gain[i] = kFirmly * value;
    }
};

namespace balance_detail {

template <typename T>
void sweep(const Balance<T>& b, std::vector<T>& x, int times) {
    const std::size_t n = x.size();
    for (int r = 0; r < 2 * times; ++r) {
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t i = r % 2 == 0 ? k : n - 1 - k;
            T in = b.gain[i], out = b.loss[i];
            for (uint32_t e = b.first[i]; e < b.first[i + 1]; ++e) {
                in += b.pull[e] * x[b.neighbor[e]];
                out += b.pull[e];
            }
            if (out != T{})
                x[i] = in / out;
        }
    }
}

}  // namespace balance_detail

// What is far apart evens out slowly from cell to cell, so each round also solves
// for what is missing on ever larger cells (multigrid; cells join under their H3
// parents).
template <typename T>
std::vector<T> solve(const Balance<T>& fine, const Grid& grid, int rounds) {
    struct Level {
        const Balance<T>* balance;
        std::vector<uint32_t> up;  // the larger cell each belongs to
        std::vector<T> x;
    };
    std::vector<Balance<T>> larger;
    larger.reserve(16);
    std::vector<Level> levels;
    levels.push_back({&fine, {}, std::vector<T>(grid.size(), T{})});
    std::vector<uint64_t> cells = grid.cell;
    const Grid none;
    for (int resolution = getResolution(cells.front()); resolution > 0; --resolution) {
        const Balance<T>& b = *levels.back().balance;
        std::vector<uint32_t> up(cells.size());
        std::vector<uint64_t> parents;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            H3Index parent = 0;
            if (cellToParent(cells[i], resolution - 1, &parent) != E_SUCCESS)
                throw WorldGenError("H3 failed: cellToParent");
            // Cells are sorted, so the children of one parent follow each other.
            if (parents.empty() || parents.back() != parent)
                parents.push_back(parent);
            up[i] = static_cast<uint32_t>(parents.size() - 1);
        }
        Balance<T> c(none);
        c.first = {0};
        c.loss.assign(parents.size(), T{});
        c.gain.assign(parents.size(), T{});
        std::size_t i = 0;
        for (uint32_t p = 0; p < parents.size(); ++p) {
            const std::size_t begin = c.neighbor.size();
            for (; i < cells.size() && up[i] == p; ++i) {
                c.loss[p] += b.loss[i];
                for (uint32_t e = b.first[i]; e < b.first[i + 1]; ++e) {
                    const uint32_t q = up[b.neighbor[e]];
                    if (q == p)
                        continue;
                    std::size_t at = begin;
                    while (at < c.neighbor.size() && c.neighbor[at] != q)
                        ++at;
                    if (at == c.neighbor.size()) {
                        c.neighbor.push_back(q);
                        c.pull.push_back(0.0);
                    }
                    c.pull[at] += b.pull[e];
                }
            }
            c.first.push_back(static_cast<uint32_t>(c.neighbor.size()));
        }
        levels.back().up = std::move(up);
        cells = std::move(parents);
        larger.push_back(std::move(c));
        levels.push_back({&larger.back(), {}, std::vector<T>(cells.size(), T{})});
    }
    const auto improve = [&](const auto& self, std::size_t l) -> void {
        const Balance<T>& b = *levels[l].balance;
        std::vector<T>& x = levels[l].x;
        if (l + 1 == levels.size()) {
            balance_detail::sweep(b, x, 20);
            return;
        }
        balance_detail::sweep(b, x, 1);
        std::vector<T>& gain = larger[l].gain;
        gain.assign(gain.size(), T{});
        for (std::size_t i = 0; i < x.size(); ++i) {
            T missing = b.gain[i] - b.loss[i] * x[i];
            for (uint32_t e = b.first[i]; e < b.first[i + 1]; ++e)
                missing += b.pull[e] * (x[b.neighbor[e]] - x[i]);
            gain[levels[l].up[i]] += missing;
        }
        levels[l + 1].x.assign(gain.size(), T{});
        // Twice, because larger cells are themselves only an estimate.
        self(self, l + 1);
        self(self, l + 1);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] += levels[l + 1].x[levels[l].up[i]];
        balance_detail::sweep(b, x, 1);
    };
    for (int r = 0; r < rounds; ++r)
        improve(improve, 0);
    return std::move(levels.front().x);
}

}  // namespace worldgen
