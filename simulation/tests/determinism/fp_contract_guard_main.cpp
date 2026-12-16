// fp_contract_guard — regression guard for the project-wide -ffp-contract=off
// (root CMakeLists.txt, PR #31).
//
// Why a dedicated guard: the golden-hash comparison only sees contraction if a
// matrix cell's toolchain happens to target FMA by default AND the seed happens
// to hit a consequential fused expression. On a toolchain defaulting to plain
// x86-64 the golden gate stays green with the flag deleted. This guard does not
// depend on either: its kernel is compiled with an explicit -O3 -mfma.
//
// Two executables are built from this driver:
//   econlife_fp_contract_guard   — kernel inherits -ffp-contract=off.
//       PASS iff the kernel's arithmetic is bit-identical to a separately
//       rounded reference. Deleting the root flag makes it FAIL.
//   econlife_fp_contract_control — kernel built with -ffp-contract=fast
//       (ECONLIFE_FP_CONTRACT_CONTROL defined here).
//       PASS iff the kernel's synthetic probe DIVERGES from the reference.
//       This proves the guard's build really can fuse; if a toolchain stops
//       fusing under -O3 -mfma, the control fails rather than letting the
//       guard pass vacuously.
// Exit 77 (ctest SKIP_RETURN_CODE) when the host CPU/OS lacks AVX+FMA: the
// kernel cannot run there, and the absence of FMA hardware also means there is
// nothing to contract.
//
// The reference rounds every product through a volatile store, which no
// contraction can cross. Inputs come from a fixed integer mixer (test-only; not
// simulation randomness) so every run sweeps the same points.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "fp_contract_kernel.h"

using econlife::GrainLogisticsConfig;
using econlife::LinkType;
using econlife::fpguard::SweepInput;

