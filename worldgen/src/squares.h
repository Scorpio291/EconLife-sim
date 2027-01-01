#pragma once

// Which things lie near which part of a picture, so that a pixel need not ask all.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace worldgen {

// First and last column and row; empty as it stands.
struct SquareRange {
    int left = 0, right = -1, top = 0, bottom = -1;
};

class Squares {
   public:
    void clear(int columns, int rows) {
        columns_ = columns;
        held_.assign(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows), {});
    }
    void put(const SquareRange& r, uint32_t what) {
        for (int y = r.top; y <= r.bottom; ++y) {
            for (int x = r.left; x <= r.right; ++x)
                held_[square(x, y)].push_back(what);
        }
    }
    const std::vector<uint32_t>& at(int x, int y) const { return held_[square(x, y)]; }

   private:
    std::size_t square(int x, int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(columns_) +
               static_cast<std::size_t>(x);
    }
    int columns_ = 0;
    std::vector<std::vector<uint32_t>> held_;
};

}  // namespace worldgen
