// fp_contract_kernel — the arithmetic the FP-contraction guard watches.
//
// This translation unit is compiled TWICE, always with an explicit -O3 -mfma
// (see CMakeLists.txt), so it can emit fused multiply-adds whatever the
// toolchain's default -march is:
//   * econlife_fp_contract_kernel        — inherits the project-wide
//     -ffp-contract=off. Must round every product separately.
//   * econlife_fp_contract_kernel_fused  — the CONTROL: -ffp-contract=fast is
//     appended, so the compiler is free to fuse.
// Its inputs arrive as arguments from another translation unit
// (fp_contract_guard_main.cpp, no LTO), so nothing here can be constant-folded.
//
// It must never be linked together with econlife_modules: delivered_fraction is
// an inline function, and the linker could otherwise satisfy this unit's call
// with the library's (differently compiled) copy and test the wrong code.

#include "fp_contract_kernel.h"

#include "modules/grain_logistics/grain_logistics_module.h"

namespace econlife::fpguard {

float residual_probe(float x, float y, float p) {
    // Written as two roundings. Fused, it is one rounding of x*y - p: the exact
    // residual of the product, which is non-zero for the driver's inputs.
    return x * y - p;
}

void delivered_fraction_sweep(const SweepInput* in, float* out, size_t n,
                              const GrainLogisticsConfig& cfg) {
    for (size_t i = 0; i < n; ++i) {
        out[i] = GrainLogisticsModule::delivered_fraction(in[i].type, in[i].terrain_cost,
                                                          in[i].infra_bonus, in[i].gravity_g, cfg);
    }
}

}  // namespace econlife::fpguard
