// Deterministic random numbers. The generator state lives in the world snapshot, so replaying a
// command after a player decision reproduces exactly the same dice.
#pragma once

#include "base/base.h"

typedef struct rng {
    u64 state;
    u64 inc; // stream selector, always odd
} rng;

void rng_seed(rng *r, u64 seed, u64 stream);
[[nodiscard]] u32 rng_u32(rng *r);
// Uniform integer in [1, sides]; sides >= 1.
[[nodiscard]] i32 rng_die(rng *r, i32 sides);
