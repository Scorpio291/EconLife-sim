#pragma once

#include "worldgen/world_atlas.h"
#include "worldgen/world_spec.h"

namespace worldgen {

// Generates a planet. The same spec gives the same atlas on the same platform.
// Throws WorldGenError if the spec is not valid.
// `deposit_types` lists what may lie in the ground; see geology.h.
WorldAtlas generate(const WorldSpec& spec,
                    const std::vector<DepositType>& deposit_types = default_deposit_types());

}  // namespace worldgen
