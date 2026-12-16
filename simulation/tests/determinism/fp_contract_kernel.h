#pragma once

// Interface between the FP-contraction guard's driver (compiled for the
// default target) and its kernel (compiled with -O3 -mfma). See
// fp_contract_kernel.cpp.

#include <cstddef>

#include "core/config/package_config.h"  // GrainLogisticsConfig
#include "core/world_state/geography.h"  // LinkType

namespace econlife::fpguard {

struct SweepInput {
    LinkType type;
    float terrain_cost;
    float infra_bonus;
    float gravity_g;
};

// x*y - p, compiled in the kernel unit.
float residual_probe(float x, float y, float p);

// out[i] = GrainLogisticsModule::delivered_fraction(in[i]..., cfg), compiled in
// the kernel unit.
void delivered_fraction_sweep(const SweepInput* in, float* out, size_t n,
                              const GrainLogisticsConfig& cfg);

}  // namespace econlife::fpguard
