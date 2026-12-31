#pragma once

// Random streams for world generation.
//
// Every generation stage draws from its own stream, derived from the ORIGINAL world
// seed and a stable stage id. DeterministicRNG::fork() on a stream that has already
// been drawn from is not enough: it mixes the current state, so the fork still shifts
// whenever an earlier stage draws a different number of times. That is how changing
// the NPC count or the starting era used to change the ore in the ground.
//
// Rules:
//   - A stage id is part of the world format. Never renumber or reuse one; changing
//     it re-rolls that stage for every existing seed.
//   - A new stage takes a new id. It cannot disturb any other stage.

#include <cstdint>

#include "core/rng/deterministic_rng.h"

namespace econlife {

enum class WorldGenStage : uint32_t {
    // Drawn from the world seed itself, not a fork, so the province layout of an
    // existing seed is the same as before the stages were separated.
    provinces = 0,

    // Physical world.
    plates = 0x10,
    atmosphere = 0x11,
    hydrology = 0x12,
    soils_and_biomes = 0x13,
    special_features = 0x14,
    age_modifiers = 0x15,
    deterministic_resources = 0x16,

    // People and polities.
    npcs = 0x40,
    population_attractiveness = 0x41,
    nations = 0x42,
    nomads = 0x43,

    // Economy.
    markets = 0x60,
    businesses = 0x61,
    facilities = 0x62,
    technology = 0x63,
    premarket_genesis = 0x64,

    // Text only.
    named_features = 0x80,
    province_histories = 0x81,
    pre_game_events = 0x82,
    loading_commentary = 0x83,
    province_lore = 0x84,
};

// The stream for one stage. A pure function of (world_seed, stage).
inline DeterministicRNG worldgen_stage_rng(uint64_t world_seed, WorldGenStage stage) {
    const DeterministicRNG root(world_seed);
    if (stage == WorldGenStage::provinces)
        return root;
    return root.fork(static_cast<uint32_t>(stage));
}

}  // namespace econlife