namespace {

uint32_t bits(float v) {
    uint32_t b;
    std::memcpy(&b, &v, sizeof(b));
    return b;
}

uint64_t splitmix64(uint64_t& s) {
    uint64_t z = (s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

// Uniform in [lo, hi) from the top 24 bits.
float uniform(uint64_t& s, float lo, float hi) {
    const auto top = static_cast<uint32_t>(splitmix64(s) >> 40);
    const float u = static_cast<float>(top) * 0x1p-24f;
    return lo + (hi - lo) * u;
}

// GrainLogisticsModule::delivered_fraction, with every product rounded to
// float through a volatile store. Must mirror the formula in
// modules/grain_logistics/grain_logistics_module.h operation for operation; if
// that formula changes, update this and the guard will say so (it fails, and
// the control's sweep count changes).
float reference_delivered_fraction(LinkType type, float terrain_cost, float infra_bonus,
                                   float gravity_g, const GrainLogisticsConfig& cfg) {
    float mode = cfg.land_mode;
    if (type == LinkType::River)
        mode = cfg.river_mode;
    else if (type == LinkType::Maritime)
        mode = cfg.maritime_mode;

    const volatile float tw = cfg.terrain_weight * std::clamp(terrain_cost, 0.0f, 1.0f);
    const float terrain_factor = 1.0f + tw;
    const volatile float ir = cfg.infra_relief * std::clamp(infra_bonus, 0.0f, 1.0f);
    const float infra_factor = std::max(0.0f, 1.0f - ir);
    const volatile float gw = cfg.gravity_weight * std::max(0.0f, gravity_g - 1.0f);
    const float gravity_factor = 1.0f + gw;

    const volatile float k1 = cfg.k_base * mode;
    const volatile float k2 = k1 * terrain_factor;
    const volatile float k3 = k2 * infra_factor;
    const volatile float k = k3 * gravity_factor;
    return std::clamp(1.0f - k, 0.0f, 1.0f);
}

__attribute__((noinline)) int run() {
#ifdef ECONLIFE_FP_CONTRACT_CONTROL
    const bool control = true;
#else
    const bool control = false;
#endif

    // ── Probe 1: synthetic, guaranteed contraction-sensitive ────────────────
    // x = y = 1 + 2^-12 (exact). x*y = 1 + 2^-11 + 2^-24 needs 25 bits; it
    // rounds (tie to even) to 1 + 2^-11. So round(x*y) - p == 0 exactly, while
    // fma(x, y, -p) == 2^-24.
    const volatile float vx = 1.0f + 0x1p-12f;
    const float x = vx;
    const float y = vx;
    const volatile float vp = x * y;
    const float p = vp;
    const float probe = econlife::fpguard::residual_probe(x, y, p);
    const bool probe_fused = bits(probe) != bits(0.0f);
    std::printf("[fp_contract] synthetic x*y-p = %a (separately rounded: 0x0p+0)%s\n",
                static_cast<double>(probe), probe_fused ? "  <- FUSED" : "");

    // ── Probe 2: real simulation arithmetic ─────────────────────────────────
    GrainLogisticsConfig cfg{};
    constexpr size_t kN = 4096;
    std::vector<SweepInput> in(kN);
    uint64_t seed = 0x0DDC0FFEE5EEDULL;
    for (size_t i = 0; i < kN; ++i) {
        in[i].type = static_cast<LinkType>(i % 3);
        in[i].terrain_cost = uniform(seed, -0.1f, 1.1f);
        in[i].infra_bonus = uniform(seed, -0.1f, 1.1f);
        in[i].gravity_g = uniform(seed, 0.5f, 3.0f);
    }
    std::vector<float> got(kN);
    econlife::fpguard::delivered_fraction_sweep(in.data(), got.data(), kN, cfg);
    size_t mismatches = 0;
    size_t first_bad = kN;
    for (size_t i = 0; i < kN; ++i) {
        const float want = reference_delivered_fraction(in[i].type, in[i].terrain_cost,
                                                        in[i].infra_bonus, in[i].gravity_g, cfg);
        if (bits(got[i]) != bits(want)) {
            if (mismatches == 0)
                first_bad = i;
            ++mismatches;
        }
    }
    std::printf(
        "[fp_contract] delivered_fraction: %zu of %zu inputs differ from the "
        "separately rounded reference\n",
        mismatches, kN);
    if (first_bad < kN) {
        const float want =
            reference_delivered_fraction(in[first_bad].type, in[first_bad].terrain_cost,
                                         in[first_bad].infra_bonus, in[first_bad].gravity_g, cfg);
        std::printf("[fp_contract]   first at #%zu: got %a want %a\n", first_bad,
                    static_cast<double>(got[first_bad]), static_cast<double>(want));
    }

    if (control) {
        // The fused residual is known exactly: fma(x, y, -p) == 2^-24. Any other
        // non-zero value means the probe is not measuring what we think.
        if (bits(probe) != bits(0x1p-24f)) {
            std::printf(
                "[fp_contract] CONTROL FAILED: synthetic residual is %a, expected "
                "exactly 0x1p-24 from a fused multiply-add. -O3 -mfma "
                "-ffp-contract=fast did not fuse the probe, so the guard cannot "
                "detect contraction with this toolchain.\n",
                static_cast<double>(probe));
            return 1;
        }
        // Real simulation arithmetic must also diverge. No exact count is
        // asserted: it depends on the compiler's choice of which products to fuse.
        if (mismatches == 0) {
            std::printf(
                "[fp_contract] CONTROL FAILED: the probe fused but delivered_fraction "
                "matched the separately rounded reference on all %zu inputs, so the "
                "guard's real-arithmetic check is vacuous.\n",
                kN);
            return 1;
        }
        std::printf("[fp_contract] control OK: contraction is observable in this build.\n");
        return 0;
    }
    if (probe_fused || mismatches != 0) {
        std::printf(
            "[fp_contract] GUARD FAILED: floating-point contraction is enabled. "
            "Restore -ffp-contract=off in the root CMakeLists.txt.\n");
        return 1;
    }
    std::printf("[fp_contract] guard OK: no contraction under -O3 -mfma.\n");
    return 0;
}

}  // namespace

int main() {
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx") || !__builtin_cpu_supports("fma")) {
        std::printf("[fp_contract] host lacks AVX/FMA; skipping.\n");
        return 77;
    }
    return run();
}
