#pragma once

#include "worldgen/world_atlas.h"
#include "worldgen/world_spec.h"

namespace worldgen {

// Generates a planet. The same spec gives the same atlas on the same platform.
// Throws WorldGenError if the spec is not valid.
WorldAtlas generate(const WorldSpec& spec);

}  // namespace worldgen
