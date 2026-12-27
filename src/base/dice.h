// Dice expressions packed into one 64-bit value: NdS+B, optionally tagged with a damage type.
#pragma once

#include "base/base.h"

typedef i64 dice_t;

// layout: n:12 | sides:12 | bonus:20 (signed) | type:8 | flags:8
constexpr u32 DICE_UNTYPED = 0xFF;
enum dice_flag : u32 {
    DF_HALF = 1,    // halve the rolled result
    DF_NO_CRIT = 2, // not doubled on a Critical Hit
    DF_WEAPON = 4,  // the weapon's own damage dice
    DF_MAX = 8,     // use the maximum instead of rolling
};

[[nodiscard]] static inline dice_t dice_make(i32 n, i32 sides, i32 bonus) PURE_FN
{
    n = iclamp(n, 0, 0xFFF);
    sides = iclamp(sides, 0, 0xFFF);
    bonus = iclamp(bonus, -(1 << 19), (1 << 19) - 1);
    return (dice_t)((u64)(u32)n | (u64)(u32)sides << 12 | (u64)((u32)bonus & 0xF'FFFF) << 24 |
                    (u64)DICE_UNTYPED << 44);
}
[[nodiscard]] static inline i32 dice_n(dice_t d) PURE_FN { return (i32)(d & 0xFFF); }
[[nodiscard]] static inline i32 dice_sides(dice_t d) PURE_FN { return (i32)(d >> 12 & 0xFFF); }
[[nodiscard]] static inline i32 dice_bonus(dice_t d) PURE_FN
{
    const u32 raw = (u32)(d >> 24) & 0xF'FFFF;
    return (i32)(raw ^ 0x8'0000) - 0x8'0000;
}
[[nodiscard]] static inline u32 dice_type(dice_t d) PURE_FN { return (u32)(d >> 44) & 0xFF; }
[[nodiscard]] static inline u32 dice_flags(dice_t d) PURE_FN { return (u32)(d >> 52) & 0xFF; }
[[nodiscard]] static inline dice_t dice_with_type(dice_t d, u32 type) PURE_FN
{
    return (dice_t)(((u64)d & ~(UINT64_C(0xFF) << 44)) | (u64)(type & 0xFF) << 44);
}
[[nodiscard]] static inline dice_t dice_with_flags(dice_t d, u32 flags) PURE_FN
{
    return (dice_t)((u64)d | (u64)(flags & 0xFF) << 52);
}
[[nodiscard]] static inline dice_t dice_with_bonus(dice_t d, i32 bonus) PURE_FN
{
    return (dice_t)(((u64)d & ~(UINT64_C(0xF'FFFF) << 24)) |
                    (u64)((u32)iclamp(bonus, -(1 << 19), (1 << 19) - 1) & 0xF'FFFF) << 24);
}
[[nodiscard]] static inline dice_t dice_with_count(dice_t d, i32 n) PURE_FN
{
    return (dice_t)(((u64)d & ~UINT64_C(0xFFF)) | (u64)(u32)iclamp(n, 0, 0xFFF));
}
// Average rounded down, as printed in stat blocks: 2d6+5 -> 12.
[[nodiscard]] static inline i32 dice_average(dice_t d) PURE_FN
{
    return floor_div(dice_n(d) * (dice_sides(d) + 1), 2) + dice_bonus(d);
}
[[nodiscard]] static inline i32 dice_max(dice_t d) PURE_FN
{
    return dice_n(d) * dice_sides(d) + dice_bonus(d);
}
