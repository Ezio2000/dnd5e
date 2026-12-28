// Operator semantics shared by the constant folder and the VM.
#pragma once

#include "base/dice.h"
#include "lang/bytecode.h"

[[nodiscard]] static inline i64 arith_unary(enum opcode op, i64 a, i32 operand)
{
    switch (op) {
    case OP_NEG: return -a;
    case OP_NOT: return a == 0;
    case OP_BOOL: return a != 0;
    case OP_DICE: // operand -1: a flat number
        return operand < 0 ? dice_make(0, 0, sat_i32(a)) : dice_make(sat_i32(a), operand, 0);
    case OP_DNEG: return dice_negate(a);
    default: unreachable();
    }
}

[[nodiscard]] static inline i64 arith_binary(enum opcode op, i64 a, i64 b)
{
    switch (op) {
    case OP_ADD: return (i64)((u64)a + (u64)b);
    case OP_SUB: return (i64)((u64)a - (u64)b);
    case OP_MUL: return (i64)((u64)a * (u64)b);
    case OP_DIV: return b == 0 ? 0 : floor_div(sat_i32(a), sat_i32(b));
    case OP_MOD: return b == 0 ? 0 : a - b * floor_div(sat_i32(a), sat_i32(b));
    case OP_EQ: return a == b;
    case OP_NE: return a != b;
    case OP_LT: return a < b;
    case OP_LE: return a <= b;
    case OP_GT: return a > b;
    case OP_GE: return a >= b;
    case OP_TYPE: return dice_with_type(a, (u32)b);
    default: unreachable();
    }
}

// flags: bit 0 / bit 1 = left / right operand is a plain integer. Fails on NdX + MdY, X != Y, and on NdX - MdX.
[[nodiscard]] static inline bool arith_dice_add(i64 a, i64 b, i32 flags, i64 *out)
{
    const dice_t x = flags & 1 ? dice_make(0, 0, sat_i32(a)) : a;
    const dice_t y = flags & 2 ? dice_make(0, 0, sat_i32(b)) : b;
    if (dice_n(x) > 0 && dice_n(y) > 0 &&
        (dice_sides(x) != dice_sides(y) || ((dice_flags(x) ^ dice_flags(y)) & DF_MINUS)))
        return false;
    const dice_t sum = dice_make(dice_n(x) + dice_n(y), imax(dice_sides(x), dice_sides(y)),
                                 dice_bonus(x) + dice_bonus(y));
    const u32 type = dice_type(x) != DICE_UNTYPED ? dice_type(x) : dice_type(y);
    *out = dice_with_flags(dice_with_type(sum, type), dice_flags(x) | dice_flags(y));
    return true;
}
