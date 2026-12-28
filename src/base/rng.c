#include "base/rng.h"

// PCG-XSH-RR 64/32 (O'Neill 2014).
u32 rng_u32(rng *r)
{
    const u64 old = r->state;
    r->state = old * UINT64_C(6364136223846793005) + r->inc;
    const u32 xorshifted = (u32)(((old >> 18) ^ old) >> 27);
    const u32 rot = (u32)(old >> 59);
    return (xorshifted >> rot) | (xorshifted << ((32 - rot) & 31));
}

void rng_seed(rng *r, u64 seed, u64 stream)
{
    *r = (rng){.inc = (stream << 1) | 1};
    (void)rng_u32(r);
    r->state += seed;
    (void)rng_u32(r);
}

i32 rng_die(rng *r, i32 sides)
{
    if (sides <= 1)
        return 1;
    // Lemire's nearly divisionless bounded generation: unbiased, multiply-only on the fast path.
    const u32 bound = (u32)sides;
    u64 m = (u64)rng_u32(r) * bound;
    if ((u32)m < bound) {
        const u32 threshold = (UINT32_MAX - bound + 1) % bound;
        while ((u32)m < threshold)
            m = (u64)rng_u32(r) * bound;
    }
    return (i32)(m >> 32) + 1;
}
