#pragma once

#include <cstddef>
#include <vector>

#include "vec3.h"

namespace worldgen {

// A smooth curve through points on the unit sphere (Catmull-Rom), with `pieces` for
// every stretch.
inline std::vector<Vec3> smoothed(const std::vector<Vec3>& p, int pieces) {
    std::vector<Vec3> out = {p.front()};
    for (std::size_t k = 0; k + 1 < p.size(); ++k) {
        const Vec3 &b = p[k], &c = p[k + 1];
        const Vec3 a = k > 0 ? p[k - 1] : b * 2.0 - c;
        const Vec3 d = k + 2 < p.size() ? p[k + 2] : c * 2.0 - b;
        for (int i = 1; i <= pieces; ++i) {
            const double t = static_cast<double>(i) / pieces;
            const Vec3 v = b * 2.0 + (c - a) * t + (a * 2.0 - b * 5.0 + c * 4.0 - d) * (t * t) +
                           (b * 3.0 - a - c * 3.0 + d) * (t * t * t);
            out.push_back(normalized(v * 0.5));
        }
    }
    out.back() = p.back();
    return out;
}

}  // namespace worldgen
